/*
 * 模块实现：tracking/person_tracker
 * 将逐帧人员检测关联为连续轨迹，管理候选确认、短时漏检保留和超时删除。
 * 拥有 CPU 轨迹及 OpenCV KalmanFilter 状态；借用 DetectionResult，返回 Track 列表，不拥有图像或 GPU 内存。
 * 使用底边中心预测、归一化框距离及贪心一对一关联；要求同一来源/运行、连续帧号及固定图像尺寸。
 */

#include "edge_video/tracking/person_tracker.hpp"

#include "edge_video/tracking/association_distance.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace edge_video {

namespace {

cv::Mat make_measurement(const BoundingBox& box)
{
    cv::Mat measurement(2, 1, CV_32F);

    measurement.at<float>(0) = (box.x1 + box.x2) * 0.5f;
    measurement.at<float>(1) = box.y2;

    return measurement;
}

cv::KalmanFilter make_motion_filter(const BoundingBox& box)
{
    cv::KalmanFilter filter(4, 2, 0, CV_32F);

    cv::setIdentity(filter.transitionMatrix);
    filter.transitionMatrix.at<float>(0, 2) = 1.0f;
    filter.transitionMatrix.at<float>(1, 3) = 1.0f;

    cv::setIdentity(filter.measurementMatrix);

    // Initial baseline parameters, not tuned performance claims.
    cv::setIdentity(filter.processNoiseCov, cv::Scalar(0.01));
    cv::setIdentity(filter.measurementNoiseCov, cv::Scalar(1.0));
    cv::setIdentity(filter.errorCovPost, cv::Scalar(10.0));

    filter.statePost.setTo(0);
    const cv::Mat measurement = make_measurement(box);
    measurement.copyTo(filter.statePost.rowRange(0, 2));

    return filter;
}

BoundingBox make_predicted_box(
    const cv::Mat& state,
    const BoundingBox& last_box)
{
    const float center_x = state.at<float>(0);
    const float bottom_y = state.at<float>(1);

    const float width = last_box.x2 - last_box.x1;
    const float height = last_box.y2 - last_box.y1;

    return BoundingBox{
        center_x - width * 0.5f,
        bottom_y - height,
        center_x + width * 0.5f,
        bottom_y
    };
}

} // namespace

PersonTracker::PersonTracker(
    const std::string& source_id,
    const std::string& run_id,
    const PersonTrackerConfig& config)
    : source_id_(source_id),
      run_id_(run_id),
      config_(config)
{
    if (source_id_.empty() || run_id_.empty()) {
        throw std::invalid_argument(
            "Tracker source_id and run_id must not be empty");
    }

    if (!std::isfinite(config_.max_distance) ||
        config_.max_distance <= 0.0 ||
        config_.min_confirmed_hits == 0 ||
        config_.max_missed_updates ==
            std::numeric_limits<std::uint64_t>::max()) {
        throw std::invalid_argument("Invalid tracker configuration");
    }
}

std::vector<Track> PersonTracker::update(const DetectionResult& result)
{
    // Validate the whole input before changing tracking state.
    if (result.source_id != source_id_ || result.run_id != run_id_) {
        throw std::invalid_argument("Tracker source or run mismatch");
    }

    if (result.sequence <= last_sequence_ ||
        result.sequence - last_sequence_ != 1) {
        throw std::invalid_argument(
            "Tracker requires consecutive sequences starting at 1");
    }

    if (result.image_width <= 0 || result.image_height <= 0) {
        throw std::invalid_argument("Invalid tracker image dimensions");
    }

    if (last_sequence_ != 0 &&
        (result.image_width != image_width_ ||
         result.image_height != image_height_)) {
        throw std::invalid_argument("Tracker image dimensions changed");
    }

    for (const auto& detection : result.detections) {
        const auto& box = detection.box;

        if (detection.class_id != 0 ||
            !std::isfinite(detection.confidence) ||
            detection.confidence < 0.0f ||
            detection.confidence > 1.0f ||
            !std::isfinite(normalized_box_distance(box, box)) ||
            box.x1 < 0.0f || box.y1 < 0.0f ||
            box.x2 > result.image_width ||
            box.y2 > result.image_height) {
            throw std::invalid_argument("Invalid person detection");
        }
    }

    std::vector<BoundingBox> predictions;
    predictions.reserve(entries_.size());

    for (auto& entry : entries_) {
        const cv::Mat& state = entry.motion.predict();

        if (!cv::checkRange(state)) {
            throw std::runtime_error("Non-finite tracking prediction");
        }

        predictions.push_back(
            make_predicted_box(state, entry.track.last_detection.box));
    }

    std::vector<bool> track_used(entries_.size(), false);
    std::vector<bool> detection_used(result.detections.size(), false);

    // Greedy one-to-one matching using the smallest remaining distance.
    while (true) {
        double best_distance = config_.max_distance;
        std::size_t best_track = entries_.size();
        std::size_t best_detection = result.detections.size();

        for (std::size_t i = 0; i < entries_.size(); ++i) {
            if (track_used[i]) {
                continue;
            }

            for (std::size_t j = 0; j < result.detections.size(); ++j) {
                if (detection_used[j]) {
                    continue;
                }

                const double distance = normalized_box_distance(
                    result.detections[j].box, predictions[i]);

                if (distance < best_distance) {
                    best_distance = distance;
                    best_track = i;
                    best_detection = j;
                }
            }
        }

        if (best_track == entries_.size()) {
            break;
        }

        auto& entry = entries_[best_track];
        const auto& detection = result.detections[best_detection];

        entry.motion.correct(make_measurement(detection.box));

        entry.track.last_detection = detection;
        entry.track.last_seen_sequence = result.sequence;
        entry.track.missed_updates = 0;

        if (entry.track.consecutive_hits < config_.min_confirmed_hits) {
            ++entry.track.consecutive_hits;
        }

        if (entry.track.consecutive_hits >= config_.min_confirmed_hits) {
            entry.track.state = TrackState::Confirmed;
        }

        track_used[best_track] = true;
        detection_used[best_detection] = true;
    }

    for (std::size_t i = 0; i < entries_.size(); ++i) {
        if (!track_used[i]) {
            entries_[i].track.consecutive_hits = 0;
            ++entries_[i].track.missed_updates;
        }
    }

    entries_.erase(
        std::remove_if(
            entries_.begin(),
            entries_.end(),
            [this](const Entry& entry) {
                return entry.track.missed_updates >
                       config_.max_missed_updates;
            }),
        entries_.end());

    for (std::size_t j = 0; j < result.detections.size(); ++j) {
        if (detection_used[j]) {
            continue;
        }

        if (next_track_id_ ==
            std::numeric_limits<std::uint64_t>::max()) {
            throw std::overflow_error("Track ID exhausted");
        }

        Entry entry;
        entry.track.track_id = next_track_id_++;
        entry.track.last_detection = result.detections[j];
        entry.track.first_sequence = result.sequence;
        entry.track.last_seen_sequence = result.sequence;
        entry.track.consecutive_hits = 1;

        if (config_.min_confirmed_hits == 1) {
            entry.track.state = TrackState::Confirmed;
        }

        entry.motion = make_motion_filter(result.detections[j].box);
        entries_.push_back(std::move(entry));
    }

    last_sequence_ = result.sequence;
    image_width_ = result.image_width;
    image_height_ = result.image_height;

    std::vector<Track> snapshot;
    snapshot.reserve(entries_.size());

    for (const auto& entry : entries_) {
        snapshot.push_back(entry.track);
    }

    return snapshot;
}

} // namespace edge_video
