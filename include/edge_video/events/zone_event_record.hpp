/*
 * 公共类型：events/zone_event_record
 * 保存区域事件身份、转换、媒体时间和可选进入框，供管理器、协调器与存储传递。
 * 自己拥有 CPU 字符串和数值，不持有图像、轨迹管理器或数据库连接。
 */

#pragma once

#include "edge_video/core/detection.hpp"
#include "edge_video/events/zone_transition.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace edge_video {

struct ZoneEventRecord {
    std::string source_id;
    std::string run_id;
    std::string zone_id;

    std::uint64_t event_id = 0;
    std::uint64_t track_id = 0;
    std::uint64_t sequence = 0;

    ZoneTransition transition = ZoneTransition::Entered;
    double media_seconds = 0.0;

    std::optional<BoundingBox> entered_box;
};

} // namespace edge_video
