/*
 * 公共类型与接口：video/ffmpeg_resources
 * 以 RAII 封装 FFmpeg 输入上下文、压缩包、解码上下文和解码帧，供读取器及诊断工具组合使用。
 * 各对象拥有对应 C API 资源，析构时释放且禁止复制；get 只借出指针，调用方不得擅自释放。
 * Packet::unref 释放包中当前内容以复用容器；这些封装不负责完整读帧循环或业务事件。
 * FormatInput 可打开视频文件，或在启用 V4L2 时按指定模式打开摄像头，采集线程可选择非阻塞读包。
 */

#pragma once
#include "edge_video/video/v4l2_capture_mode.hpp"

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavcodec/packet.h>
#include <libavutil/frame.h>
}

namespace edge_video {

class FormatInput {
public:
    explicit FormatInput(const char* path);
    FormatInput(const char* device_path, const V4l2CaptureMode& mode,
                bool nonblocking = false);
    ~FormatInput();

    FormatInput(const FormatInput&) = delete;
    FormatInput& operator=(const FormatInput&) = delete;

    AVFormatContext* get() const;

private:
    AVFormatContext* context_ = nullptr;
};

class Packet {
public:
    Packet();
    ~Packet();

    Packet(const Packet&) = delete;
    Packet& operator=(const Packet&) = delete;

    AVPacket* get() const;
    void unref();

private:
    AVPacket* packet_ = nullptr;
};

class DecoderContext {
public:
    explicit DecoderContext(const AVCodec* codec);
    ~DecoderContext();

    DecoderContext(const DecoderContext&) = delete;
    DecoderContext& operator=(const DecoderContext&) = delete;

    AVCodecContext* get() const;

private:
    AVCodecContext* context_ = nullptr;
};

class DecodedFrame {
public:
    DecodedFrame();
    ~DecodedFrame();

    DecodedFrame(const DecodedFrame&) = delete;
    DecodedFrame& operator=(const DecodedFrame&) = delete;

    AVFrame* get() const;

private:
    AVFrame* frame_ = nullptr;
};

} // namespace edge_video
