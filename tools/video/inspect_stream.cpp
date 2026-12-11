extern "C" {
#include <libavcodec/packet.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/error.h>
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/rational.h>
#include <libavutil/pixdesc.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

#include <exception>
#include <iostream>
#include <stdexcept>
#include <cstdint>
#include <cerrno>
#include <iomanip>
#include <string>
#include <cstddef>
#include <limits>
#include <memory>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>

#include "edge_video/video/frame_converter.hpp"
#include "edge_video/video/ffmpeg_resources.hpp"

const char* name_or_unknown(const char* name)
{
    return name != nullptr ? name : "unknown";
}

void print_frame_layout(const AVFrame* frame)
{
    const AVPixelFormat pixel_format =
        static_cast<AVPixelFormat>(frame->format);

    std::cout << "Pixel format: "
              << name_or_unknown(av_get_pix_fmt_name(pixel_format))
              << ", id=" << frame->format << '\n';

    std::cout << "Color range: "
              << name_or_unknown(
                     av_color_range_name(frame->color_range))
              << ", id=" << frame->color_range << '\n';

    std::cout << "YUV matrix: "
              << name_or_unknown(
                     av_color_space_name(frame->colorspace))
              << ", id=" << frame->colorspace << '\n';

    std::cout << "Color primaries: "
              << name_or_unknown(
                     av_color_primaries_name(frame->color_primaries))
              << ", id=" << frame->color_primaries << '\n';

    std::cout << "Transfer: "
              << name_or_unknown(
                     av_color_transfer_name(frame->color_trc))
              << ", id=" << frame->color_trc << '\n';

    std::cout << "Chroma location: "
              << name_or_unknown(
                     av_chroma_location_name(frame->chroma_location))
              << ", id=" << frame->chroma_location << '\n';

    for (int plane = 0; plane < AV_NUM_DATA_POINTERS; ++plane) {
        std::cout << "Plane " << plane
                  << ": present=" << (frame->data[plane] != nullptr)
                  << ", linesize=" << frame->linesize[plane]
                  << '\n';
    }
}

int receive_frames(
    AVCodecContext* decoder,
    AVFrame* frame,
    AVRational time_base,
    std::uint64_t& frame_count,
    cv::Mat& first_bgr)
{
    while (true) {
        const int status = avcodec_receive_frame(decoder, frame);

        if (status == AVERROR(EAGAIN) || status == AVERROR_EOF) {
            return status;
        }

        if (status < 0) {
            throw std::runtime_error(
                "avcodec_receive_frame failed: " +
                std::to_string(status));
        }

        ++frame_count;

        if (frame_count == 1) {
            print_frame_layout(frame);
            first_bgr = edge_video::convert_frame_to_bgr(frame);
        }

        std::cout << "Decoded frame: n=" << frame_count
                  << ", size=" << frame->width << 'x'
                  << frame->height
                  << ", pts=";

        if (frame->pts == AV_NOPTS_VALUE) {
            std::cout << "NA, pts_seconds=NA\n";
        } else {
            const double seconds = frame->pts * av_q2d(time_base);

            std::cout << frame->pts
                      << ", pts_seconds=" << seconds << '\n';
        }

        av_frame_unref(frame);
    }
}

int send_and_receive(
    AVCodecContext* decoder,
    const AVPacket* packet,
    AVFrame* frame,
    AVRational time_base,
    std::uint64_t& frame_count,
    cv::Mat& first_bgr)
{
    int status = avcodec_send_packet(decoder, packet);

    if (status == AVERROR(EAGAIN)) {
        const int receive_status = receive_frames(
            decoder, frame, time_base, frame_count, first_bgr);

        if (receive_status == AVERROR_EOF) {
            throw std::runtime_error(
                "Decoder ended before packet was accepted");
        }

        status = avcodec_send_packet(decoder, packet);
    }

    if (status < 0) {
        throw std::runtime_error(
            "avcodec_send_packet failed: " +
            std::to_string(status));
    }

    return receive_frames(
        decoder, frame, time_base, frame_count, first_bgr);
}


int main(int argc, char* argv[])
{
    if (argc != 3) {
        std::cerr << "Usage: " << argv[0]
                  << " <video_path> <output_png>\n";
        return 2;
    }

    try {
        edge_video::FormatInput input(argv[1]);
        AVFormatContext* context = input.get();

        if (avformat_find_stream_info(context, nullptr) < 0) {
            throw std::runtime_error(
                "avformat_find_stream_info failed");
        }

        const int video_index = av_find_best_stream(
            context, AVMEDIA_TYPE_VIDEO,
            -1, -1, nullptr, 0);

        if (video_index < 0) {
            throw std::runtime_error("Failed to select video stream");
        }

        const AVStream* stream = context->streams[video_index];

        std::cout << "Video stream index: "
                  << video_index << '\n';

        std::cout << "Time base: "
                  << stream->time_base.num << '/'
                  << stream->time_base.den << '\n';

        std::cout << "Average frame rate: "
                  << stream->avg_frame_rate.num << '/'
                  << stream->avg_frame_rate.den << '\n';

        const AVCodec* codec =
            avcodec_find_decoder(stream->codecpar->codec_id);

        if (codec == nullptr) {
            throw std::runtime_error("No matching decoder found");
        }

        edge_video::DecoderContext decoder(codec);
        AVCodecContext* codec_context = decoder.get();

        if (avcodec_parameters_to_context(
                codec_context, stream->codecpar) < 0) {
            throw std::runtime_error(
                "avcodec_parameters_to_context failed");
        }

        codec_context->pkt_timebase = stream->time_base;

        if (avcodec_open2(codec_context, codec, nullptr) < 0) {
            throw std::runtime_error("avcodec_open2 failed");
        }

        std::cout << "Decoder opened: " << codec->name << '\n';

        std::cout << "Configured size: "
                << codec_context->width << 'x'
                << codec_context->height << '\n';

        std::cout << std::fixed << std::setprecision(6);


        edge_video::Packet packet;
        edge_video::DecodedFrame decoded_frame;
        cv::Mat first_bgr;

        std::uint64_t video_packets = 0;
        std::uint64_t decoded_frames = 0;
        int read_status = 0;

        while ((read_status = av_read_frame(context, packet.get())) >= 0) {
            if (packet.get()->stream_index == video_index) {
                ++video_packets;

                const int decoder_status = send_and_receive(
                    codec_context,
                    packet.get(),
                    decoded_frame.get(),
                    stream->time_base,
                    decoded_frames,
                    first_bgr);

                if (decoder_status != AVERROR(EAGAIN)) {
                    throw std::runtime_error(
                        "Decoder reached EOF before input ended");
                }
            }

            packet.unref();
        }

        if (read_status != AVERROR_EOF) {
            throw std::runtime_error(
                "av_read_frame failed: " + std::to_string(read_status));
        }

        if (video_packets == 0) {
            throw std::runtime_error("No video packets read");
        }

        const std::uint64_t frames_before_drain = decoded_frames;

        std::cout << "Frames before drain: "
                << frames_before_drain << '\n';

        const int drain_status = send_and_receive(
            codec_context,
            nullptr,
            decoded_frame.get(),
            stream->time_base,
            decoded_frames,
            first_bgr);

        if (drain_status != AVERROR_EOF) {
            throw std::runtime_error(
                "Decoder did not reach EOF after drain");
        }

        if (decoded_frames == 0) {
            throw std::runtime_error("No decoded video frames");
        }

        std::cout << "Video packets total: " << video_packets << '\n';
        std::cout << "Frames during drain: "
                << decoded_frames - frames_before_drain << '\n';
        std::cout << "Decoded frames total: " << decoded_frames << '\n';
        std::cout << "Read stopped: demux EOF\n";
        std::cout << "Decoder stopped: EOF\n";

        if (first_bgr.empty()) {
            throw std::runtime_error("First BGR frame is empty");
        }

        if (!cv::imwrite(argv[2], first_bgr)) {
            throw std::runtime_error("Failed to save BGR image");
        }

        std::cout << "Saved BGR: " << argv[2] << '\n';

        std::cout << "BGR image: "
                  << first_bgr.cols << 'x' << first_bgr.rows
                  << ", channels=" << first_bgr.channels()
                  << ", step=" << first_bgr.step[0] << '\n';

        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
