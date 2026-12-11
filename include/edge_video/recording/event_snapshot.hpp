/*
 * 公共类型与接口：recording/event_snapshot
 * 为进入事件生成带区域、人员框及事件身份的 PNG 证据，并返回文件路径。
 * 只读借用 CPU Frame、检测框和区域，clone 图像后绘制；不修改原图、不拥有区域事件状态。
 * 通过 OpenCV 编码，先写同目录临时 PNG 再重命名；已有文件报错，异常向上传递，不提供崩溃恢复。
 */

#pragma once

#include "edge_video/core/frame.hpp"
#include "edge_video/core/detection.hpp"
#include "edge_video/events/zone.hpp"

#include <cstdint>
#include <filesystem>

namespace edge_video {

std::filesystem::path save_event_snapshot(
    const std::filesystem::path& directory,
    std::uint64_t event_id,
    std::uint64_t track_id,
    const Frame& frame,
    const BoundingBox& box,
    const ConvexZone& zone);

} // namespace edge_video