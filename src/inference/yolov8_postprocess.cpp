/*
 * 模块实现：inference/yolov8_postprocess
 * 解析 YOLOv8 原始输出，完成置信度筛选、同类别 NMS 和 letterbox 坐标还原。
 * 输入输出均为 CPU 数值或向量，不访问 GPU；使用预处理生成的变换，将模型空间框还原到原图。
 * 解析和 NMS 保留多类别能力，视频流程自行筛选人员；本模块不负责跨帧跟踪或区域事件。
 */

#include "edge_video/inference/yolov8_postprocess.hpp"

#include <cmath>
#include <stdexcept>
#include <algorithm>

namespace edge_video {

std::vector<ModelCandidate> decode_yolov8_candidates(
    const std::vector<float>& output,
    float confidence_threshold)
{
    constexpr std::size_t candidate_count = 8400;
    constexpr std::size_t class_count = 80;
    constexpr std::size_t channel_count = 4 + class_count;

    if (output.size() != channel_count * candidate_count) {
        throw std::invalid_argument("Expected YOLOv8 output [1,84,8400]");
    }

    if (!std::isfinite(confidence_threshold)
        || confidence_threshold < 0.0F
        || confidence_threshold > 1.0F) {
        throw std::invalid_argument("Invalid confidence threshold");
    }

    for (float value : output) {
        if (!std::isfinite(value)) {
            throw std::invalid_argument("Output contains non-finite values");
        }
    }

    std::vector<ModelCandidate> candidates;

    for (std::size_t i = 0; i < candidate_count; ++i) {
        float best_score = 0.0F;
        std::int32_t best_class = 0;

        for (std::size_t class_id = 0; class_id < class_count; ++class_id) {
            const float score =
                output[(4 + class_id) * candidate_count + i];

            if (score < 0.0F || score > 1.0F) {
                throw std::invalid_argument("Class score outside [0,1]");
            }

            if (score > best_score) {
                best_score = score;
                best_class = static_cast<std::int32_t>(class_id);
            }
        }

        if (best_score <= confidence_threshold) {
            continue;
        }

        const float center_x = output[i];
        const float center_y = output[candidate_count + i];
        const float width = output[2 * candidate_count + i];
        const float height = output[3 * candidate_count + i];

        if (width < 0.0F || height < 0.0F) {
            throw std::invalid_argument("Negative candidate width or height");
        }

        ModelCandidate candidate;
        candidate.model_box.x1 = center_x - width / 2.0F;
        candidate.model_box.y1 = center_y - height / 2.0F;
        candidate.model_box.x2 = center_x + width / 2.0F;
        candidate.model_box.y2 = center_y + height / 2.0F;
        candidate.confidence = best_score;
        candidate.class_id = best_class;
        candidate.source_index = i;

        candidates.push_back(candidate);
    }

    return candidates;
}

namespace {

double intersection_over_union(
    const BoundingBox& a,
    const BoundingBox& b)
{
    const double intersection_width = std::max(
        0.0,
        static_cast<double>(std::min(a.x2, b.x2))
            - std::max(a.x1, b.x1));

    const double intersection_height = std::max(
        0.0,
        static_cast<double>(std::min(a.y2, b.y2))
            - std::max(a.y1, b.y1));

    const double intersection = intersection_width * intersection_height;

    const double area_a =
        (static_cast<double>(a.x2) - a.x1)
        * (static_cast<double>(a.y2) - a.y1);
    const double area_b =
        (static_cast<double>(b.x2) - b.x1)
        * (static_cast<double>(b.y2) - b.y1);

    const double union_area = area_a + area_b - intersection;
    return union_area > 0.0 ? intersection / union_area : 0.0;
}

} // namespace

std::vector<ModelCandidate> class_aware_nms(
    std::vector<ModelCandidate> candidates,
    float iou_threshold,
    std::size_t max_detections)
{
    if (!std::isfinite(iou_threshold)
        || iou_threshold < 0.0F
        || iou_threshold > 1.0F
        || max_detections == 0) {
        throw std::invalid_argument("Invalid NMS settings");
    }

    for (const auto& candidate : candidates) {
        const auto& box = candidate.model_box;

        if (!std::isfinite(candidate.confidence)
            || candidate.confidence < 0.0F
            || candidate.confidence > 1.0F
            || candidate.class_id < 0
            || candidate.class_id >= 80
            || !std::isfinite(box.x1)
            || !std::isfinite(box.y1)
            || !std::isfinite(box.x2)
            || !std::isfinite(box.y2)
            || box.x2 < box.x1
            || box.y2 < box.y1) {
            throw std::invalid_argument("Invalid NMS candidate");
        }
    }

    std::stable_sort(
        candidates.begin(),
        candidates.end(),
        [](const ModelCandidate& a, const ModelCandidate& b) {
            if (a.confidence != b.confidence) {
                return a.confidence > b.confidence;
            }
            return a.source_index < b.source_index;
        });

    std::vector<ModelCandidate> kept;
    kept.reserve(std::min(max_detections, candidates.size()));

    for (const auto& candidate : candidates) {
        bool suppressed = false;

        for (const auto& selected : kept) {
            if (candidate.class_id == selected.class_id
                && intersection_over_union(
                    candidate.model_box, selected.model_box)
                    > iou_threshold) {
                suppressed = true;
                break;
            }
        }

        if (!suppressed) {
            kept.push_back(candidate);

            if (kept.size() == max_detections) {
                break;
            }
        }
    }

    return kept;
}

Detection restore_detection(
    const ModelCandidate& candidate,
    const LetterboxTransform& transform)
{
    const float scale = static_cast<float>(transform.scale);

    if (transform.source_width <= 0
        || transform.source_height <= 0
        || !std::isfinite(scale)
        || scale <= 0.0F
        || transform.pad_left < 0
        || transform.pad_top < 0) {
        throw std::invalid_argument("Invalid coordinate transform");
    }

    const auto& box = candidate.model_box;

    if (!std::isfinite(box.x1) || !std::isfinite(box.y1)
        || !std::isfinite(box.x2) || !std::isfinite(box.y2)
        || box.x2 < box.x1 || box.y2 < box.y1) {
        throw std::invalid_argument("Invalid model box");
    }

    const float left = static_cast<float>(transform.pad_left);
    const float top = static_cast<float>(transform.pad_top);
    const float width = static_cast<float>(transform.source_width);
    const float height = static_cast<float>(transform.source_height);

    Detection detection;
    detection.class_id = candidate.class_id;
    detection.confidence = candidate.confidence;

    detection.box.x1 = std::clamp((box.x1 - left) / scale, 0.0F, width);
    detection.box.y1 = std::clamp((box.y1 - top) / scale, 0.0F, height);
    detection.box.x2 = std::clamp((box.x2 - left) / scale, 0.0F, width);
    detection.box.y2 = std::clamp((box.y2 - top) / scale, 0.0F, height);

    return detection;
}

} // namespace edge_video