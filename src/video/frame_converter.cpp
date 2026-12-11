/*
 * 模块实现：video/frame_converter
 * 使用 libswscale 将解码后的 AVFrame 转换为独立 CPU BGR cv::Mat，供预处理、绘图及帧保留使用。
 * 只借用输入帧，局部 RAII 对象管理转换上下文；返回图像不依赖解码器下一次复用输入缓冲。
 * 支持有限范围 SMPTE170M YUV420P，以及全范围 BT470BG 平面 YUV422P（含 YUVJ422P）。
 * 元数据缺失时沿用有限范围、SMPTE170M 和左侧色度位置的默认值。
 */

#include "edge_video/video/frame_converter.hpp"

extern "C" {
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libavutil/version.h>
#include <libswscale/swscale.h>

#if LIBAVUTIL_VERSION_INT < AV_VERSION_INT(57, 37, 100)
#include <libavcodec/avcodec.h>
#endif
}

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>

namespace edge_video {

cv::Mat convert_frame_to_bgr(const AVFrame* frame)
{
    if (frame == nullptr) {
        throw std::runtime_error("Null input frame");
    }

    // MVP defaults for missing metadata; these are assumptions.
    const auto color_range =
        frame->color_range == AVCOL_RANGE_UNSPECIFIED
            ? AVCOL_RANGE_MPEG
            : frame->color_range;

    const auto colorspace =
        frame->colorspace == AVCOL_SPC_UNSPECIFIED
            ? AVCOL_SPC_SMPTE170M
            : frame->colorspace;

    const auto chroma_location =
        frame->chroma_location == AVCHROMA_LOC_UNSPECIFIED
            ? AVCHROMA_LOC_LEFT
            : frame->chroma_location;

    const bool limited_yuv420 =
        frame->format == AV_PIX_FMT_YUV420P &&
        color_range == AVCOL_RANGE_MPEG &&
        colorspace == AVCOL_SPC_SMPTE170M;

    const bool full_yuv422 =
        (frame->format == AV_PIX_FMT_YUVJ422P ||
         frame->format == AV_PIX_FMT_YUV422P) &&
        color_range == AVCOL_RANGE_JPEG &&
        colorspace == AVCOL_SPC_BT470BG;

    if (!limited_yuv420 && !full_yuv422) {
        const char* pixel_format = av_get_pix_fmt_name(
            static_cast<AVPixelFormat>(frame->format));

        throw std::runtime_error(
            std::string("Unsupported decoded frame: pixel_format=") +
            (pixel_format ? pixel_format : "unknown") +
            ", color_range=" + std::to_string(frame->color_range) +
            ", colorspace=" + std::to_string(frame->colorspace));
    }

    if (frame->width <= 0 || frame->height <= 0) {
        throw std::runtime_error("Invalid frame dimensions");
    }

    int chroma_x = 0;
    int chroma_y = 0;

#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 37, 100)
    const int chroma_status = av_chroma_location_enum_to_pos(
        &chroma_x, &chroma_y, chroma_location);
#else
    const int chroma_status = avcodec_enum_to_chroma_pos(
        &chroma_x, &chroma_y, chroma_location);
#endif

    if (chroma_status < 0) {
        throw std::runtime_error("Unknown chroma location");
    }

    std::unique_ptr<SwsContext, void (*)(SwsContext*)> converter(
        sws_alloc_context(), sws_freeContext);

    if (converter.get() == nullptr) {
        throw std::runtime_error("sws_alloc_context failed");
    }

    const int flags =
        SWS_BILINEAR | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT;

    const auto source_format =
        full_yuv422 ? AV_PIX_FMT_YUV422P : AV_PIX_FMT_YUV420P;
    const int source_full_range = full_yuv422 ? 1 : 0;

    if (av_opt_set_int(converter.get(), "srcw", frame->width, 0) < 0 ||
        av_opt_set_int(converter.get(), "srch", frame->height, 0) < 0 ||
        av_opt_set_int(converter.get(), "dstw", frame->width, 0) < 0 ||
        av_opt_set_int(converter.get(), "dsth", frame->height, 0) < 0 ||
        av_opt_set_int(converter.get(), "src_format", source_format, 0) < 0 ||
        av_opt_set_int(converter.get(), "src_range", source_full_range, 0) < 0 ||
        av_opt_set_int(converter.get(), "dst_format", AV_PIX_FMT_BGR24, 0) < 0 ||
        av_opt_set_int(converter.get(), "sws_flags", flags, 0) < 0 ||
        av_opt_set_int(converter.get(), "src_h_chr_pos", chroma_x, 0) < 0 ||
        av_opt_set_int(converter.get(), "src_v_chr_pos", chroma_y, 0) < 0) {
        throw std::runtime_error("Failed to configure swscale");
    }

    if (sws_init_context(converter.get(), nullptr, nullptr) < 0) {
        throw std::runtime_error("sws_init_context failed");
    }

    const int* coefficients = sws_getCoefficients(SWS_CS_ITU601);

    if (sws_setColorspaceDetails(
            converter.get(),
            coefficients, source_full_range,
            coefficients, 1,
            0, 1 << 16, 1 << 16) < 0) {
        throw std::runtime_error("sws_setColorspaceDetails failed");
    }

    cv::Mat bgr(frame->height, frame->width, CV_8UC3);

    if (bgr.step[0] > static_cast<std::size_t>(
            std::numeric_limits<int>::max())) {
        throw std::runtime_error("Output row stride is too large");
    }

    const uint8_t* source_planes[4] = {
        frame->data[0],
        frame->data[1],
        frame->data[2],
        nullptr
    };

    uint8_t* destination_planes[4] = {
        bgr.data, nullptr, nullptr, nullptr
    };

    const int destination_strides[4] = {
        static_cast<int>(bgr.step[0]), 0, 0, 0
    };

    const int converted_rows = sws_scale(
        converter.get(),
        source_planes,
        frame->linesize,
        0,
        frame->height,
        destination_planes,
        destination_strides);

    if (converted_rows != frame->height) {
        throw std::runtime_error("Incomplete BGR conversion");
    }

    return bgr;
}

} // namespace edge_video
