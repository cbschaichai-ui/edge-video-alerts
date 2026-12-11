/*
 * 公共类型与接口：tracking/association_distance
 * 计算检测框与预测框的关联距离，供 PersonTracker 的一对一匹配使用。
 * 在 CPU 上比较底边中心位移和宽高比例变化；距离越小越相似，非法框返回正无穷。
 * 借鉴 Frigate v0.18.2 的距离函数，非原创算法或完整 Norfair 移植；来源见 LICENSES/Frigate-MIT.txt。
 */

#pragma once

#include "edge_video/core/detection.hpp"

namespace edge_video {

// Smaller means more similar. Invalid boxes return positive infinity.
// The argument order matters: displacement uses the estimate's dimensions.
double normalized_box_distance(
    const BoundingBox& detection,
    const BoundingBox& estimate);

} // namespace edge_video