/*
 * 公共类型与接口：core/frame
 * 定义视频帧及媒体时间，作为读取、检测和证据保存之间的公共数据。
 * image 是 CPU BGR 图像；cv::Mat 通过引用计数管理像素，复制 Frame 默认共享像素，独立修改需 clone。
 * source_id/run_id/sequence 标识帧；媒体 PTS 与 time_base 用于视频时间，received_at 用于单调时钟观测。
 */

#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

#include <opencv2/core.hpp>

namespace edge_video {

struct MediaTimestamp {
    std::int64_t pts = 0;
    std::int32_t time_base_num = 0;
    std::int32_t time_base_den = 1;
};

struct Frame {
    std::string source_id;
    std::string run_id;

    std::uint64_t sequence = 0;
    cv::Mat image;

    std::chrono::steady_clock::time_point received_at{};

    std::optional<MediaTimestamp> media_timestamp = std::nullopt;
};

} // namespace edge_video
