/*
 * 模块实现：inference/letterbox
 * 计算等比例缩放和补边参数，供 CPU 预处理以及检测框坐标还原共用。
 * 仅处理 CPU 尺寸及几何数值，返回变换记录；不分配图像、不执行缩放或 GPU 操作。
 * 保留原图尺寸、目标尺寸、缩放比例和各侧补边，使前处理与后处理使用同一几何约定。
 */

#include "edge_video/inference/letterbox.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace edge_video {

namespace {

int round_half_to_even(double value)
{
    const double lower = std::floor(value);
    const double fraction = value - lower;
    const int integer = static_cast<int>(lower);

    if (fraction < 0.5) {
        return integer;
    }

    if (fraction > 0.5) {
        return integer + 1;
    }

    return integer % 2 == 0 ? integer : integer + 1;
}

} // namespace

LetterboxTransform make_letterbox_transform(
    int source_width,
    int source_height,
    int target_width,
    int target_height)
{
    if (source_width <= 0 || source_height <= 0
        || target_width <= 0 || target_height <= 0) {
        throw std::invalid_argument("Image dimensions must be positive");
    }

    LetterboxTransform transform;
    transform.source_width = source_width;
    transform.source_height = source_height;
    transform.target_width = target_width;
    transform.target_height = target_height;

    transform.scale = std::min(
        static_cast<double>(target_width) / source_width,
        static_cast<double>(target_height) / source_height);

    transform.resized_width =
        round_half_to_even(source_width * transform.scale);
    transform.resized_height =
        round_half_to_even(source_height * transform.scale);

    if (transform.resized_width <= 0 || transform.resized_height <= 0
        || transform.resized_width > target_width
        || transform.resized_height > target_height) {
        throw std::invalid_argument("Invalid resized image dimensions");
    }

    const int padding_width = target_width - transform.resized_width;
    const int padding_height = target_height - transform.resized_height;

    transform.pad_left = padding_width / 2;
    transform.pad_right = padding_width - transform.pad_left;
    transform.pad_top = padding_height / 2;
    transform.pad_bottom = padding_height - transform.pad_top;

    return transform;
}

} // namespace edge_video
