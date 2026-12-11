/*
 * 公共类型与接口：video/ffmpeg_reader
 * 封装FFmpeg 文件或 V4L2 设备读入、视频解码及排空，逐次向调用方交付带身份和媒体时间的 Frame。
 * 拥有解封装、解码、包和解码帧资源；转换后输出独立 CPU BGR 像素，不交付解码器内部缓冲引用。
 * 正常 EOF 返回 EndOfStream，非阻塞 V4L2 暂无包时返回 NoFrame，其他读取错误上抛。
 * MJPEG 回调在调用期间借用 CPU 包字节及媒体时间，包由读取器释放。
 */

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <optional>
#include <cstddef>
#include <functional>

#include "edge_video/core/frame.hpp"
#include "edge_video/video/ffmpeg_resources.hpp"
#include "edge_video/video/read_status.hpp"

namespace edge_video {

class FfmpegVideoReader {
public:
    explicit FfmpegVideoReader(
        const std::string& path,
        const std::string& source_id,
        const std::string& run_id,
        const std::optional<V4l2CaptureMode>& v4l2 = std::nullopt,
        bool nonblocking_v4l2 = false);

    FfmpegVideoReader(const FfmpegVideoReader&) = delete;
    FfmpegVideoReader& operator=(const FfmpegVideoReader&) = delete;

    ReadStatus read(Frame& frame);

    using MjpegPacketCallback =
        std::function<void(const std::uint8_t*, std::size_t,
                           const std::optional<MediaTimestamp>&)>;

    bool set_mjpeg_packet_callback(MjpegPacketCallback callback);

private:
    enum class State {
        Reading,
        Draining,
        Finished,
        Failed
    };

    bool send_next_packet();

    std::string source_id_;
    std::string run_id_;

    FormatInput input_;
    std::unique_ptr<DecoderContext> decoder_;
    Packet packet_;
    DecodedFrame decoded_frame_;
    MjpegPacketCallback mjpeg_packet_callback_;

    int video_index_ = -1;
    AVRational time_base_{0, 1};

    State state_ = State::Reading;
    std::uint64_t sequence_ = 0;
};

} // namespace edge_video
