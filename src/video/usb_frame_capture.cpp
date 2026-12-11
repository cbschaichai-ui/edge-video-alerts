/*
 * USB 采集线程：持续驱动 FFmpeg 读包回调和 CPU 解码，独立于检测与证据写入。
 * 主线程拥有读取器和回调资源，采集线程在这些资源释放前退出。
 * 只覆盖等待检测的帧，检测主循环取走帧后拥有其 CPU BGR 图像。
 */
#include "edge_video/video/usb_frame_capture.hpp"

#include <chrono>
#include <utility>

namespace edge_video {
namespace {

constexpr auto packet_retry_interval = std::chrono::milliseconds(4);
constexpr auto frame_wait_interval = std::chrono::milliseconds(50);

} // namespace

UsbFrameCapture::UsbFrameCapture(FfmpegVideoReader& reader)
    : reader_(reader), worker_(&UsbFrameCapture::run, this)
{}

UsbFrameCapture::~UsbFrameCapture()
{
    stop();
}

ReadStatus UsbFrameCapture::read(Frame& frame)
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (!changed_.wait_for(lock, frame_wait_interval, [this] {
            return pending_.has_value() || finished_;
        })) {
        return ReadStatus::NoFrame;
    }
    if (failure_) {
        std::rethrow_exception(failure_);
    }
    if (!pending_) {
        return ReadStatus::EndOfStream;
    }

    frame = std::move(*pending_);
    pending_.reset();
    return ReadStatus::FrameReady;
}

UsbFrameCapture::Stats UsbFrameCapture::stats() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return stats_;
}

void UsbFrameCapture::stop()
{
    stopping_.store(true, std::memory_order_relaxed);
    if (worker_.joinable()) {
        worker_.join();
    }
}

void UsbFrameCapture::run()
{
    std::exception_ptr failure;
    try {
        while (!stopping_.load(std::memory_order_relaxed)) {
            Frame next;
            const auto status = reader_.read(next);
            if (status == ReadStatus::NoFrame) {
                std::this_thread::sleep_for(packet_retry_interval);
                continue;
            }
            if (status == ReadStatus::EndOfStream) {
                break;
            }
            {
                std::lock_guard<std::mutex> lock(mutex_);
                ++stats_.captured;
                if (pending_) {
                    ++stats_.overwritten;
                }
                pending_ = std::move(next);
            }
            changed_.notify_one();
        }
    } catch (...) {
        failure = std::current_exception();
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        failure_ = failure;
        finished_ = true;
    }
    changed_.notify_one();
}

} // namespace edge_video
