/*
 * 公共类型与接口：inference/letterbox
 * 计算等比例缩放和补边参数，供 CPU 预处理以及检测框坐标还原共用。
 * 仅处理 CPU 尺寸及几何数值，返回变换记录；不分配图像、不执行缩放或 GPU 操作。
 * 保留原图尺寸、目标尺寸、缩放比例和各侧补边，使前处理与后处理使用同一几何约定。
 */

#pragma once

namespace edge_video {

struct LetterboxTransform {
    int source_width = 0;
    int source_height = 0;

    int target_width = 0;
    int target_height = 0;

    double scale = 0.0;

    int resized_width = 0;
    int resized_height = 0;

    int pad_left = 0;
    int pad_top = 0;
    int pad_right = 0;
    int pad_bottom = 0;
};

LetterboxTransform make_letterbox_transform(
    int source_width,
    int source_height,
    int target_width = 640,
    int target_height = 640);

} // namespace edge_video
