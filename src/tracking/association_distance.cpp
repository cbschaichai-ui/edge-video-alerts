/*
 * 模块实现：tracking/association_distance
 * 计算检测框与预测框的关联距离，供 PersonTracker 的一对一匹配使用。
 * 在 CPU 上比较底边中心位移和宽高比例变化；距离越小越相似，非法框返回正无穷。
 * 借鉴 Frigate v0.18.2 的距离函数，非原创算法或完整 Norfair 移植；来源见 LICENSES/Frigate-MIT.txt。
 */

#include "edge_video/tracking/association_distance.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

// Adapted from Frigate v0.18.2:
// frigate/track/norfair_tracker.py, distance().
// Source attribution and upstream MIT notice:
// LICENSES/Frigate-MIT.txt

namespace edge_video {

namespace {

bool is_valid_box(const BoundingBox& box)
{
    return std::isfinite(box.x1) &&
           std::isfinite(box.y1) &&
           std::isfinite(box.x2) &&
           std::isfinite(box.y2) &&
           box.x2 > box.x1 &&
           box.y2 > box.y1;
}

} // namespace

double normalized_box_distance(
    const BoundingBox& detection,
    const BoundingBox& estimate)
{
    if (!is_valid_box(detection) || !is_valid_box(estimate)) {
        return std::numeric_limits<double>::infinity();
    }

    const double detection_width =
        static_cast<double>(detection.x2) - detection.x1;
    const double detection_height =
        static_cast<double>(detection.y2) - detection.y1;

    const double estimate_width =
        static_cast<double>(estimate.x2) - estimate.x1;
    const double estimate_height =
        static_cast<double>(estimate.y2) - estimate.y1;

    const double detection_center_x =
        (static_cast<double>(detection.x1) + detection.x2) * 0.5;
    const double estimate_center_x =
        (static_cast<double>(estimate.x1) + estimate.x2) * 0.5;

    const double relative_x =
        (detection_center_x - estimate_center_x) / estimate_width;
    const double relative_y =
        (static_cast<double>(detection.y2) - estimate.y2) /
        estimate_height;

    const double width_change =
        std::max(detection_width, estimate_width) /
        std::min(detection_width, estimate_width) - 1.0;
    const double height_change =
        std::max(detection_height, estimate_height) /
        std::min(detection_height, estimate_height) - 1.0;

    return std::sqrt(
        relative_x * relative_x +
        relative_y * relative_y +
        width_change * width_change +
        height_change * height_change);
}

} // namespace edge_video
