/*
 * 公共类型与接口：inference/yolov8_postprocess
 * 解析 YOLOv8 原始输出，完成置信度筛选、同类别 NMS 和 letterbox 坐标还原。
 * 输入输出均为 CPU 数值或向量，不访问 GPU；使用预处理生成的变换，将模型空间框还原到原图。
 * 解析和 NMS 保留多类别能力，视频流程自行筛选人员；本模块不负责跨帧跟踪或区域事件。
 */

#pragma once

#include "edge_video/core/detection.hpp"
#include "edge_video/inference/letterbox.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace edge_video {

struct ModelCandidate {
    BoundingBox model_box;
    float confidence = 0.0F;
    std::int32_t class_id = -1;
    std::size_t source_index = 0;
};

std::vector<ModelCandidate> decode_yolov8_candidates(
    const std::vector<float>& output,
    float confidence_threshold = 0.25F);

std::vector<ModelCandidate> class_aware_nms(
    std::vector<ModelCandidate> candidates,
    float iou_threshold = 0.45F,
    std::size_t max_detections = 300);

Detection restore_detection(
    const ModelCandidate& candidate,
    const LetterboxTransform& transform);
} // namespace edge_video