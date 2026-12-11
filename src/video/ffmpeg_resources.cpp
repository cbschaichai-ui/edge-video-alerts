/*
 * 模块实现：video/ffmpeg_resources
 * 以 RAII 封装 FFmpeg 输入上下文、压缩包、解码上下文和解码帧，供读取器及诊断工具组合使用。
 * 各对象拥有对应 C API 资源，析构时释放且禁止复制；get 只借出指针，调用方不得擅自释放。
 * Packet::unref 释放包中当前内容以复用容器；这些封装不负责完整读帧循环或业务事件。
 * V4L2 打开时配置采集参数和可选的非阻塞模式；打开成功后由 FormatInput 持有设备上下文。
 */

#include "edge_video/video/ffmpeg_resources.hpp"

#ifdef EDGE_VIDEO_WITH_V4L2
extern "C" {
#include <libavdevice/avdevice.h>
#include <libavutil/dict.h>
#include <libavutil/error.h>
}
#endif

#include <cerrno>
#include <stdexcept>
#include <string>

namespace edge_video {

FormatInput::FormatInput(const char* path)
{
    if (avformat_open_input(
            &context_, path, nullptr, nullptr) < 0) {
        throw std::runtime_error("avformat_open_input failed");
    }
}

FormatInput::FormatInput(
    const char* device_path, const V4l2CaptureMode& mode, bool nonblocking)
{
#ifdef EDGE_VIDEO_WITH_V4L2
    avdevice_register_all();

    auto* input_format = av_find_input_format("video4linux2");
    if (input_format == nullptr) {
        throw std::runtime_error("FFmpeg V4L2 input is unavailable");
    }

    AVDictionary* options = nullptr;
    int status = av_dict_set(
        &options, "input_format", mode.input_format.c_str(), 0);
    if (status >= 0) {
        status = av_dict_set(
            &options, "video_size", mode.video_size.c_str(), 0);
    }
    if (status >= 0) {
        status = av_dict_set(
            &options, "framerate", mode.framerate.c_str(), 0);
    }
    if (status >= 0 && nonblocking) {
        context_ = avformat_alloc_context();
        if (context_ != nullptr) {
            context_->flags |= AVFMT_FLAG_NONBLOCK;
        } else {
            status = AVERROR(ENOMEM);
        }
    }
    if (status >= 0) {
        status = avformat_open_input(
            &context_, device_path, input_format, &options);
    }

    av_dict_free(&options);

    if (status < 0) {
        char detail[AV_ERROR_MAX_STRING_SIZE]{};
        av_strerror(status, detail, sizeof(detail));
        throw std::runtime_error(
            std::string("Failed to open V4L2 input ") +
            device_path + ": " + detail);
    }
#else
    (void)device_path;
    (void)mode;
    (void)nonblocking;
    throw std::runtime_error("This build has no V4L2 input support");
#endif
}

FormatInput::~FormatInput()
{
    avformat_close_input(&context_);
}

AVFormatContext* FormatInput::get() const
{
    return context_;
}

Packet::Packet()
{
    packet_ = av_packet_alloc();

    if (packet_ == nullptr) {
        throw std::runtime_error("av_packet_alloc failed");
    }
}

Packet::~Packet()
{
    av_packet_free(&packet_);
}

AVPacket* Packet::get() const
{
    return packet_;
}

void Packet::unref()
{
    av_packet_unref(packet_);
}

DecoderContext::DecoderContext(const AVCodec* codec)
{
    context_ = avcodec_alloc_context3(codec);

    if (context_ == nullptr) {
        throw std::runtime_error(
            "avcodec_alloc_context3 failed");
    }
}

DecoderContext::~DecoderContext()
{
    avcodec_free_context(&context_);
}

AVCodecContext* DecoderContext::get() const
{
    return context_;
}

DecodedFrame::DecodedFrame()
{
    frame_ = av_frame_alloc();

    if (frame_ == nullptr) {
        throw std::runtime_error("av_frame_alloc failed");
    }
}

DecodedFrame::~DecodedFrame()
{
    av_frame_free(&frame_);
}

AVFrame* DecodedFrame::get() const
{
    return frame_;
}

} // namespace edge_video
