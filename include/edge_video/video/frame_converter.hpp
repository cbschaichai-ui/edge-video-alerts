/*
 * 公共类型与接口：video/frame_converter
 * 使用 libswscale 将解码后的 AVFrame 转换为独立 CPU BGR cv::Mat，供预处理、绘图及帧保留使用。
 * 只借用输入帧，局部 RAII 对象管理转换上下文；返回图像不依赖解码器下一次复用输入缓冲。
 * 支持有限范围 SMPTE170M YUV420P，以及全范围 BT470BG 平面 YUV422P（含 YUVJ422P）。
 * 元数据缺失时沿用有限范围、SMPTE170M 和左侧色度位置的默认值。
 */

#pragma once

extern "C" {
#include <libavutil/frame.h>
}

#include <opencv2/core.hpp>

namespace edge_video {

cv::Mat convert_frame_to_bgr(const AVFrame* frame);

} // namespace edge_video