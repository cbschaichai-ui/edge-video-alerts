/*
 * 模块实现：video/ffmpeg_reader
 * 封装FFmpeg 文件或 V4L2 设备读入、视频解码及排空，逐次向调用方交付带身份和媒体时间的 Frame。
 * 拥有解封装、解码、包和解码帧资源；转换后输出独立 CPU BGR 像素，不交付解码器内部缓冲引用。
 * 正常 EOF 返回 EndOfStream，非阻塞 V4L2 暂无包时返回 NoFrame，其他读取错误上抛。
 * MJPEG 回调借用压缩包字节与 PTS，包在解码提交后由读取器释放。
 */

#include "edge_video/video/ffmpeg_reader.hpp"
#include "edge_video/video/frame_converter.hpp"

extern "C" {
#include <libavutil/error.h>
}

#include <cerrno>
#include <chrono>
#include <stdexcept>
#include <string>
#include <utility>

namespace edge_video {
FfmpegVideoReader::FfmpegVideoReader(
    const std::string& path,
    const std::string& source_id,
    const std::string& run_id,
    const std::optional<V4l2CaptureMode>& v4l2,
    bool nonblocking_v4l2)
    : source_id_(source_id),
      run_id_(run_id),
      input_(v4l2 ? FormatInput(path.c_str(), *v4l2, nonblocking_v4l2)
                  : FormatInput(path.c_str()))
{
    if (source_id_.empty() || run_id_.empty()) {
        throw std::invalid_argument(
            "source_id and run_id must not be empty");
    }
    AVFormatContext* context = input_.get();

    // V4L2 exposes the negotiated MJPEG stream in its header. Packet probing
    // can wait for data, so skip it for the nonblocking capture thread.
    if (!(context->flags & AVFMT_FLAG_NONBLOCK) &&
        avformat_find_stream_info(context, nullptr) < 0) {
        throw std::runtime_error(
            "avformat_find_stream_info failed");
    }

    video_index_ = av_find_best_stream(
        context, AVMEDIA_TYPE_VIDEO,
        -1, -1, nullptr, 0);

    if (video_index_ < 0) {
        throw std::runtime_error(
            "Failed to select video stream");
    }

    const AVStream* stream = context->streams[video_index_];

    time_base_ = stream->time_base;

    if (time_base_.num <= 0 || time_base_.den <= 0) {
        throw std::runtime_error("Invalid video time base");
    }

    const AVCodec* codec =
        avcodec_find_decoder(stream->codecpar->codec_id);

    if (codec == nullptr) {
        throw std::runtime_error("No matching decoder found");
    }

    decoder_ = std::make_unique<DecoderContext>(codec);

    AVCodecContext* codec_context = decoder_->get();

    if (avcodec_parameters_to_context(
            codec_context, stream->codecpar) < 0) {
        throw std::runtime_error(
            "avcodec_parameters_to_context failed");
    }

    codec_context->pkt_timebase = time_base_;

    if (avcodec_open2(codec_context, codec, nullptr) < 0) {
        throw std::runtime_error("avcodec_open2 failed");
    }
}

bool FfmpegVideoReader::set_mjpeg_packet_callback(
    MjpegPacketCallback callback)
{
    if (decoder_->get()->codec_id != AV_CODEC_ID_MJPEG) {
        return false;
    }

    mjpeg_packet_callback_ = std::move(callback);
    return true;
}

bool FfmpegVideoReader::send_next_packet()
{
    while (true) {
        const int read_status =
            av_read_frame(input_.get(), packet_.get());

        if (read_status == AVERROR_EOF) {
            const int send_status =
                avcodec_send_packet(decoder_->get(), nullptr);

            if (send_status < 0) {
                throw std::runtime_error(
                    "Failed to start decoder drain: " +
                    std::to_string(send_status));
            }

            state_ = State::Draining;
            return true;
        }

        if (read_status == AVERROR(EAGAIN) &&
            (input_.get()->flags & AVFMT_FLAG_NONBLOCK)) {
            return false;
        }
        if (read_status < 0) {
            throw std::runtime_error(
                "av_read_frame failed: " +
                std::to_string(read_status));
        }

        if (packet_.get()->stream_index != video_index_) {
            packet_.unref();
            continue;
        }

        if (mjpeg_packet_callback_ &&
            packet_.get()->data != nullptr &&
            packet_.get()->size > 0) {
            std::optional<MediaTimestamp> timestamp;
            if (packet_.get()->pts != AV_NOPTS_VALUE) {
                timestamp = MediaTimestamp{packet_.get()->pts, time_base_.num, time_base_.den};
            }
            mjpeg_packet_callback_(
                packet_.get()->data,
                static_cast<std::size_t>(packet_.get()->size), timestamp);
        }

        const int send_status =
            avcodec_send_packet(decoder_->get(), packet_.get());

        packet_.unref();

        if (send_status < 0) {
            throw std::runtime_error(
                "avcodec_send_packet failed: " +
                std::to_string(send_status));
        }

        return true;
    }
}

ReadStatus FfmpegVideoReader::read(Frame& frame)
{
    if (state_ == State::Finished) {
        return ReadStatus::EndOfStream;
    }

    if (state_ == State::Failed) {
        throw std::runtime_error("Reader is in failed state");
    }

    AVCodecContext* codec_context = decoder_->get();
    AVFrame* decoded = decoded_frame_.get();

    try {
        while (true) {
            const int receive_status =
                avcodec_receive_frame(codec_context, decoded);

            if (receive_status >= 0) {
                Frame next;

                next.source_id = source_id_;
                next.run_id = run_id_;
                next.image = convert_frame_to_bgr(decoded);
                next.received_at = std::chrono::steady_clock::now();
                next.sequence = sequence_ + 1;

                if (decoded->pts != AV_NOPTS_VALUE) {
                    next.media_timestamp = MediaTimestamp{
                        decoded->pts,
                        time_base_.num,
                        time_base_.den
                    };
                }

                av_frame_unref(decoded);

                frame = std::move(next);
                ++sequence_;

                return ReadStatus::FrameReady;
            }

            if (receive_status == AVERROR_EOF) {
                if (state_ != State::Draining) {
                    throw std::runtime_error(
                        "Decoder ended before input EOF");
                }

                state_ = State::Finished;
                return ReadStatus::EndOfStream;
            }

            if (receive_status != AVERROR(EAGAIN)) {
                throw std::runtime_error(
                    "avcodec_receive_frame failed: " +
                    std::to_string(receive_status));
            }

            if (state_ == State::Draining) {
                throw std::runtime_error(
                    "Decoder requested input after drain started");
            }

            if (!send_next_packet()) {
                return ReadStatus::NoFrame;
            }
        }
    } catch (...) {
        state_ = State::Failed;
        packet_.unref();
        av_frame_unref(decoded);
        throw;
    }
}

} // namespace edge_video
