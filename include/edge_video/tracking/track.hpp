/*
 * 公共类型与接口：tracking/track
 * 定义对外输出的轨迹状态，供主流程筛选可见目标，并传给区域判断和绘图模块。
 * 仅保存 CPU 检测框、轨迹编号、帧号和计数；运动滤波器由 PersonTracker 内部持有。
 * Confirmed 且 missed_updates 为 0 才是当前可见确认轨迹；漏检保留的 last_detection 不代表当前帧观测。
 */

#pragma once

#include <cstdint>

#include "edge_video/core/detection.hpp"

namespace edge_video {

enum class TrackState {
    Tentative,
    Confirmed
};

struct Track {
    std::uint64_t track_id = 0;
    TrackState state = TrackState::Tentative;

    Detection last_detection;

    std::uint64_t first_sequence = 0;
    std::uint64_t last_seen_sequence = 0;

    std::uint64_t consecutive_hits = 0;
    std::uint64_t missed_updates = 0;
};

} // namespace edge_video