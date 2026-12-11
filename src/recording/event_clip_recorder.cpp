/*
 * 模块实现：recording/event_clip_recorder
 * 缓存带 PTS 的 JPEG，用 entered 和 dwell_reached 划定录像窗口。
 * 同一路共享只读压缩帧；导出线程负责重采样、转码与发布文件。
 * 录像以同目录重命名发布，较短片段记录窗口缺口，停机导出已获得的片段。
 */
#include "edge_video/recording/event_clip_recorder.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

#include <spawn.h>
#include <sys/wait.h>

extern char** environ;

namespace edge_video {
namespace {

constexpr double pre_seconds = 2.0;
constexpr double post_seconds = 3.0;
constexpr double max_history_seconds = 30.0;
constexpr unsigned int output_fps = 15;
// 板端双路带告警时，CSI 历史约 6 MiB/s，给约 7 秒的时间窗口留出余量。
constexpr std::size_t history_bytes = 48 * 1024 * 1024;
constexpr std::size_t max_frames = 1024;
constexpr std::size_t max_windows = 24;
constexpr std::size_t max_exports = 2;

struct JpegFrame {
    double seconds;
    std::vector<std::uint8_t> bytes;
};

using Jpeg = std::shared_ptr<const JpegFrame>;

struct Window {
    std::uint64_t event_id;
    double from;
    double until;
};

struct Export {
    Window window;
    std::vector<Jpeg> frames;
    const char* selection_reason;
    std::size_t history_bytes_at_selection;
    std::optional<double> last_byte_evicted_seconds;
};

double media_seconds(const MediaTimestamp& timestamp)
{
    return static_cast<double>(timestamp.pts) *
        timestamp.time_base_num / timestamp.time_base_den;
}

bool transcode(const std::filesystem::path& source,
               const std::filesystem::path& target,
               bool mp4)
{
    std::vector<std::string> arguments{
        "ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error", "-y",
        "-f", "image2pipe", "-framerate", std::to_string(output_fps), "-c:v", "mjpeg", "-threads", "1",
        "-i", source.string(), "-an", "-pix_fmt", "yuv420p", "-threads", "1"};
    if (mp4) {
        arguments.insert(arguments.end(), {
            "-c:v", "libx264", "-preset", "ultrafast", "-movflags", "+faststart"});
    } else {
        arguments.insert(arguments.end(), {
            "-c:v", "libvpx", "-deadline", "realtime", "-cpu-used", "5", "-b:v", "1M"});
    }
    arguments.push_back(target.string());

    std::vector<char*> argv;
    for (auto& argument : arguments) {
        argv.push_back(argument.data());
    }
    argv.push_back(nullptr);

    posix_spawnattr_t attributes;
    int spawn_error = posix_spawnattr_init(&attributes);
    if (spawn_error != 0) {
        throw std::system_error(spawn_error, std::generic_category(), "Cannot initialize ffmpeg child");
    }
    pid_t child = 0;
    // Ctrl+C 由采集进程协调收尾，已启动的片段导出留在独立进程组。
    spawn_error = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    if (spawn_error == 0) {
        spawn_error = posix_spawnattr_setpgroup(&attributes, 0);
    }
    if (spawn_error == 0) {
        spawn_error = posix_spawnp(&child, argv.front(), nullptr, &attributes, argv.data(), environ);
    }
    posix_spawnattr_destroy(&attributes);
    if (spawn_error != 0) {
        throw std::system_error(spawn_error, std::generic_category(), "Cannot start ffmpeg");
    }

    int status = 0;
    pid_t result;
    do {
        result = waitpid(child, &status, 0);
    } while (result < 0 && errno == EINTR);
    return result == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

void remove_file(const std::filesystem::path& path)
{
    std::error_code error;
    std::filesystem::remove(path, error);
}

void export_clip(const std::filesystem::path& directory, const Export& job)
{
    if (job.frames.size() < 2) {
        throw std::runtime_error("Insufficient timestamped frames for event clip");
    }

    const auto stem = "event_" + std::to_string(job.window.event_id);
    const auto source = directory / (stem + ".tmp.mjpg");
    const auto mp4 = directory / (stem + ".tmp.mp4");
    const auto webm = directory / (stem + ".tmp.webm");
    try {
        std::ofstream stream(source, std::ios::binary);
        stream.exceptions(std::ios::badbit | std::ios::failbit);
        // 用包时间选择每个输出采样点，低光掉帧时保留原来的播放时长。
        const double first = job.frames.front()->seconds;
        const double last = job.frames.back()->seconds;
        std::size_t cursor = 0;
        for (unsigned int index = 0; ; ++index) {
            const double time = first + static_cast<double>(index) / output_fps;
            if (time > last && index >= 2) {
                break;
            }
            while (cursor + 1 < job.frames.size() && job.frames[cursor + 1]->seconds <= time) {
                ++cursor;
            }
            const auto& bytes = job.frames[cursor]->bytes;
            stream.write(reinterpret_cast<const char*>(bytes.data()),
                         static_cast<std::streamsize>(bytes.size()));
        }
        stream.close();

        const double missing_start = first - job.window.from;
        const double missing_end = job.window.until - last;
        if (missing_start > 0.25 || missing_end > 0.25) {
            std::ofstream marker(directory / (stem + ".partial"));
            marker.exceptions(std::ios::badbit | std::ios::failbit);
            marker << std::fixed << std::setprecision(6)
                   << "planned_start_s=" << job.window.from << '\n'
                   << "planned_end_s=" << job.window.until << '\n'
                   << "first_frame_s=" << first << '\n'
                   << "last_frame_s=" << last << '\n'
                   << "missing_start_s=" << missing_start << '\n'
                   << "missing_end_s=" << missing_end << '\n'
                   << "selection_reason=" << job.selection_reason << '\n'
                   << "history_bytes_at_selection=" << job.history_bytes_at_selection << '\n';
            if (job.last_byte_evicted_seconds) {
                marker << "last_byte_evicted_s=" << *job.last_byte_evicted_seconds << '\n';
            }
            marker.close();
        }
        if (transcode(source, mp4, true)) {
            std::filesystem::rename(mp4, directory / (stem + ".mp4"));
        } else if (transcode(source, webm, false)) {
            std::filesystem::rename(webm, directory / (stem + ".webm"));
        } else {
            throw std::runtime_error("ffmpeg did not produce a browser video");
        }
    } catch (...) {
        remove_file(source);
        remove_file(mp4);
        remove_file(webm);
        throw;
    }
    remove_file(source);
    remove_file(mp4);
}

} // namespace

struct EventClipRecorder::Impl {
    const std::filesystem::path directory;
    const double keep_seconds;
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<Jpeg> frames;
    std::size_t bytes = 0;
    std::optional<double> last_byte_evicted_seconds;
    std::map<std::uint64_t, double> entries;
    std::deque<Window> windows;
    std::deque<Export> ready;
    bool closed = false;
    std::thread worker;

    Impl(const std::filesystem::path& path, double dwell_seconds)
        : directory(path), keep_seconds(std::min(dwell_seconds + 6.0, max_history_seconds))
    {
        std::filesystem::create_directories(directory);
        worker = std::thread(&Impl::run, this);
    }

    void fail(std::uint64_t event_id, const char* reason)
    {
        std::cerr << "Event clip failed: event_id=" << event_id << ", " << reason << '\n';
        std::ofstream marker(directory / ("event_" + std::to_string(event_id) + ".failed"));
        if (!marker) {
            std::cerr << "Cannot write event clip failure marker\n";
        }
    }

    void collect_ready(double observed_seconds, bool finishing)
    {
        while (!windows.empty()) {
            const auto& window = windows.front();
            const bool captured_until_end = !frames.empty() && frames.back()->seconds >= window.until;
            if (!finishing && !captured_until_end && observed_seconds < window.until + 0.5) {
                break;
            }
            if (finishing && ready.size() == max_exports) {
                break;
            }

            const char* selection_reason = "capture_grace_elapsed";
            if (finishing) {
                selection_reason = "shutdown";
            } else if (captured_until_end) {
                selection_reason = "jpeg_reached_end";
            }
            Export job{window, {}, selection_reason, bytes, last_byte_evicted_seconds};
            for (const auto& frame : frames) {
                if (frame->seconds >= window.from && frame->seconds <= window.until) {
                    job.frames.push_back(frame);
                }
            }
            if (ready.size() == max_exports) {
                fail(window.event_id, "export queue is full");
            } else {
                ready.push_back(std::move(job));
            }
            windows.pop_front();
        }
    }

    void run()
    {
        while (true) {
            std::unique_lock<std::mutex> lock(mutex);
            changed.wait(lock, [this] { return closed || !ready.empty(); });
            if (ready.empty()) {
                return;
            }
            auto job = std::move(ready.front());
            ready.pop_front();
            lock.unlock();
            changed.notify_all();
            try {
                export_clip(directory, job);
            } catch (const std::exception& error) {
                fail(job.window.event_id, error.what());
            }
        }
    }

    void close_worker()
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            closed = true;
        }
        changed.notify_one();
        if (worker.joinable()) {
            worker.join();
        }
    }
};

EventClipRecorder::EventClipRecorder(const std::filesystem::path& directory, double dwell_seconds)
    : impl_(std::make_unique<Impl>(directory, dwell_seconds))
{}

EventClipRecorder::~EventClipRecorder()
{
    impl_->close_worker();
}

void EventClipRecorder::add_jpeg(const MediaTimestamp& timestamp, std::vector<std::uint8_t> jpeg)
{
    if (timestamp.time_base_num <= 0 || timestamp.time_base_den <= 0 ||
        jpeg.empty() || jpeg.size() > history_bytes) {
        return;
    }
    const double seconds = media_seconds(timestamp);

    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->closed || (!impl_->frames.empty() && seconds <= impl_->frames.back()->seconds)) {
        return;
    }

    impl_->bytes += jpeg.size();
    impl_->frames.push_back(std::make_shared<JpegFrame>(JpegFrame{seconds, std::move(jpeg)}));
    while (impl_->bytes > history_bytes || impl_->frames.size() > max_frames ||
           seconds - impl_->frames.front()->seconds > impl_->keep_seconds) {
        if (impl_->bytes > history_bytes) {
            impl_->last_byte_evicted_seconds = impl_->frames.front()->seconds;
        }
        impl_->bytes -= impl_->frames.front()->bytes.size();
        impl_->frames.pop_front();
    }
    impl_->collect_ready(seconds, false);
    impl_->changed.notify_one();
}

void EventClipRecorder::advance(const MediaTimestamp& timestamp)
{
    if (timestamp.time_base_num <= 0 || timestamp.time_base_den <= 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->closed && !impl_->windows.empty()) {
        impl_->collect_ready(media_seconds(timestamp), false);
        if (!impl_->ready.empty()) {
            impl_->changed.notify_one();
        }
    }
}

void EventClipRecorder::on_event(const ZoneEventRecord& event)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (event.transition == ZoneTransition::Entered) {
        impl_->entries.emplace(event.event_id, event.media_seconds);
    } else if (event.transition == ZoneTransition::DwellReached) {
        const auto entry = impl_->entries.find(event.event_id);
        if (entry == impl_->entries.end() || impl_->windows.size() == max_windows) {
            impl_->fail(event.event_id, "no entry time or too many pending clips");
        } else {
            impl_->windows.push_back({event.event_id, entry->second - pre_seconds,
                                      event.media_seconds + post_seconds});
            impl_->collect_ready(event.media_seconds, false);
            impl_->changed.notify_one();
        }
    } else {
        impl_->entries.erase(event.event_id);
    }
}

void EventClipRecorder::finish()
{
    {
        std::unique_lock<std::mutex> lock(impl_->mutex);
        if (!impl_->closed) {
            while (!impl_->windows.empty()) {
                impl_->collect_ready(0.0, true);
                impl_->changed.notify_all();
                if (!impl_->windows.empty()) {
                    impl_->changed.wait(lock, [this] { return impl_->ready.size() < max_exports; });
                }
            }
            impl_->closed = true;
        }
    }
    impl_->close_worker();
}

} // namespace edge_video
