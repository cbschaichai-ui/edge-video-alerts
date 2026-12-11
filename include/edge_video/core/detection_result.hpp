/*
 * 公共类型与接口：core/detection_result
 * 将一帧检测列表与来源、运行、帧号、尺寸和时间绑定，作为跟踪器及区域管理器的输入。
 * 由 Frame 复制元数据，自己持有 CPU 检测向量；不保留图像像素，也不负责执行推理。
 * 构造后检测列表为空，由调用流程填入后处理得到的原图 Detection。
 */

#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "edge_video/core/detection.hpp"
#include "edge_video/core/frame.hpp"

namespace edge_video {

struct DetectionResult {
    std::string source_id;
    std::string run_id;
    std::uint64_t sequence = 0;

    int image_width = 0;
    int image_height = 0;

    std::chrono::steady_clock::time_point received_at{};
    std::optional<MediaTimestamp> media_timestamp = std::nullopt;

    std::vector<Detection> detections;

    explicit DetectionResult(const Frame& frame)
        : source_id(frame.source_id),
          run_id(frame.run_id),
          sequence(frame.sequence),
          image_width(frame.image.cols),
          image_height(frame.image.rows),
          received_at(frame.received_at),
          media_timestamp(frame.media_timestamp)
    {
    }
};
} // namespace edge_video