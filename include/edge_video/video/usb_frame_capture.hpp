/*
 * USB 采集线程接口：独占非阻塞 FFmpeg 读取器的调用，从摄像头读包并解码。
 * 读取器仍由应用拥有，读包回调在本线程发布原始 MJPEG 和填充录像缓存。
 * 已解码 CPU 帧经单帧缓冲移交检测主循环，原始媒体时间随帧保留。
 */
#pragma once

#include "edge_video/video/ffmpeg_reader.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <mutex>
#include <optional>
#include <thread>

namespace edge_video {

class UsbFrameCapture {
public:
    struct Stats {
        std::uint64_t captured = 0;
        std::uint64_t overwritten = 0;
    };

    explicit UsbFrameCapture(FfmpegVideoReader& reader);
    ~UsbFrameCapture();

    UsbFrameCapture(const UsbFrameCapture&) = delete;
    UsbFrameCapture& operator=(const UsbFrameCapture&) = delete;

    ReadStatus read(Frame& frame);
    Stats stats() const;
    void stop();

private:
    void run();

    FfmpegVideoReader& reader_;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::optional<Frame> pending_;
    Stats stats_;
    std::exception_ptr failure_;
    bool finished_ = false;
    std::atomic<bool> stopping_{false};
    std::thread worker_;
};

} // namespace edge_video
