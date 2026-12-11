/*
 * 模块实现：storage/event_store
 * 管理SQLite连接、事件/告警查询及写入事务。
 * 停留转换与新告警同事务保存；人工状态按new→acknowledged→closed推进。
 * 同目标请求不修改时间，不存在与冲突分别返回；SQLite故障抛出异常。
 * 连接、语句和事务通过RAII管理，全部数据操作位于CPU。
 * 各连接允许短暂等待其他连接释放数据库锁。
 * 从已有告警中读取去重身份组合，供页面发现可选查询范围。
 */

#include "edge_video/storage/event_store.hpp"

#include <cstdio>
#include <stdexcept>
#include <string>
#include <cmath>
#include <limits>
#include <chrono>

#include <sqlite3.h>

namespace edge_video {

namespace {

constexpr int busy_timeout_ms = 250;

struct StatementCloser {
    void operator()(sqlite3_stmt* statement) const noexcept
    {
        // 执行错误由 sqlite3_step 的调用方处理；
        // finalize 无论此前执行成功与否，都释放语句对象。
        sqlite3_finalize(statement);
    }
};

using Statement = std::unique_ptr<sqlite3_stmt, StatementCloser>;

// 借用数据库连接；未成功提交的事务在析构时回滚。
class WriteTransaction {
public:
    explicit WriteTransaction(sqlite3* database)
        : database_(database)
    {
        if (sqlite3_exec(
                database_, "BEGIN IMMEDIATE;",
                nullptr, nullptr, nullptr) != SQLITE_OK) {
            throw std::runtime_error(
                std::string("Failed to begin transaction: ") +
                sqlite3_errmsg(database_));
        }
    }

    ~WriteTransaction() noexcept
    {
        if (!active_) {
            return;
        }

        if (sqlite3_exec(
                database_, "ROLLBACK;",
                nullptr, nullptr, nullptr) != SQLITE_OK) {
            std::fprintf(
                stderr,
                "[SQLite] Failed to roll back transaction: %s\n",
                sqlite3_errmsg(database_));
        }
    }

    WriteTransaction(const WriteTransaction&) = delete;
    WriteTransaction& operator=(const WriteTransaction&) = delete;

    void commit()
    {
        if (sqlite3_exec(
                database_, "COMMIT;",
                nullptr, nullptr, nullptr) != SQLITE_OK) {
            throw std::runtime_error(
                std::string("Failed to commit transaction: ") +
                sqlite3_errmsg(database_));
        }

        active_ = false;
    }

private:
    sqlite3* database_;
    bool active_ = true;
};

Statement prepare_statement(sqlite3* database, const char* sql)
{
    sqlite3_stmt* raw = nullptr;

    const int status = sqlite3_prepare_v2(
        database, sql, -1, &raw, nullptr);

    Statement statement(raw);

    if (status != SQLITE_OK) {
        throw std::runtime_error(
            std::string("Failed to prepare SQL: ") +
            sqlite3_errmsg(database));
    }

    return statement;
}

sqlite3_int64 checked_id(std::uint64_t value)
{
    const auto maximum = static_cast<std::uint64_t>(
        std::numeric_limits<sqlite3_int64>::max());

    if (value == 0 || value > maximum) {
        throw std::invalid_argument(
            "Event identifier is outside SQLite integer range");
    }

    return static_cast<sqlite3_int64>(value);
}

void validate_text(const std::string& value)
{
    if (value.empty() ||
        value.find('\0') != std::string::npos ||
        value.size() >
            static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw std::invalid_argument("Invalid event text value");
    }
}

const char* transition_text(ZoneTransition transition)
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

    throw std::invalid_argument("Invalid event transition");
}

std::string read_text_column(sqlite3_stmt* statement, int column)
{
    if (sqlite3_column_type(statement, column) != SQLITE_TEXT) {
        throw std::runtime_error("Expected a text column in event row");
    }

    const unsigned char* text =
        sqlite3_column_text(statement, column);

    if (text == nullptr) {
        throw std::runtime_error("Failed to read event text");
    }

    const int bytes = sqlite3_column_bytes(statement, column);

    return std::string(
        reinterpret_cast<const char*>(text),
        static_cast<std::size_t>(bytes));
}

} // namespace

void EventStore::ConnectionCloser::operator()(
    sqlite3* connection) const noexcept
{
    if (connection == nullptr) {
        return;
    }

    const int status = sqlite3_close(connection);

    if (status != SQLITE_OK) {
        std::fprintf(
            stderr,
            "[SQLite] Failed to close database: %s\n",
            sqlite3_errmsg(connection));
    }
}

EventStore::EventStore(
    const std::filesystem::path& path,
    EventStoreMode mode)
    : mode_(mode)
{
    if (path.empty()) {
        throw std::invalid_argument("Database path must not be empty");
    }

    if (mode_ != EventStoreMode::ReadWrite &&
        mode_ != EventStoreMode::ReadOnly &&
        mode_ != EventStoreMode::ReadWriteExisting) {
        throw std::invalid_argument("Invalid event store mode");
    }

    const auto absolute_path = std::filesystem::absolute(path);

    if (mode_ == EventStoreMode::ReadWrite) {
        std::filesystem::create_directories(
            absolute_path.parent_path());
    }

    const std::string filename = absolute_path.string();

    int flags = SQLITE_OPEN_READONLY;

    if (mode_ == EventStoreMode::ReadWrite) {
        flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE;
    } else if (mode_ == EventStoreMode::ReadWriteExisting) {
        flags = SQLITE_OPEN_READWRITE;
    }

    sqlite3* connection = nullptr;

    const int status = sqlite3_open_v2(
        filename.c_str(), &connection, flags, nullptr);

    database_.reset(connection);

    if (status != SQLITE_OK) {
        const std::string message =
            database_
                ? sqlite3_errmsg(database_.get())
                : sqlite3_errstr(status);

        throw std::runtime_error(
            "Failed to open event database: " + message);
    }

    if (sqlite3_busy_timeout(database_.get(), busy_timeout_ms) != SQLITE_OK) {
        throw std::runtime_error(
            std::string("Failed to set SQLite busy timeout: ") +
            sqlite3_errmsg(database_.get()));
    }

    if (mode_ == EventStoreMode::ReadWrite) {
        initialize_schema();
    }
}

void EventStore::initialize_schema()
{
    const char* sql = R"SQL(
        CREATE TABLE IF NOT EXISTS event_transitions (
            source_id TEXT NOT NULL CHECK(length(source_id) > 0),
            run_id TEXT NOT NULL CHECK(length(run_id) > 0),
            zone_id TEXT NOT NULL CHECK(length(zone_id) > 0),

            event_id INTEGER NOT NULL CHECK(event_id > 0),
            track_id INTEGER NOT NULL CHECK(track_id > 0),
            sequence INTEGER NOT NULL CHECK(sequence > 0),

            transition TEXT NOT NULL CHECK(
                transition IN (
                    'entered',
                    'dwell_reached',
                    'left',
                    'lost',
                    'stream_ended'
                )
            ),

            media_seconds REAL NOT NULL,
            snapshot_path TEXT NOT NULL CHECK(length(snapshot_path) > 0),

            PRIMARY KEY (
                source_id,
                run_id,
                zone_id,
                event_id,
                transition
            )
        );

        CREATE TABLE IF NOT EXISTS alerts (
            source_id TEXT NOT NULL CHECK(length(source_id) > 0),
            run_id TEXT NOT NULL CHECK(length(run_id) > 0),
            zone_id TEXT NOT NULL CHECK(length(zone_id) > 0),
            event_id INTEGER NOT NULL CHECK(event_id > 0),

            status TEXT NOT NULL DEFAULT 'new' CHECK(
                status IN ('new', 'acknowledged', 'closed')
            ),

            created_utc_ms INTEGER NOT NULL CHECK(created_utc_ms >= 0),
            updated_utc_ms INTEGER NOT NULL CHECK(
                updated_utc_ms >= created_utc_ms
            ),

            PRIMARY KEY (
                source_id,
                run_id,
                zone_id,
                event_id
            )
        );
    )SQL";

    const int status = sqlite3_exec(
        database_.get(),
        sql,
        nullptr,
        nullptr,
        nullptr);

    if (status != SQLITE_OK) {
        throw std::runtime_error(
            std::string("Failed to initialize event schema: ") +
            sqlite3_errmsg(database_.get()));
    }
}

void EventStore::append(
    const ZoneEventRecord& event,
    const std::string& snapshot_path)
{
    validate_text(event.source_id);
    validate_text(event.run_id);
    validate_text(event.zone_id);
    validate_text(snapshot_path);

    if (mode_ == EventStoreMode::ReadOnly) {
        throw std::logic_error("Cannot append to a read-only event store");
    }

    const sqlite3_int64 event_id = checked_id(event.event_id);
    const sqlite3_int64 track_id = checked_id(event.track_id);
    const sqlite3_int64 sequence = checked_id(event.sequence);

    if (!std::isfinite(event.media_seconds)) {
        throw std::invalid_argument("Invalid event media time");
    }

    const char* transition = transition_text(event.transition);

    const char* sql = R"SQL(
        INSERT INTO event_transitions (
            source_id, run_id, zone_id,
            event_id, track_id, sequence,
            transition, media_seconds, snapshot_path
        ) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9);
    )SQL";

    WriteTransaction transaction(database_.get());

    auto statement = prepare_statement(database_.get(), sql);

    const auto check_bind = [&](int status) {
        if (status != SQLITE_OK) {
            throw std::runtime_error(
                std::string("Failed to bind event value: ") +
                sqlite3_errmsg(database_.get()));
        }
    };

    const auto bind_text = [&](int index, const std::string& value) {
        check_bind(sqlite3_bind_text(
            statement.get(),
            index,
            value.c_str(),
            static_cast<int>(value.size()),
            SQLITE_TRANSIENT));
    };

    bind_text(1, event.source_id);
    bind_text(2, event.run_id);
    bind_text(3, event.zone_id);

    check_bind(sqlite3_bind_int64(statement.get(), 4, event_id));
    check_bind(sqlite3_bind_int64(statement.get(), 5, track_id));
    check_bind(sqlite3_bind_int64(statement.get(), 6, sequence));

    check_bind(sqlite3_bind_text(
        statement.get(), 7, transition, -1, SQLITE_TRANSIENT));

    check_bind(sqlite3_bind_double(
        statement.get(), 8, event.media_seconds));

    bind_text(9, snapshot_path);

    const int status = sqlite3_step(statement.get());

    if (status != SQLITE_DONE) {
        if (sqlite3_extended_errcode(database_.get()) ==
            SQLITE_CONSTRAINT_PRIMARYKEY) {
            throw std::invalid_argument(
                "Duplicate event transition identity");
        }

        throw std::runtime_error(
            std::string("Failed to insert event transition: ") +
            sqlite3_errmsg(database_.get()));
    }

    if (event.transition == ZoneTransition::DwellReached) {
        const auto now = std::chrono::system_clock::now();
        const auto utc_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                now.time_since_epoch()).count();

        if (utc_ms < 0) {
            throw std::runtime_error("Invalid alert creation time");
        }

        const char* alert_sql = R"SQL(
            INSERT INTO alerts (
                source_id, run_id, zone_id, event_id,
                status, created_utc_ms, updated_utc_ms
            ) VALUES (?1, ?2, ?3, ?4, 'new', ?5, ?5);
        )SQL";

        statement = prepare_statement(database_.get(), alert_sql);

        bind_text(1, event.source_id);
        bind_text(2, event.run_id);
        bind_text(3, event.zone_id);

        check_bind(sqlite3_bind_int64(statement.get(), 4, event_id));
        check_bind(sqlite3_bind_int64(
            statement.get(),
            5,
            static_cast<sqlite3_int64>(utc_ms)));

        if (sqlite3_step(statement.get()) != SQLITE_DONE) {
            throw std::runtime_error(
                std::string("Failed to insert alert: ") +
                sqlite3_errmsg(database_.get()));
        }
    }

    statement.reset();
    transaction.commit();
}

std::uint64_t EventStore::transition_count() const
{
    auto statement = prepare_statement(
        database_.get(),
        "SELECT COUNT(*) FROM event_transitions;");

    if (sqlite3_step(statement.get()) != SQLITE_ROW) {
        throw std::runtime_error(
            std::string("Failed to read transition count: ") +
            sqlite3_errmsg(database_.get()));
    }

    const sqlite3_int64 count =
        sqlite3_column_int64(statement.get(), 0);

    if (count < 0) {
        throw std::runtime_error("Invalid transition count");
    }

    if (sqlite3_step(statement.get()) != SQLITE_DONE) {
        throw std::runtime_error(
            std::string("Failed to finish transition count query: ") +
            sqlite3_errmsg(database_.get()));
    }

    return static_cast<std::uint64_t>(count);
}

std::vector<EventTransitionRow> EventStore::find_event(
    const std::string& source_id,
    const std::string& run_id,
    const std::string& zone_id,
    std::uint64_t event_id) const
{
    validate_text(source_id);
    validate_text(run_id);
    validate_text(zone_id);
    const sqlite3_int64 stored_id = checked_id(event_id);

    const char* sql = R"SQL(
        SELECT track_id, sequence, transition,
               media_seconds, snapshot_path
        FROM event_transitions
        WHERE source_id = ?1
          AND run_id = ?2
          AND zone_id = ?3
          AND event_id = ?4
        ORDER BY sequence,
            CASE transition
                WHEN 'entered' THEN 0
                WHEN 'dwell_reached' THEN 1
                ELSE 2
            END,
            transition;
    )SQL";

    auto statement = prepare_statement(database_.get(), sql);

    const auto check_bind = [&](int status) {
        if (status != SQLITE_OK) {
            throw std::runtime_error(
                std::string("Failed to bind event query: ") +
                sqlite3_errmsg(database_.get()));
        }
    };

    const auto bind_text = [&](int index, const std::string& value) {
        check_bind(sqlite3_bind_text(
            statement.get(),
            index,
            value.c_str(),
            static_cast<int>(value.size()),
            SQLITE_TRANSIENT));
    };

    bind_text(1, source_id);
    bind_text(2, run_id);
    bind_text(3, zone_id);
    check_bind(sqlite3_bind_int64(statement.get(), 4, stored_id));

    std::vector<EventTransitionRow> rows;

    while (true) {
        const int status = sqlite3_step(statement.get());

        if (status == SQLITE_DONE) {
            break;
        }

        if (status != SQLITE_ROW) {
            throw std::runtime_error(
                std::string("Failed to query event: ") +
                sqlite3_errmsg(database_.get()));
        }

        if (sqlite3_column_type(statement.get(), 0) != SQLITE_INTEGER ||
            sqlite3_column_type(statement.get(), 1) != SQLITE_INTEGER) {
            throw std::runtime_error("Invalid stored event identifiers");
        }

        const sqlite3_int64 track_id =
            sqlite3_column_int64(statement.get(), 0);
        const sqlite3_int64 sequence =
            sqlite3_column_int64(statement.get(), 1);

        if (track_id <= 0 || sequence <= 0) {
            throw std::runtime_error("Invalid stored event identifiers");
        }

        const int time_type = sqlite3_column_type(statement.get(), 3);
        if (time_type != SQLITE_FLOAT && time_type != SQLITE_INTEGER) {
            throw std::runtime_error("Invalid stored event time type");
        }

        EventTransitionRow row;
        row.track_id = static_cast<std::uint64_t>(track_id);
        row.sequence = static_cast<std::uint64_t>(sequence);
        row.transition = read_text_column(statement.get(), 2);
        row.media_seconds = sqlite3_column_double(statement.get(), 3);
        row.snapshot_path = read_text_column(statement.get(), 4);

        if (!std::isfinite(row.media_seconds)) {
            throw std::runtime_error("Invalid stored event media time");
        }

        rows.push_back(row);
    }

    return rows;
}

std::vector<EventSummaryRow> EventStore::list_events(
    const std::string& source_id,
    const std::string& run_id,
    const std::string& zone_id,
    std::uint32_t limit) const
{
    validate_text(source_id);
    validate_text(run_id);
    validate_text(zone_id);

    if (limit == 0 || limit > 100) {
        throw std::invalid_argument(
            "Event list limit must be between 1 and 100");
    }

    const char* sql = R"SQL(
        SELECT event_id,
               COUNT(*),
               MIN(media_seconds),
               MAX(media_seconds)
        FROM event_transitions
        WHERE source_id = ?1
          AND run_id = ?2
          AND zone_id = ?3
        GROUP BY event_id
        ORDER BY event_id DESC
        LIMIT ?4;
    )SQL";

    auto statement = prepare_statement(database_.get(), sql);

    const auto check_bind = [&](int status) {
        if (status != SQLITE_OK) {
            throw std::runtime_error(
                std::string("Failed to bind event list query: ") +
                sqlite3_errmsg(database_.get()));
        }
    };

    const auto bind_text = [&](int index, const std::string& value) {
        check_bind(sqlite3_bind_text(
            statement.get(),
            index,
            value.c_str(),
            static_cast<int>(value.size()),
            SQLITE_TRANSIENT));
    };

    bind_text(1, source_id);
    bind_text(2, run_id);
    bind_text(3, zone_id);

    check_bind(sqlite3_bind_int(
        statement.get(), 4, static_cast<int>(limit)));

    std::vector<EventSummaryRow> rows;

    while (true) {
        const int status = sqlite3_step(statement.get());

        if (status == SQLITE_DONE) {
            break;
        }

        if (status != SQLITE_ROW) {
            throw std::runtime_error(
                std::string("Failed to list events: ") +
                sqlite3_errmsg(database_.get()));
        }

        if (sqlite3_column_type(statement.get(), 0) != SQLITE_INTEGER ||
            sqlite3_column_type(statement.get(), 1) != SQLITE_INTEGER) {
            throw std::runtime_error("Invalid event summary integers");
        }

        const sqlite3_int64 event_id =
            sqlite3_column_int64(statement.get(), 0);
        const sqlite3_int64 count =
            sqlite3_column_int64(statement.get(), 1);

        if (event_id <= 0 || count <= 0) {
            throw std::runtime_error("Invalid event summary values");
        }

        for (int column = 2; column <= 3; ++column) {
            const int type = sqlite3_column_type(statement.get(), column);

            if (type != SQLITE_FLOAT && type != SQLITE_INTEGER) {
                throw std::runtime_error("Invalid event summary time type");
            }
        }

        EventSummaryRow row;
        row.event_id = static_cast<std::uint64_t>(event_id);
        row.transition_count = static_cast<std::uint64_t>(count);
        row.first_record_seconds =
            sqlite3_column_double(statement.get(), 2);
        row.last_record_seconds =
            sqlite3_column_double(statement.get(), 3);

        if (!std::isfinite(row.first_record_seconds) ||
            !std::isfinite(row.last_record_seconds) ||
            row.first_record_seconds > row.last_record_seconds) {
            throw std::runtime_error("Invalid event summary time range");
        }

        rows.push_back(row);
    }

    return rows;
}

std::vector<AlertScopeRow> EventStore::list_alert_scopes() const
{
    const char* sql = R"SQL(
        SELECT DISTINCT source_id, run_id, zone_id
        FROM alerts
        ORDER BY source_id, run_id, zone_id;
    )SQL";

    auto statement = prepare_statement(database_.get(), sql);
    std::vector<AlertScopeRow> rows;

    while (true) {
        const int status = sqlite3_step(statement.get());

        if (status == SQLITE_DONE) {
            break;
        }

        if (status != SQLITE_ROW) {
            throw std::runtime_error(
                std::string("Failed to list alert scopes: ") +
                sqlite3_errmsg(database_.get()));
        }

        AlertScopeRow row;
        row.source_id = read_text_column(statement.get(), 0);
        row.run_id = read_text_column(statement.get(), 1);
        row.zone_id = read_text_column(statement.get(), 2);

        validate_text(row.source_id);
        validate_text(row.run_id);
        validate_text(row.zone_id);

        rows.push_back(row);
    }

    return rows;
}

std::vector<AlertRow> EventStore::list_alerts(
    const std::string& source_id,
    const std::string& run_id,
    const std::string& zone_id,
    std::uint32_t limit) const
{
    validate_text(source_id);
    validate_text(run_id);
    validate_text(zone_id);

    if (limit == 0 || limit > 100) {
        throw std::invalid_argument(
            "Alert list limit must be between 1 and 100");
    }

    const char* sql = R"SQL(
        SELECT event_id, status, created_utc_ms, updated_utc_ms
        FROM alerts
        WHERE source_id = ?1
          AND run_id = ?2
          AND zone_id = ?3
        ORDER BY event_id DESC
        LIMIT ?4;
    )SQL";

    auto statement = prepare_statement(database_.get(), sql);

    const auto check_bind = [&](int status) {
        if (status != SQLITE_OK) {
            throw std::runtime_error(
                std::string("Failed to bind alert list query: ") +
                sqlite3_errmsg(database_.get()));
        }
    };

    const auto bind_text = [&](int index, const std::string& value) {
        check_bind(sqlite3_bind_text(
            statement.get(),
            index,
            value.c_str(),
            static_cast<int>(value.size()),
            SQLITE_TRANSIENT));
    };

    bind_text(1, source_id);
    bind_text(2, run_id);
    bind_text(3, zone_id);

    check_bind(sqlite3_bind_int(
        statement.get(), 4, static_cast<int>(limit)));

    std::vector<AlertRow> rows;

    while (true) {
        const int status = sqlite3_step(statement.get());

        if (status == SQLITE_DONE) {
            break;
        }

        if (status != SQLITE_ROW) {
            throw std::runtime_error(
                std::string("Failed to list alerts: ") +
                sqlite3_errmsg(database_.get()));
        }

        if (sqlite3_column_type(statement.get(), 0) != SQLITE_INTEGER ||
            sqlite3_column_type(statement.get(), 2) != SQLITE_INTEGER ||
            sqlite3_column_type(statement.get(), 3) != SQLITE_INTEGER) {
            throw std::runtime_error("Invalid stored alert integer types");
        }

        const sqlite3_int64 event_id =
            sqlite3_column_int64(statement.get(), 0);
        const sqlite3_int64 created_utc_ms =
            sqlite3_column_int64(statement.get(), 2);
        const sqlite3_int64 updated_utc_ms =
            sqlite3_column_int64(statement.get(), 3);

        if (event_id <= 0 ||
            created_utc_ms < 0 ||
            updated_utc_ms < created_utc_ms) {
            throw std::runtime_error("Invalid stored alert values");
        }

        AlertRow row;
        row.event_id = static_cast<std::uint64_t>(event_id);
        row.status = read_text_column(statement.get(), 1);
        row.created_utc_ms = created_utc_ms;
        row.updated_utc_ms = updated_utc_ms;

        if (row.status != "new" &&
            row.status != "acknowledged" &&
            row.status != "closed") {
            throw std::runtime_error("Invalid stored alert status");
        }

        rows.push_back(row);
    }

    return rows;
}

AlertUpdateResult EventStore::update_alert_status(
    const std::string& source_id,
    const std::string& run_id,
    const std::string& zone_id,
    std::uint64_t event_id,
    const std::string& target_status)
{
    if (mode_ == EventStoreMode::ReadOnly) {
        throw std::logic_error(
            "Cannot update alerts in a read-only event store");
    }

    validate_text(source_id);
    validate_text(run_id);
    validate_text(zone_id);
    const sqlite3_int64 stored_id = checked_id(event_id);

    if (target_status != "acknowledged" && target_status != "closed") {
        throw std::invalid_argument(
            "Target status must be acknowledged or closed");
    }

    const char* previous_status =
        target_status == "acknowledged" ? "new" : "acknowledged";

    const auto utc_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();

    if (utc_ms < 0) {
        throw std::runtime_error("Invalid alert update time");
    }

    WriteTransaction transaction(database_.get());

    auto statement = prepare_statement(
        database_.get(),
        R"SQL(
            UPDATE alerts
            SET status = ?5,
                updated_utc_ms = MAX(updated_utc_ms, ?6)
            WHERE source_id = ?1
              AND run_id = ?2
              AND zone_id = ?3
              AND event_id = ?4
              AND status = ?7;
        )SQL");

    const auto check_bind = [&](int status) {
        if (status != SQLITE_OK) {
            throw std::runtime_error(
                std::string("Failed to bind alert update: ") +
                sqlite3_errmsg(database_.get()));
        }
    };

    const auto bind_text = [&](int index, const std::string& value) {
        check_bind(sqlite3_bind_text(
            statement.get(),
            index,
            value.c_str(),
            static_cast<int>(value.size()),
            SQLITE_TRANSIENT));
    };

    const auto bind_identity = [&]() {
        bind_text(1, source_id);
        bind_text(2, run_id);
        bind_text(3, zone_id);
        check_bind(sqlite3_bind_int64(
            statement.get(), 4, stored_id));
    };

    bind_identity();
    bind_text(5, target_status);
    check_bind(sqlite3_bind_int64(
        statement.get(), 6, static_cast<sqlite3_int64>(utc_ms)));
    bind_text(7, previous_status);

    if (sqlite3_step(statement.get()) != SQLITE_DONE) {
        throw std::runtime_error(
            std::string("Failed to update alert: ") +
            sqlite3_errmsg(database_.get()));
    }

    const int changed = sqlite3_changes(database_.get());

    if (changed == 1) {
        statement.reset();
        transaction.commit();
        return AlertUpdateResult::Updated;
    }

    if (changed != 0) {
        throw std::runtime_error("Unexpected alert update row count");
    }

    // 没有满足前置状态的行：区分不存在、重复请求和状态冲突。
    statement = prepare_statement(
        database_.get(),
        R"SQL(
            SELECT status
            FROM alerts
            WHERE source_id = ?1
              AND run_id = ?2
              AND zone_id = ?3
              AND event_id = ?4;
        )SQL");

    bind_identity();

    const int status = sqlite3_step(statement.get());
    AlertUpdateResult result = AlertUpdateResult::NotFound;

    if (status == SQLITE_ROW) {
        const std::string current_status =
            read_text_column(statement.get(), 0);

        if (current_status != "new" &&
            current_status != "acknowledged" &&
            current_status != "closed") {
            throw std::runtime_error("Invalid stored alert status");
        }

        result = current_status == target_status
            ? AlertUpdateResult::Unchanged
            : AlertUpdateResult::Conflict;

        if (sqlite3_step(statement.get()) != SQLITE_DONE) {
            throw std::runtime_error(
                "Failed to finish alert status query");
        }
    } else if (status != SQLITE_DONE) {
        throw std::runtime_error(
            std::string("Failed to query alert status: ") +
            sqlite3_errmsg(database_.get()));
    }

    statement.reset();
    transaction.commit();
    return result;
}

EventStore::~EventStore() = default;

} // namespace edge_video
