/*
 * 公共接口：storage/event_store
 * 管理SQLite连接，提供事件写入、事件/告警查询及人工状态更新。
 * ReadWrite初始化目录和表；ReadWriteExisting只读写已有库；ReadOnly仅查询。
 * append将停留转换与新告警原子保存，状态更新支持确认、关闭和重复请求。
 * 连接由对象独占，结果拥有CPU数据，不运行视频或GPU推理。
 * 提供已有告警的来源/运行/区域组合，供页面自动选择查询范围。
 */

#pragma once

#include "edge_video/events/zone_event_record.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

struct sqlite3;

namespace edge_video {

enum class EventStoreMode {
    ReadWrite,
    ReadOnly,
    ReadWriteExisting
};

// 查询条件已确定事件身份，这里保存该事件每次转换的具体内容。
struct EventTransitionRow {
    std::uint64_t track_id = 0;
    std::uint64_t sequence = 0;
    std::string transition;
    double media_seconds = 0.0;
    std::string snapshot_path;
};

// 一个事件对应一行摘要；时间表示已保存转换记录的范围。
struct EventSummaryRow {
    std::uint64_t event_id = 0;
    std::uint64_t transition_count = 0;
    double first_record_seconds = 0.0;
    double last_record_seconds = 0.0;
};

// 当前数据库中已有告警的身份组合，供页面选择查询范围。
// 字符串由结果对象独立持有，不引用 SQLite 内部缓冲。
struct AlertScopeRow {
    std::string source_id;
    std::string run_id;
    std::string zone_id;
};

// 查询条件已确定来源、运行和区域，每行表示一条业务告警。
// UTC 毫秒表示程序创建或更新告警的时间，不是视频拍摄时间。
struct AlertRow {
    std::uint64_t event_id = 0;
    std::string status;
    std::int64_t created_utc_ms = 0;
    std::int64_t updated_utc_ms = 0;
};

enum class AlertUpdateResult {
    Updated,
    Unchanged,
    NotFound,
    Conflict
};

class EventStore {
public:
    explicit EventStore(
        const std::filesystem::path& path,
        EventStoreMode mode = EventStoreMode::ReadWrite);

    ~EventStore();

    EventStore(const EventStore&) = delete;
    EventStore& operator=(const EventStore&) = delete;

    // 固定首版规则：DwellReached 同事务创建 new 告警，其他转换只写事件。
    void append(
        const ZoneEventRecord& event,
        const std::string& snapshot_path);

    std::uint64_t transition_count() const;

    std::vector<EventTransitionRow> find_event(
        const std::string& source_id,
        const std::string& run_id,
        const std::string& zone_id,
        std::uint64_t event_id) const;

    std::vector<EventSummaryRow> list_events(
        const std::string& source_id,
        const std::string& run_id,
        const std::string& zone_id,
        std::uint32_t limit = 10) const;

    // 只返回至少存在一条告警的组合；无告警时返回空列表。
    std::vector<AlertScopeRow> list_alert_scopes() const;

    std::vector<AlertRow> list_alerts(
        const std::string& source_id,
        const std::string& run_id,
        const std::string& zone_id,
        std::uint32_t limit = 10) const;

    // 目标仅接受 acknowledged 或 closed；重复目标不修改更新时间。
    AlertUpdateResult update_alert_status(
        const std::string& source_id,
        const std::string& run_id,
        const std::string& zone_id,
        std::uint64_t event_id,
        const std::string& target_status);

private:
    struct ConnectionCloser {
        void operator()(sqlite3* connection) const noexcept;
    };

    void initialize_schema();

    EventStoreMode mode_;
    std::unique_ptr<sqlite3, ConnectionCloser> database_;
};

} // namespace edge_video
