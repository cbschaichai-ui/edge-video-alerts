/*
 * 公共类型与接口：tracking/person_tracker
 * 将逐帧人员检测关联为连续轨迹，管理候选确认、短时漏检保留和超时删除。
 * 拥有 CPU 轨迹及 OpenCV KalmanFilter 状态；借用 DetectionResult，返回 Track 列表，不拥有图像或 GPU 内存。
 * 使用底边中心预测、归一化框距离及贪心一对一关联；要求同一来源/运行、连续帧号及固定图像尺寸。
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <opencv2/video/tracking.hpp>

#include "edge_video/core/detection_result.hpp"
#include "edge_video/tracking/track.hpp"

namespace edge_video {

struct PersonTrackerConfig {
    double max_distance = 1.0;
    std::uint64_t min_confirmed_hits = 3;
    std::uint64_t max_missed_updates = 5;
};

class PersonTracker {
public:
    PersonTracker(
        const std::string& source_id,
        const std::string& run_id,
        const PersonTrackerConfig& config = PersonTrackerConfig{});

    PersonTracker(const PersonTracker&) = delete;
    PersonTracker& operator=(const PersonTracker&) = delete;

    std::vector<Track> update(const DetectionResult& result);

private:
    struct Entry {
        Track track;
        cv::KalmanFilter motion;
    };

    std::string source_id_;
    std::string run_id_;
    PersonTrackerConfig config_;

    std::vector<Entry> entries_;

    std::uint64_t next_track_id_ = 1;
    std::uint64_t last_sequence_ = 0;

    int image_width_ = 0;
    int image_height_ = 0;
};

} // namespace edge_video
