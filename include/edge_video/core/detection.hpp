/*
 * 公共类型与接口：core/detection
 * 定义检测框、置信度和类别，供后处理、跟踪、区域判断及绘图使用。
 * 结构体仅保存 CPU 数值，不拥有图像或 GPU 内存；BoundingBox 使用 x1/y1/x2/y2 表示框。
 * 框的坐标空间由使用方明确：ModelCandidate 使用模型空间，Detection 在本项目流水线中使用原图空间。
 */

#pragma once

#include <cstdint>

namespace edge_video {

struct BoundingBox {
    float x1 = 0.0f;
    float y1 = 0.0f;
    float x2 = 0.0f;
    float y2 = 0.0f;
};

struct Detection {
    BoundingBox box;
    float confidence = 0.0f;
    std::int32_t class_id = -1;
};

} // namespace edge_video
