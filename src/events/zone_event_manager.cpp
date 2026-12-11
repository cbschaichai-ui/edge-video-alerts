/*
 * 模块实现：events/zone_event_manager
 * 组合区域几何和单轨迹状态器，管理一个来源、运行、区域内的全部活动事件及事件编号。
 * 只借用 CPU 帧元数据和可见轨迹，拥有配置及活动状态；输出独立的观测和事件记录，不持有像素。
 * 进入记录带检测框，其他转换沿用事件身份；处理器负责抓拍和日志，本模块负责媒体时间检查及正常流结束收尾（EOF 或主动停止）。
 */

#include "edge_video/events/zone_event_manager.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace edge_video {

ZoneEventManager::ZoneEventManager(
    const std::string& source_id,
    const std::string& run_id,
    const ConvexZone& zone,
    const ZoneRuleConfig& rules)
    : source_id_(source_id),
      run_id_(run_id),
      zone_(zone),
      rules_(rules)
{
    if (source_id_.empty() || run_id_.empty()) {
        throw std::invalid_argument(
            "Zone event source and run IDs must not be empty");
    }

    if (!std::isfinite(rules_.dwell_seconds) ||
        rules_.dwell_seconds <= 0.0 ||
        !std::isfinite(rules_.missing_timeout_seconds) ||
        rules_.missing_timeout_seconds <= 0.0) {
        throw std::invalid_argument(
            "Invalid zone event timing configuration");
    }
}

ZoneUpdateResult ZoneEventManager::update(
    const DetectionResult& frame_result,
    const std::vector<Track>& visible_tracks)
{
    if (finished_) {
        throw std::logic_error("Zone event manager already finished");
    }

    if (frame_result.source_id != source_id_ ||
        frame_result.run_id != run_id_) {
        throw std::invalid_argument(
            "Zone event frame identity does not match");
    }

    if (frame_result.sequence <= last_sequence_ ||
        frame_result.image_width <= 0 ||
        frame_result.image_height <= 0) {
        throw std::invalid_argument(
            "Invalid zone event frame sequence or dimensions");
    }

    if (!frame_result.media_timestamp.has_value()) {
        throw std::invalid_argument(
            "Zone events require a media timestamp");
    }

    const auto& media = frame_result.media_timestamp.value();

    if (media.time_base_num <= 0 || media.time_base_den <= 0) {
        throw std::invalid_argument("Invalid media time base");
    }

    const double media_seconds =
        static_cast<double>(media.pts) *
        static_cast<double>(media.time_base_num) /
        static_cast<double>(media.time_base_den);

    if (!std::isfinite(media_seconds) ||
        (last_media_seconds_.has_value() &&
         media_seconds <= last_media_seconds_.value())) {
        throw std::invalid_argument(
            "Zone media time must strictly increase");
    }

    ZoneUpdateResult output;

    std::map<std::uint64_t, ZoneObservation> observations;

    for (const auto& track : visible_tracks) {
        if (track.track_id == 0 ||
            track.state != TrackState::Confirmed ||
            track.missed_updates != 0) {
            throw std::invalid_argument(
                "Zone events require visible confirmed tracks");
        }

        const bool inside = zone_.contains_bottom_center(
            track.last_detection.box,
            frame_result.image_width,
            frame_result.image_height);

        const auto observation =
            inside ? ZoneObservation::Inside
                   : ZoneObservation::Outside;

        const auto inserted =
            observations.emplace(track.track_id, observation);

        if (!inserted.second) {
            throw std::invalid_argument(
                "Duplicate track ID in zone observations");
        }

        output.observations.push_back(
            ZoneTrackObservation{track.track_id, observation});
    }

    for (const auto& item : observations) {
        if (item.second == ZoneObservation::Inside) {
            active_events_.try_emplace(item.first, rules_);
        }
    }

    for (auto it = active_events_.begin();
         it != active_events_.end();) {
        const auto observed = observations.find(it->first);

        const auto observation =
            observed == observations.end()
                ? ZoneObservation::Missing
                : observed->second;

        auto& active_event = it->second;

        const auto transitions =
            active_event.presence.update(observation, media_seconds);

        for (const auto transition : transitions) {
            std::optional<BoundingBox> entered_box;

            if (transition == ZoneTransition::Entered) {
                if (next_event_id_ ==
                    std::numeric_limits<std::uint64_t>::max()) {
                    throw std::overflow_error(
                        "Zone event ID exhausted");
                }

                const auto current_track = std::find_if(
                    visible_tracks.begin(),
                    visible_tracks.end(),
                    [&](const auto& track) {
                        return track.track_id == it->first;
                    });

                if (current_track == visible_tracks.end()) {
                    throw std::logic_error(
                        "Entered event has no visible track");
                }

                active_event.event_id = next_event_id_++;
                entered_box = current_track->last_detection.box;
            }

            ZoneEventRecord record;
            record.source_id = source_id_;
            record.run_id = run_id_;
            record.zone_id = zone_.id();
            record.event_id = active_event.event_id;
            record.track_id = it->first;
            record.sequence = frame_result.sequence;
            record.transition = transition;
            record.media_seconds = media_seconds;
            record.entered_box = entered_box;

            output.events.push_back(record);
            ++transition_count_;
        }

        if (!active_event.presence.active()) {
            it = active_events_.erase(it);
        } else {
            ++it;
        }
    }

    last_sequence_ = frame_result.sequence;
    last_media_seconds_ = media_seconds;

    return output;
}

std::vector<ZoneEventRecord> ZoneEventManager::finish()
{
    if (finished_) {
        return {};
    }

    std::vector<ZoneEventRecord> output;

    if (last_media_seconds_.has_value()) {
        for (auto& item : active_events_) {
            const auto transitions = item.second.presence.finish();

            for (const auto transition : transitions) {
                ZoneEventRecord record;
                record.source_id = source_id_;
                record.run_id = run_id_;
                record.zone_id = zone_.id();
                record.event_id = item.second.event_id;
                record.track_id = item.first;
                record.sequence = last_sequence_;
                record.transition = transition;
                record.media_seconds = last_media_seconds_.value();

                output.push_back(record);
                ++transition_count_;
            }
        }
    }

    active_events_.clear();
    finished_ = true;

    return output;
}

std::uint64_t ZoneEventManager::events_started() const
{
    return next_event_id_ - 1;
}

std::uint64_t ZoneEventManager::transitions_total() const
{
    return transition_count_;
}

std::size_t ZoneEventManager::active_count() const
{
    return active_events_.size();
}

} // namespace edge_video