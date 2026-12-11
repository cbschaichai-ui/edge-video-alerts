/*
 * 模块接口：visualization/csi_preview_publisher
 * 接收采集主循环的 CPU BGR 帧，在后台发布供网页读取的最新 JPEG。
 * 生产者提交只读的 cv::Mat 引用计数副本，发布器持有正在编码的帧及至多一张待处理帧。
 * 主循环读取统计并写运行日志；发布器负责停止并回收工作线程。
 * 同一 JPEG 可交给录像器，录像器由调用方持有且存活到发布线程退出。
 */
#pragma once

#include "edge_video/core/frame.hpp"

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace edge_video {

class EventClipRecorder;

class CsiPreviewPublisher {
public:
    struct Stats {
        std::uint64_t published = 0;
        std::uint64_t overwritten = 0;
        std::uint64_t sequence = 0;
        std::optional<double> sample_age_at_pull_ms;
        double pull_to_publish_ms = 0.0;
        std::string error;
    };

    explicit CsiPreviewPublisher(
        const std::filesystem::path& directory, EventClipRecorder* clip_recorder = nullptr);
    ~CsiPreviewPublisher();

    // 像素由交来的 cv::Mat 共享持有，提交后各线程只读访问。
    void submit(const Frame& frame, std::optional<double> sample_age_at_pull_ms);
    Stats stats() const;
    void stop();

private:
    struct PendingFrame {
        cv::Mat image;
        std::chrono::steady_clock::time_point received_at;
        std::uint64_t sequence;
        std::optional<double> sample_age_at_pull_ms;
        std::optional<MediaTimestamp> media_timestamp;
    };

    void run();

    const std::filesystem::path temporary_path_;
    const std::filesystem::path latest_path_;
    EventClipRecorder* const clip_recorder_;
    mutable std::mutex mutex_;
    std::condition_variable ready_;
    std::optional<PendingFrame> pending_;
    Stats stats_;
    bool stopping_ = false;
    std::thread worker_;
};

} // namespace edge_video
