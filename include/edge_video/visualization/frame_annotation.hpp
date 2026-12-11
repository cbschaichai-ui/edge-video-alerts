/*
 * 公共类型与接口：visualization/frame_annotation
 * 提供区域轮廓绘制及带轨迹编号、IN/OUT 标签的调试图片保存，供主流程和事件抓拍复用。
 * 全部在 CPU 上执行；draw_zone_outline 修改调用者提供的图像，save_tracking_frame 先 clone 原图再绘制。
 * 仅借用帧、轨迹和可选区域，不保存引用或管理事件；区域指针为空时只绘制轨迹。
 */

#pragma once

#include "edge_video/core/frame.hpp"
#include "edge_video/events/zone.hpp"
#include "edge_video/tracking/track.hpp"

#include <filesystem>
#include <vector>

namespace edge_video {

// Draws into the caller-owned image; retains no reference to it.
void draw_zone_outline(cv::Mat& image, const ConvexZone& zone);

// Clones the frame before drawing. A null zone disables zone annotations.
std::filesystem::path save_tracking_frame(
    const std::filesystem::path& output_prefix,
    const Frame& frame,
    const std::vector<Track>& visible_tracks,
    const ConvexZone* zone);

} // namespace edge_video
