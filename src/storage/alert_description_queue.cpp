/*
 * 模块实现：storage/alert_description_queue
 * 在独立 SQLite 库保存待处理任务和描述结果，从只读告警库补充队列。
 * 完整告警身份作为唯一键，连接及预处理语句均由本模块在 CPU 管理。
 * 每次领任务和写结果各自提交，worker 推理期间没有打开的队列事务。
 * HTTP 查询通过单独的只读连接获取状态和描述文本。
 */
#include "edge_video/storage/alert_description_queue.hpp"

#include <sqlite3.h>
#include <stdexcept>

namespace edge_video {
namespace {

constexpr int max_pending = 8;
constexpr int busy_timeout_ms = 250;

constexpr auto schema = R"SQL(
    CREATE TABLE IF NOT EXISTS jobs (
        id INTEGER PRIMARY KEY,
        camera TEXT NOT NULL,
        source_id TEXT NOT NULL,
        run_id TEXT NOT NULL,
        zone_id TEXT NOT NULL,
        event_id INTEGER NOT NULL CHECK (event_id > 0),
        created_utc_ms INTEGER NOT NULL,
        status TEXT NOT NULL DEFAULT 'pending'
            CHECK (status IN ('pending', 'running', 'done', 'timed_out', 'failed')),
        description TEXT,
        error TEXT,
        UNIQUE (camera, source_id, run_id, zone_id, event_id)
    );
)SQL";

constexpr auto refill_sql = R"SQL(
    WITH candidates(camera, source_id, run_id, zone_id, event_id, created_utc_ms) AS (
        SELECT 'csi', source_id, run_id, zone_id, event_id, created_utc_ms
        FROM csi.alerts
        UNION ALL
        SELECT 'usb', source_id, run_id, zone_id, event_id, created_utc_ms
        FROM usb.alerts
    )
    INSERT INTO jobs (camera, source_id, run_id, zone_id, event_id, created_utc_ms)
    SELECT camera, source_id, run_id, zone_id, event_id, created_utc_ms
    FROM candidates AS c
    WHERE NOT EXISTS (
        SELECT 1 FROM jobs AS j
        WHERE (j.camera, j.source_id, j.run_id, j.zone_id, j.event_id)
            = (c.camera, c.source_id, c.run_id, c.zone_id, c.event_id)
    )
    ORDER BY c.created_utc_ms, c.camera, c.source_id, c.run_id, c.zone_id, c.event_id
    LIMIT (SELECT MAX(0, ?1 - COUNT(*)) FROM jobs WHERE status = 'pending');
)SQL";

void require_status(sqlite3* db, int status, int expected, const char* operation)
{
    if (status != expected) {
        throw std::runtime_error(std::string(operation) + ": " +
            (db ? sqlite3_errmsg(db) : sqlite3_errstr(status)));
    }
}

using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

Statement prepare(sqlite3* db, const char* sql)
{
    sqlite3_stmt* raw = nullptr;
    const int status = sqlite3_prepare_v2(db, sql, -1, &raw, nullptr);
    Statement statement(raw, sqlite3_finalize);
    require_status(db, status, SQLITE_OK, "Prepare queue query");
    return statement;
}

void bind_text(sqlite3* db, sqlite3_stmt* stmt, int index, const std::string& value)
{
    require_status(db, sqlite3_bind_text64(
        stmt, index, value.data(), value.size(), SQLITE_TRANSIENT, SQLITE_UTF8),
        SQLITE_OK, "Bind queue text");
}

std::string read_text(sqlite3_stmt* stmt, int index)
{
    const auto* text = sqlite3_column_text(stmt, index);
    if (text == nullptr) {
        throw std::runtime_error("Missing alert identity");
    }
    return {reinterpret_cast<const char*>(text),
            static_cast<std::size_t>(sqlite3_column_bytes(stmt, index))};
}

void exec(sqlite3* db, const char* sql)
{
    require_status(db, sqlite3_exec(db, sql, nullptr, nullptr, nullptr),
                   SQLITE_OK, "Execute queue SQL");
}

void attach_read_only(sqlite3* db, const char* sql, const std::filesystem::path& path)
{
    std::string uri = "file:";
    for (const char character : std::filesystem::absolute(path).string()) {
        switch (character) {
        case '%':
            uri += "%25";
            break;
        case '?':
            uri += "%3F";
            break;
        case '#':
            uri += "%23";
            break;
        default:
            uri += character;
            break;
        }
    }
    uri += "?mode=ro";
    const auto statement = prepare(db, sql);
    bind_text(db, statement.get(), 1, uri);
    require_status(db, sqlite3_step(statement.get()), SQLITE_DONE, "Attach alert database");
}

std::optional<AlertDescriptionJob> next_pending(sqlite3* db)
{
    const auto statement = prepare(db, R"SQL(
        SELECT id, camera, source_id, run_id, zone_id, event_id
        FROM jobs WHERE status = 'pending' ORDER BY id LIMIT 1;
    )SQL");
    const int status = sqlite3_step(statement.get());
    if (status == SQLITE_DONE) {
        return std::nullopt;
    }
    require_status(db, status, SQLITE_ROW, "Read pending job");
    return AlertDescriptionJob{
        sqlite3_column_int64(statement.get(), 0),
        read_text(statement.get(), 1), read_text(statement.get(), 2),
        read_text(statement.get(), 3), read_text(statement.get(), 4),
        static_cast<std::uint64_t>(sqlite3_column_int64(statement.get(), 5)),
    };
}

} // namespace

const char* alert_description_status_text(AlertDescriptionStatus status) noexcept
{
    switch (status) {
    case AlertDescriptionStatus::Done:
        return "done";
    case AlertDescriptionStatus::TimedOut:
        return "timed_out";
    case AlertDescriptionStatus::Failed:
        return "failed";
    }
    return "failed";
}

void AlertDescriptionQueue::ConnectionCloser::operator()(sqlite3* db) const noexcept
{
    sqlite3_close(db);
}

AlertDescriptionQueue::AlertDescriptionQueue(
    const std::filesystem::path& queue_path,
    const std::filesystem::path& csi_database,
    const std::filesystem::path& usb_database)
{
    sqlite3* raw = nullptr;
    const int status = sqlite3_open_v2(queue_path.c_str(), &raw,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_URI, nullptr);
    database_.reset(raw);
    require_status(raw, status, SQLITE_OK, "Open description queue");
    require_status(raw, sqlite3_busy_timeout(raw, busy_timeout_ms),
                   SQLITE_OK, "Set queue busy timeout");
    attach_read_only(raw, "ATTACH DATABASE ?1 AS csi;", csi_database);
    attach_read_only(raw, "ATTACH DATABASE ?1 AS usb;", usb_database);
    exec(raw, schema);
    exec(raw, "UPDATE jobs SET status = 'failed', error = 'Worker interrupted' "
              "WHERE status = 'running';");
}

bool AlertDescriptionQueue::refill()
{
    sqlite3* db = database_.get();
    // 重新编译 SQL 和扫描告警时都可能遇到源库锁。
    sqlite3_stmt* raw = nullptr;
    const int prepared = sqlite3_prepare_v2(db, refill_sql, -1, &raw, nullptr);
    const Statement statement(raw, sqlite3_finalize);
    if (prepared == SQLITE_BUSY || prepared == SQLITE_LOCKED) {
        return false;
    }
    require_status(db, prepared, SQLITE_OK, "Prepare queue refill");
    require_status(db, sqlite3_bind_int(raw, 1, max_pending),
                   SQLITE_OK, "Bind queue capacity");
    const int status = sqlite3_step(raw);
    if (status == SQLITE_BUSY || status == SQLITE_LOCKED) {
        return false;
    }
    require_status(db, status, SQLITE_DONE, "Refill description queue");
    return true;
}

std::optional<AlertDescriptionJob> AlertDescriptionQueue::start_next()
{
    sqlite3* db = database_.get();
    auto job = next_pending(db);
    if (job) {
        const auto statement = prepare(db,
            "UPDATE jobs SET status = 'running' WHERE id = ?1 AND status = 'pending';");
        require_status(db, sqlite3_bind_int64(statement.get(), 1, job->id),
                       SQLITE_OK, "Bind job identity");
        require_status(db, sqlite3_step(statement.get()), SQLITE_DONE, "Start description job");
        if (sqlite3_changes(db) != 1) {
            throw std::runtime_error("Pending description job changed before claim");
        }
    }
    return job;
}

void AlertDescriptionQueue::finish(
    std::int64_t id, AlertDescriptionStatus status, const std::string& message)
{
    sqlite3* db = database_.get();
    const auto statement = prepare(db, R"SQL(
        UPDATE jobs
        SET status = ?1,
            description = CASE WHEN ?1 = 'done' THEN ?2 END,
            error = CASE WHEN ?1 <> 'done' THEN ?2 END
        WHERE id = ?3 AND status = 'running';
    )SQL");
    bind_text(db, statement.get(), 1, alert_description_status_text(status));
    bind_text(db, statement.get(), 2, message);
    require_status(db, sqlite3_bind_int64(statement.get(), 3, id),
                   SQLITE_OK, "Bind completed job identity");
    require_status(db, sqlite3_step(statement.get()), SQLITE_DONE, "Save description result");
    if (sqlite3_changes(db) != 1) {
        throw std::runtime_error("Description job is no longer running");
    }
}

std::optional<AlertDescriptionResult> find_alert_description(
    const std::filesystem::path& queue_path,
    const std::string& camera,
    const std::string& source_id,
    const std::string& run_id,
    const std::string& zone_id,
    std::int64_t event_id)
{
    sqlite3* raw = nullptr;
    const int opened = sqlite3_open_v2(
        queue_path.c_str(), &raw, SQLITE_OPEN_READONLY, nullptr);
    const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, sqlite3_close);
    require_status(raw, opened, SQLITE_OK, "Open description database read-only");
    require_status(raw, sqlite3_busy_timeout(raw, busy_timeout_ms),
                   SQLITE_OK, "Set description query busy timeout");

    const auto statement = prepare(raw, R"SQL(
        SELECT status, description
        FROM jobs
        WHERE camera = ?1 AND source_id = ?2 AND run_id = ?3
          AND zone_id = ?4 AND event_id = ?5;
    )SQL");

    bind_text(raw, statement.get(), 1, camera);
    bind_text(raw, statement.get(), 2, source_id);
    bind_text(raw, statement.get(), 3, run_id);
    bind_text(raw, statement.get(), 4, zone_id);
    require_status(raw, sqlite3_bind_int64(statement.get(), 5, event_id),
                   SQLITE_OK, "Bind description event identity");

    const int step = sqlite3_step(statement.get());
    if (step == SQLITE_DONE) {
        return std::nullopt;
    }
    require_status(raw, step, SQLITE_ROW, "Read alert description");

    AlertDescriptionResult result{read_text(statement.get(), 0), std::nullopt};
    if (sqlite3_column_type(statement.get(), 1) != SQLITE_NULL) {
        result.description = read_text(statement.get(), 1);
    }
    return result;
}

} // namespace edge_video
