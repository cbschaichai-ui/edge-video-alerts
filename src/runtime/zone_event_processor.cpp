/*
 * 模块实现：runtime/zone_event_processor
 * 逐帧处理区域转换，为进入事件保存图片，并将转换及图片路径写入SQLite。
 * 可选的工作线程按 FIFO 顺序保存 PNG 并写 SQLite；主线程记录结果与耗时。
 * 任务仅为进入转换保留只读 CPU 帧，队列满时等待，停止时写完已提交任务。
 * 文件和数据库分别提交；写入失败将唤醒等待方并结束本次运行。
 * update 返回原始事件时间，供录像分支关联同一帧。
 */

#include "edge_video/runtime/zone_event_processor.hpp"
#include "edge_video/recording/event_snapshot.hpp"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <exception>
#include <iomanip>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace edge_video {
namespace {

using Clock = std::chrono::steady_clock;
using Milliseconds = std::chrono::duration<double, std::milli>;

const char* transition_name(ZoneTransition transition)
{
    switch (transition) {
    case ZoneTransition::Entered:
        return "entered";
    case ZoneTransition::DwellReached:
        return "dwell_reached";
    case ZoneTransition::Left:
        return "left";
    case ZoneTransition::Lost:
        return "lost";
    case ZoneTransition::StreamEnded:
        return "stream_ended";
    }
    throw std::logic_error("Unknown zone transition");
}

} // namespace

class ZoneEventProcessor::EvidenceWorker {
public:
    explicit EvidenceWorker(ZoneEventProcessor& processor)
        : processor_(processor), thread_(&EvidenceWorker::run, this)
    {}

    ~EvidenceWorker()
    {
        close_and_join();
    }

    std::optional<double> submit(const ZoneEventRecord& event, const Frame* frame)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        std::optional<double> waited_ms;
        if (pending_.size() == capacity_) {
            const auto start = Clock::now();
            changed_.wait(lock, [this] {
                return closed_ || pending_.size() < capacity_;
            });
            waited_ms = Milliseconds(Clock::now() - start).count();
        }
        if (failure_) {
            std::rethrow_exception(failure_);
        }
        if (closed_) {
            throw std::logic_error("Event evidence queue is closed");
        }

        std::optional<Frame> entered_frame;
        if (event.transition == ZoneTransition::Entered && frame) {
            entered_frame = *frame;
        }
        pending_.push_back({event, std::move(entered_frame), Clock::now()});
        lock.unlock();
        changed_.notify_all();
        return waited_ms;
    }

    void write_completed(std::ostream& output)
    {
        std::vector<std::string> lines;
        std::exception_ptr failure;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (completed_.empty() && !failure_) {
                return;
            }
            lines.swap(completed_);
            failure = failure_;
        }
        for (const auto& line : lines) {
            output << line << '\n';
        }
        if (failure) {
            std::rethrow_exception(failure);
        }
    }

    void close_and_join()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
        }
        changed_.notify_all();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

private:
    struct Task {
        ZoneEventRecord event;
        std::optional<Frame> entered_frame;
        Clock::time_point enqueued_at;
    };

    void run()
    {
        try {
            while (true) {
                std::unique_lock<std::mutex> lock(mutex_);
                changed_.wait(lock, [this] { return closed_ || !pending_.empty(); });
                if (pending_.empty()) {
                    return;
                }

                auto task = std::move(pending_.front());
                pending_.pop_front();
                lock.unlock();
                changed_.notify_all();

                const auto waited_ms = Milliseconds(Clock::now() - task.enqueued_at).count();
                auto line = processor_.persist_event(
                    task.event, task.entered_frame ? &*task.entered_frame : nullptr, waited_ms);

                {
                    std::lock_guard<std::mutex> completed_lock(mutex_);
                    completed_.push_back(std::move(line));
                }
            }
        } catch (...) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                failure_ = std::current_exception();
                closed_ = true;
                pending_.clear();
            }
            changed_.notify_all();
        }
    }

    static constexpr std::size_t capacity_ = 8;
    ZoneEventProcessor& processor_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Task> pending_;
    std::vector<std::string> completed_;
    std::exception_ptr failure_;
    bool closed_ = false;
    std::thread thread_;
};

ZoneEventProcessor::ZoneEventProcessor(
    const std::string& source_id,
    const std::string& run_id,
    const ConvexZone& zone,
    const ZoneRuleConfig& rules,
    const std::filesystem::path& snapshot_directory,
    const std::filesystem::path& database_path,
    bool background_persistence)
    : zone_(zone),
      manager_(source_id, run_id, zone, rules),
      snapshot_directory_(snapshot_directory),
      store_(database_path)
{
    if (snapshot_directory_.empty()) {
        throw std::invalid_argument("Empty event snapshot directory");
    }
    if (background_persistence) {
        evidence_worker_ = std::make_unique<EvidenceWorker>(*this);
    }
}

ZoneEventProcessor::~ZoneEventProcessor() = default;

std::vector<ZoneEventRecord> ZoneEventProcessor::update(
    const Frame& frame,
    const DetectionResult& result,
    const std::vector<Track>& visible_tracks,
    bool log_observations,
    std::ostream& output)
{
    poll_persistence(output);
    if (frame.source_id != result.source_id ||
        frame.run_id != result.run_id ||
        frame.sequence != result.sequence ||
        frame.image.cols != result.image_width ||
        frame.image.rows != result.image_height) {
        throw std::invalid_argument("Event frame and result do not match");
    }

    auto updated = manager_.update(result, visible_tracks);

    if (log_observations) {
        for (const auto& observation : updated.observations) {
            output << "Zone observation: source=" << result.source_id
                   << ", run=" << result.run_id
                   << ", sequence=" << result.sequence
                   << ", track_id=" << observation.track_id
                   << ", zone=" << zone_.id()
                   << ", position="
                   << (observation.observation == ZoneObservation::Inside
                           ? "inside" : "outside")
                   << '\n';
        }
    }

    for (const auto& event : updated.events) {
        submit_event(event, &frame, output);
    }
    return std::move(updated.events);
}

void ZoneEventProcessor::submit_event(
    const ZoneEventRecord& event,
    const Frame* frame,
    std::ostream& output)
{
    if (!evidence_worker_) {
        output << persist_event(event, frame, 0.0) << '\n';
        return;
    }

    const auto waited_ms = evidence_worker_->submit(event, frame);
    if (waited_ms) {
        output << "Evidence queue full: sequence=" << event.sequence
               << ", event_id=" << event.event_id << ", wait_ms=" << *waited_ms << '\n';
    }
    poll_persistence(output);
}

void ZoneEventProcessor::poll_persistence(std::ostream& output)
{
    if (evidence_worker_) {
        evidence_worker_->write_completed(output);
    }
}

std::string ZoneEventProcessor::persist_event(
    const ZoneEventRecord& event,
    const Frame* frame,
    double queue_wait_ms)
{
    std::lock_guard<std::mutex> lock(storage_mutex_);
    double snapshot_ms = 0.0;
    if (event.transition == ZoneTransition::Entered) {
        if (!frame || !event.entered_box.has_value() ||
            snapshot_paths_.count(event.event_id) != 0) {
            throw std::logic_error("Invalid entered event evidence");
        }

        const auto snapshot_start = Clock::now();
        const auto path = save_event_snapshot(
            snapshot_directory_, event.event_id, event.track_id,
            *frame, event.entered_box.value(), zone_);
        snapshot_ms = Milliseconds(Clock::now() - snapshot_start).count();
        snapshot_paths_.emplace(event.event_id, path.string());
        ++snapshots_saved_;
    }

    const auto snapshot = snapshot_paths_.find(event.event_id);
    if (snapshot == snapshot_paths_.end()) {
        throw std::logic_error("Zone event has no snapshot association");
    }

    const auto sqlite_start = Clock::now();
    store_.append(event, snapshot->second);
    const auto sqlite_ms = Milliseconds(Clock::now() - sqlite_start).count();

    std::ostringstream line;
    line << "Zone event: source=" << event.source_id
         << ", run=" << event.run_id
         << ", zone=" << event.zone_id
         << ", event_id=" << event.event_id
         << ", track_id=" << event.track_id
         << ", sequence=" << event.sequence
         << ", type=" << transition_name(event.transition)
         << ", media_seconds=" << std::fixed
         << std::setprecision(3) << event.media_seconds
         << ", queue_wait_ms=" << queue_wait_ms
         << ", snapshot_ms=" << snapshot_ms
         << ", sqlite_ms=" << sqlite_ms
         << ", snapshot=" << snapshot->second;
    if (event.transition == ZoneTransition::Left ||
        event.transition == ZoneTransition::Lost ||
        event.transition == ZoneTransition::StreamEnded) {
        snapshot_paths_.erase(snapshot);
    }
    return line.str();
}

void ZoneEventProcessor::finish(std::ostream& output)
{
    poll_persistence(output);
    for (const auto& event : manager_.finish()) {
        submit_event(event, nullptr, output);
    }
    if (evidence_worker_) {
        evidence_worker_->close_and_join();
        poll_persistence(output);
        output << "Evidence queue drained\n";
    }

    if (!snapshot_paths_.empty()) {
        throw std::logic_error("Event evidence associations remain after finish");
    }
}

void ZoneEventProcessor::print_summary(std::ostream& output) const
{
    std::lock_guard<std::mutex> lock(storage_mutex_);
    output << "Zone events started: "
           << manager_.events_started() << '\n';

    output << "Zone transitions total: "
           << manager_.transitions_total() << '\n';

    output << "Database transitions total: "
           << store_.transition_count() << '\n';

    output << "Active zone events after finish: "
           << manager_.active_count() << '\n';
}

std::uint64_t ZoneEventProcessor::snapshots_saved() const
{
    std::lock_guard<std::mutex> lock(storage_mutex_);
    return snapshots_saved_;
}

} // namespace edge_video
