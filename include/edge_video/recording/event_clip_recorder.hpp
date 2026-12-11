/*
 * 模块接口：recording/event_clip_recorder
 * 从 CSI 的 JPEG 发布线程或 USB 的读包回调接收带时间戳的 CPU JPEG。
 * 按区域事件选择预录/后录窗口，由一个后台线程生成浏览器回放文件。
 * 录像器拥有压缩帧和导出任务，调用方须在其析构前停止输入线程。
 */
#pragma once

#include "edge_video/core/frame.hpp"
#include "edge_video/events/zone_event_record.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace edge_video {

class EventClipRecorder {
public:
    EventClipRecorder(const std::filesystem::path& directory, double dwell_seconds);
    ~EventClipRecorder();

    void add_jpeg(const MediaTimestamp& timestamp, std::vector<std::uint8_t> jpeg);
    void advance(const MediaTimestamp& timestamp);
    void on_event(const ZoneEventRecord& event);
    void finish();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace edge_video
