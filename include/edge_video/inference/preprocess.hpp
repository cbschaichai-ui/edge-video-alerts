/*
 * 公共类型与接口：inference/preprocess
 * 将 CPU BGR 图像缩放补边，并转换为归一化 RGB FP32 CHW 张量，供 TrtRunner 推理。
 * 输入图像只读借用；返回值拥有 CPU tensor 向量及 letterbox 变换，不保留输入图像引用。
 * OpenCV 完成缩放与补边，本模块整理通道和数值布局；GPU 上传由 TrtRunner 负责。
 */

#pragma once

#include "edge_video/inference/letterbox.hpp"

#include <vector>

#include <opencv2/core.hpp>

namespace edge_video {

struct PreprocessedImage {
    LetterboxTransform transform;
    std::vector<float> tensor;
};

PreprocessedImage preprocess_bgr_cpu(
    const cv::Mat& image,
    int target_width = 640,
    int target_height = 640);

} // namespace edge_video