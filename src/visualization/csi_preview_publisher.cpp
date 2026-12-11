/*
 * 模块实现：visualization/csi_preview_publisher
 * 与 CSI 推理主循环共享只读 CPU 像素，在工作线程缩图、编码并原子替换 latest.jpg。
 * 待处理帧以新覆盖旧；同一 JPEG 在锁外交给 HTTP 预览文件和录像缓冲。
 * 停止时释放待处理帧、等当前写入结束，再回收线程。发布失败记录到统计中。
 */
#include "edge_video/visualization/csi_preview_publisher.hpp"
#include "edge_video/recording/event_clip_recorder.hpp"

#include <chrono>
#include <fstream>
#include <stdexcept>
#include <system_error>
#include <utility>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

namespace edge_video {

CsiPreviewPublisher::CsiPreviewPublisher(
    const std::filesystem::path& directory, EventClipRecorder* clip_recorder)
    : temporary_path_(directory.empty() ? std::filesystem::path{} : directory / "next.jpg"),
      latest_path_(directory / "latest.jpg"),
      clip_recorder_(clip_recorder),
      worker_(&CsiPreviewPublisher::run, this)
{}

CsiPreviewPublisher::~CsiPreviewPublisher()
{
    stop();
}

void CsiPreviewPublisher::submit(
    const Frame& frame, std::optional<double> sample_age_at_pull_ms)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) {
            return;
        }
        if (pending_) {
            ++stats_.overwritten;
        }
        pending_ = PendingFrame{
            frame.image, frame.received_at, frame.sequence, sample_age_at_pull_ms,
            frame.media_timestamp};
    }
    ready_.notify_one();
}

CsiPreviewPublisher::Stats CsiPreviewPublisher::stats() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return stats_;
}

void CsiPreviewPublisher::stop()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        pending_.reset();
    }
    ready_.notify_one();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void CsiPreviewPublisher::run()
{
    try {
        while (true) {
            PendingFrame frame;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                ready_.wait(lock, [this] { return stopping_ || pending_.has_value(); });
                if (stopping_) {
                    return;
                }
                frame = std::move(*pending_);
                pending_.reset();
            }

            cv::Mat jpeg_image;
            cv::resize(frame.image, jpeg_image, cv::Size(), 0.5, 0.5, cv::INTER_AREA);
            std::vector<std::uint8_t> jpeg;
            if (!cv::imencode(".jpg", jpeg_image, jpeg)) {
                throw std::runtime_error("Failed to encode preview JPEG");
            }
            if (!temporary_path_.empty()) {
                std::ofstream output(temporary_path_, std::ios::binary);
                output.exceptions(std::ios::badbit | std::ios::failbit);
                output.write(reinterpret_cast<const char*>(jpeg.data()),
                             static_cast<std::streamsize>(jpeg.size()));
                output.close();
                std::filesystem::rename(temporary_path_, latest_path_);
            }
            if (clip_recorder_ && frame.media_timestamp) {
                clip_recorder_->add_jpeg(*frame.media_timestamp, std::move(jpeg));
            }
            const auto elapsed = std::chrono::steady_clock::now() - frame.received_at;

            std::lock_guard<std::mutex> lock(mutex_);
            ++stats_.published;
            stats_.sequence = frame.sequence;
            stats_.sample_age_at_pull_ms = frame.sample_age_at_pull_ms;
            stats_.pull_to_publish_ms = std::chrono::duration<double, std::milli>(elapsed).count();
        }
    } catch (const std::exception& error) {
        std::error_code cleanup_error;
        std::filesystem::remove(temporary_path_, cleanup_error);
        std::lock_guard<std::mutex> lock(mutex_);
        stats_.error = error.what();
        stopping_ = true;
        pending_.reset();
    }
}

} // namespace edge_video
