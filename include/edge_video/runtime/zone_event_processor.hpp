/*
 * 公共接口：runtime/zone_event_processor
 * 协调区域事件、进入抓拍、SQLite写入和日志输出。
 * 区域状态由调用线程更新；可选工作线程按序保存证据并独占运行期的数据库写入。
 * 后台任务仅持有入区帧的只读 CPU 像素引用；输出流始终由调用线程写入。
 * finish 提交收尾事件并等队列写完；抓拍成功后写库，持久化失败向调用方报告。
 * update 向调用方交付本帧产生的事件，供录像选择媒体时间窗口。
 */

#pragma once

#include "edge_video/events/zone_event_manager.hpp"
#include "edge_video/storage/event_store.hpp"

#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <ostream>
#include <string>
#include <vector>

namespace edge_video {

class ZoneEventProcessor {
public:
    ZoneEventProcessor(
        const std::string& source_id,
        const std::string& run_id,
        const ConvexZone& zone,
        const ZoneRuleConfig& rules,
        const std::filesystem::path& snapshot_directory,
        const std::filesystem::path& database_path,
        bool background_persistence = false);
    ~ZoneEventProcessor();

    std::vector<ZoneEventRecord> update(
        const Frame& frame,
        const DetectionResult& result,
        const std::vector<Track>& visible_tracks,
        bool log_observations,
        std::ostream& output);

    void finish(std::ostream& output);
    void poll_persistence(std::ostream& output);
    void print_summary(std::ostream& output) const;
    std::uint64_t snapshots_saved() const;

private:
    class EvidenceWorker;

    void submit_event(
        const ZoneEventRecord& event,
        const Frame* frame,
        std::ostream& output);
    std::string persist_event(
        const ZoneEventRecord& event,
        const Frame* frame,
        double queue_wait_ms);

    ConvexZone zone_;
    ZoneEventManager manager_;
    std::filesystem::path snapshot_directory_;
    mutable std::mutex storage_mutex_;
    EventStore store_;
    std::map<std::uint64_t, std::string> snapshot_paths_;
    std::uint64_t snapshots_saved_ = 0;
    std::unique_ptr<EvidenceWorker> evidence_worker_;
};

} // namespace edge_video
