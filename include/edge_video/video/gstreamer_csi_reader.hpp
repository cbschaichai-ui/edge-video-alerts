/*
 * 模块接口：video/gstreamer_csi_reader
 * 通过 Argus/GStreamer 读取单路 CSI 摄像头，向下游交付带 PTS 的 CPU BGR Frame。
 * 读取器拥有采集管道；交付的 Frame 独立持有像素，可在 GStreamer 样本释放后使用。
 * 调用方可另行接收按管道时钟计算的取帧时样本年龄，单位为毫秒。
 */
#pragma once

#include <memory>
#include <optional>
#include <string>

#include "edge_video/core/frame.hpp"
#include "edge_video/video/read_status.hpp"

namespace edge_video {

class GstreamerCsiReader {
public:
    GstreamerCsiReader(
        unsigned int sensor_id,
        const std::string& source_id,
        const std::string& run_id);
    ~GstreamerCsiReader();

    ReadStatus read(
        Frame& frame, std::optional<double>* sample_age_at_pull_ms = nullptr);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace edge_video
