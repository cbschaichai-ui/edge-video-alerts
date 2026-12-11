/*
 * 模块实现：video/gstreamer_csi_reader
 * 将 Argus 的 NVMM NV12 转为系统内存 BGR，通过 appsink 交给读取器。
 * 管道和应用端入口由读取器管理。read 映射单个样本，并复制像素给下游 Frame。
 * 可在复制前按管道运行时间计算样本 PTS 的年龄，用于预览延迟排查。
 */
#include "edge_video/video/gstreamer_csi_reader.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>

#include <gst/app/gstappsink.h>
#include <gst/video/video.h>

namespace edge_video {
namespace {

void stop_pipeline(GstElement* pipeline) noexcept
{
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(pipeline);
}

} // namespace

struct GstreamerCsiReader::Impl {
    std::unique_ptr<GstElement, decltype(&stop_pipeline)> pipeline{
        nullptr, stop_pipeline};
    std::unique_ptr<GstElement, decltype(&gst_object_unref)> sink{
        nullptr, gst_object_unref};

    std::string source_id;
    std::string run_id;
    std::uint64_t sequence = 0;
    GstClockTime last_pts = GST_CLOCK_TIME_NONE;

    void check_error()
    {
        std::unique_ptr<GstBus, decltype(&gst_object_unref)> bus(
            gst_element_get_bus(pipeline.get()), gst_object_unref);
        if (!bus) {
            return;
        }

        std::unique_ptr<GstMessage, decltype(&gst_message_unref)> message(
            gst_bus_pop_filtered(bus.get(), GST_MESSAGE_ERROR),
            gst_message_unref);
        if (message) {
            GError* error = nullptr;
            gst_message_parse_error(message.get(), &error, nullptr);
            std::unique_ptr<GError, decltype(&g_error_free)> detail(error, g_error_free);
            throw std::runtime_error(
                detail ? detail->message : "GStreamer CSI capture failed");
        }
    }
};

GstreamerCsiReader::GstreamerCsiReader(
    unsigned int sensor_id,
    const std::string& source_id,
    const std::string& run_id)
    : impl_(std::make_unique<Impl>())
{
    impl_->source_id = source_id;
    impl_->run_id = run_id;

    GError* error = nullptr;
    if (!gst_init_check(nullptr, nullptr, &error)) {
        std::unique_ptr<GError, decltype(&g_error_free)> detail(error, g_error_free);
        throw std::runtime_error(
            detail ? detail->message : "Failed to initialize GStreamer");
    }

    const auto pipeline =
        "nvarguscamerasrc sensor-id=" + std::to_string(sensor_id) +
        " ! video/x-raw(memory:NVMM),width=1920,height=1080,format=NV12,framerate=30/1"
        " ! nvvidconv ! video/x-raw,format=BGRx"
        " ! videoconvert ! video/x-raw,format=BGR"
       // " ! appsink name=csi_sink max-buffers=2 sync=false";
        " ! appsink name=csi_sink max-buffers=1 drop=true sync=false";

    impl_->pipeline.reset(gst_parse_launch(pipeline.c_str(), &error));
    std::unique_ptr<GError, decltype(&g_error_free)> detail(error, g_error_free);
    if (detail || !impl_->pipeline || !GST_IS_BIN(impl_->pipeline.get())) {
        throw std::runtime_error(
            detail ? detail->message : "Failed to create GStreamer CSI pipeline");
    }

    impl_->sink.reset(gst_bin_get_by_name(GST_BIN(impl_->pipeline.get()), "csi_sink"));
    if (!impl_->sink || !GST_IS_APP_SINK(impl_->sink.get())) {
        throw std::runtime_error("CSI appsink is missing");
    }
    if (gst_element_set_state(impl_->pipeline.get(), GST_STATE_PLAYING) ==
        GST_STATE_CHANGE_FAILURE) {
        impl_->check_error();
        throw std::runtime_error("Failed to start CSI pipeline");
    }
}

GstreamerCsiReader::~GstreamerCsiReader() = default;

ReadStatus GstreamerCsiReader::read(
    Frame& frame, std::optional<double>* sample_age_at_pull_ms)
{
    if (sample_age_at_pull_ms) {
        sample_age_at_pull_ms->reset();
    }

    auto* sink = GST_APP_SINK(impl_->sink.get());
    std::unique_ptr<GstSample, decltype(&gst_sample_unref)> sample(
        gst_app_sink_try_pull_sample(sink, 500 * GST_MSECOND),
        gst_sample_unref);
    if (!sample) {
        impl_->check_error();
        return gst_app_sink_is_eos(sink)
            ? ReadStatus::EndOfStream
            : ReadStatus::NoFrame;
    }

    const auto received_at = std::chrono::steady_clock::now();
    const auto pull_running_time = sample_age_at_pull_ms
        ? gst_element_get_current_running_time(impl_->pipeline.get())
        : GST_CLOCK_TIME_NONE;
    auto* caps = gst_sample_get_caps(sample.get());
    auto* buffer = gst_sample_get_buffer(sample.get());
    GstVideoInfo info{};
    if (!caps || !buffer || !gst_video_info_from_caps(&info, caps) ||
        GST_VIDEO_INFO_FORMAT(&info) != GST_VIDEO_FORMAT_BGR) {
        throw std::runtime_error("Expected a BGR frame from CSI appsink");
    }

    const auto pts = GST_BUFFER_PTS(buffer);
    if (pts > static_cast<GstClockTime>(std::numeric_limits<std::int64_t>::max()) ||
        (GST_CLOCK_TIME_IS_VALID(impl_->last_pts) && pts <= impl_->last_pts)) {
        throw std::runtime_error("CSI frame PTS is missing or not increasing");
    }

    if (sample_age_at_pull_ms && GST_CLOCK_TIME_IS_VALID(pull_running_time)) {
        const auto* segment = gst_sample_get_segment(sample.get());
        const auto sample_running_time = segment && segment->format == GST_FORMAT_TIME
            ? gst_segment_to_running_time(segment, GST_FORMAT_TIME, pts)
            : GST_CLOCK_TIME_NONE;
        if (GST_CLOCK_TIME_IS_VALID(sample_running_time) &&
            pull_running_time >= sample_running_time) {
            *sample_age_at_pull_ms =
                static_cast<double>(pull_running_time - sample_running_time) /
                GST_MSECOND;
        }
    }

    GstVideoFrame mapped{};
    if (!gst_video_frame_map(&mapped, &info, buffer, GST_MAP_READ)) {
        throw std::runtime_error("Failed to map CSI frame pixels");
    }
    const std::unique_ptr<GstVideoFrame, decltype(&gst_video_frame_unmap)> mapping(
        &mapped, gst_video_frame_unmap);

    const auto width = GST_VIDEO_FRAME_WIDTH(&mapped);
    const auto height = GST_VIDEO_FRAME_HEIGHT(&mapped);
    const auto stride = GST_VIDEO_FRAME_PLANE_STRIDE(&mapped, 0);
    if (width <= 0 || height <= 0 || stride <= 0 ||
        static_cast<std::size_t>(stride) < 3 * static_cast<std::size_t>(width)) {
        throw std::runtime_error("Invalid CSI BGR frame layout");
    }

    const cv::Mat view(height, width, CV_8UC3,
                       GST_VIDEO_FRAME_PLANE_DATA(&mapped, 0),
                       static_cast<std::size_t>(stride));
    Frame next;
    next.source_id = impl_->source_id;
    next.run_id = impl_->run_id;
    next.sequence = impl_->sequence + 1;
    next.image = view.clone();
    next.received_at = received_at;
    next.media_timestamp = MediaTimestamp{
        static_cast<std::int64_t>(pts), 1, 1000000000};

    frame = std::move(next);
    ++impl_->sequence;
    impl_->last_pts = pts;
    return ReadStatus::FrameReady;
}

} // namespace edge_video
