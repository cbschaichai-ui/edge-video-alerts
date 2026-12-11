/*
 * 模块实现：events/zone_presence
 * 管理一条轨迹的区域停留状态，将 Inside/Outside/Missing 转成进入、停留达标、离开或丢失。
 * 拥有该轨迹的 CPU 时间与状态数据；依赖调用方提供严格递增的媒体秒，不使用实际推理速度计时。
 * 不分配业务事件编号、不保存图片；finish 处理正常流结束（EOF 或主动停止），返回 StreamEnded 并禁止后续更新。
 */

#include "edge_video/events/zone_presence.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace edge_video {

ZonePresence::ZonePresence(const ZoneRuleConfig& config)
    : config_(config)
{
    if (!std::isfinite(config_.dwell_seconds) ||
        config_.dwell_seconds <= 0.0 ||
        !std::isfinite(config_.missing_timeout_seconds) ||
        config_.missing_timeout_seconds <= 0.0) {
        throw std::invalid_argument("Invalid zone rule configuration");
    }
}

void ZonePresence::reset_presence()
{
    active_ = false;
    dwell_reported_ = false;
    accumulated_inside_seconds_ = 0.0;
}

bool ZonePresence::active() const
{
    return active_;
}

std::vector<ZoneTransition> ZonePresence::update(
    ZoneObservation observation,
    double media_seconds)
{
    if (finished_) {
        throw std::logic_error("Zone presence already finished");
    }

    if (observation != ZoneObservation::Inside &&
        observation != ZoneObservation::Outside &&
        observation != ZoneObservation::Missing) {
        throw std::invalid_argument("Invalid zone observation");
    }

    if (!std::isfinite(media_seconds)) {
        throw std::invalid_argument("Invalid media time");
    }

    double elapsed = 0.0;

    if (last_update_seconds_.has_value()) {
        elapsed = media_seconds - last_update_seconds_.value();

        if (!std::isfinite(elapsed) || elapsed <= 0.0) {
            throw std::invalid_argument(
                "Zone media time must strictly increase");
        }
    }

    std::vector<ZoneTransition> transitions;

    const bool has_missing_gap =
        observation == ZoneObservation::Missing ||
        last_observation_ == ZoneObservation::Missing;

    if (active_ &&
        has_missing_gap &&
        media_seconds - last_seen_seconds_ >=
            config_.missing_timeout_seconds) {
        transitions.push_back(ZoneTransition::Lost);
        reset_presence();
    }

    if (observation == ZoneObservation::Inside) {
        if (!active_) {
            active_ = true;
            accumulated_inside_seconds_ = 0.0;
            dwell_reported_ = false;

            transitions.push_back(ZoneTransition::Entered);
        } else if (
            last_observation_ == ZoneObservation::Inside &&
            !dwell_reported_) {
            accumulated_inside_seconds_ = std::min(
                config_.dwell_seconds,
                accumulated_inside_seconds_ + elapsed);
        }

        last_seen_seconds_ = media_seconds;

        if (!dwell_reported_ &&
            accumulated_inside_seconds_ >= config_.dwell_seconds) {
            dwell_reported_ = true;
            transitions.push_back(ZoneTransition::DwellReached);
        }
    } else if (observation == ZoneObservation::Outside) {
        if (active_) {
            transitions.push_back(ZoneTransition::Left);
            reset_presence();
        }
    }

    last_observation_ = observation;
    last_update_seconds_ = media_seconds;

    return transitions;
}

std::vector<ZoneTransition> ZonePresence::finish()
{
    if (finished_) {
        return {};
    }

    finished_ = true;

    if (!active_) {
        return {};
    }

    reset_presence();
    return {ZoneTransition::StreamEnded};
}

} // namespace edge_video