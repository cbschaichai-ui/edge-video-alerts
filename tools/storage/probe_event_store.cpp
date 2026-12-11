/*
 * 诊断入口：storage/probe_event_store
 * 验证固定事件写入、重复拒绝、重开保留及人工告警状态更新。
 * 检查确认/关闭、重复请求、不存在和冲突，使用独立空实验数据库。
 * 记录及抓拍路径为测试数据，不运行视频或推理，不创建实际图片。
 */

#include "edge_video/storage/event_store.hpp"

#include <exception>
#include <iostream>
#include <stdexcept>

namespace {

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

} // namespace

int main(int argc, char* argv[])
{
    if (argc != 2) {
        std::cerr << "Usage: " << argv[0]
                  << " <database_path>\n";
        return 2;
    }

    try {
        edge_video::ZoneEventRecord event;
        event.source_id = "probe_source";
        event.run_id = "probe_run";
        event.zone_id = "probe_zone";
        event.event_id = 1;
        event.track_id = 3;

        // 特意包含单引号，检查字符串作为参数传入。
        const std::string snapshot_path =
            "probe/person's_event_1.png";

        {
            edge_video::EventStore store(argv[1]);

            require(
                store.transition_count() == 0,
                "Probe requires an empty database");

            event.sequence = 3;
            event.transition = edge_video::ZoneTransition::Entered;
            event.media_seconds = 0.2;
            store.append(event, snapshot_path);

            bool duplicate_rejected = false;
            try {
                store.append(event, snapshot_path);
            } catch (const std::invalid_argument&) {
                duplicate_rejected = true;
            }

            require(duplicate_rejected, "Duplicate was not rejected");
            require(
                store.transition_count() == 1,
                "Duplicate changed the row count");

            std::cout << "Duplicate transition rejected\n";

            event.sequence = 13;
            event.transition =
                edge_video::ZoneTransition::DwellReached;
            event.media_seconds = 1.2;
            store.append(event, snapshot_path);

            event.sequence = 32;
            event.transition = edge_video::ZoneTransition::Lost;
            event.media_seconds = 3.1;
            store.append(event, snapshot_path);

            require(
                store.transition_count() == 3,
                "Unexpected inserted row count");

            std::cout << "Transitions stored: 3\n";
        }

        {
            edge_video::EventStore store(argv[1]);

            require(
                store.transition_count() == 3,
                "Rows were not retained after reopening");

            std::cout << "Transitions after reopen: 3\n";

            using Result = edge_video::AlertUpdateResult;

            const auto update = [&](const std::string& target) {
                return store.update_alert_status(
                    event.source_id,
                    event.run_id,
                    event.zone_id,
                    event.event_id,
                    target);
            };

            const auto read_alert = [&]() {
                const auto rows = store.list_alerts(
                    event.source_id, event.run_id, event.zone_id);

                require(rows.size() == 1, "Expected one alert");
                return rows.front();
            };

            require(
                read_alert().status == "new",
                "Expected a new alert");

            require(
                update("closed") == Result::Conflict,
                "Closing a new alert must conflict");
            require(
                read_alert().status == "new",
                "Conflict changed the alert");

            require(
                store.update_alert_status(
                    event.source_id,
                    event.run_id,
                    event.zone_id,
                    999999,
                    "acknowledged") == Result::NotFound,
                "Missing alert was not reported");

            require(
                update("acknowledged") == Result::Updated,
                "Acknowledgement failed");
            const auto acknowledged = read_alert();

            require(
                update("acknowledged") == Result::Unchanged,
                "Repeated acknowledgement was not unchanged");
            const auto repeated = read_alert();

            require(
                acknowledged.status == "acknowledged" &&
                repeated.updated_utc_ms == acknowledged.updated_utc_ms,
                "Repeated acknowledgement changed the timestamp");

            require(
                update("closed") == Result::Updated,
                "Closing an acknowledged alert failed");
            const auto closed = read_alert();

            require(
                closed.status == "closed" &&
                closed.created_utc_ms == acknowledged.created_utc_ms &&
                closed.updated_utc_ms >= acknowledged.updated_utc_ms,
                "Invalid closed alert values");

            require(
                update("closed") == Result::Unchanged,
                "Repeated close was not unchanged");
            require(
                read_alert().updated_utc_ms == closed.updated_utc_ms,
                "Repeated close changed the timestamp");

            require(
                update("acknowledged") == Result::Conflict,
                "Closed alert must reject acknowledgement");
            require(
                read_alert().status == "closed",
                "Conflict changed the closed alert");
            require(
                store.transition_count() == 3,
                "Alert updates changed event transitions");

            std::cout << "Alert state and retry checks passed\n";
        }

        std::cout << "Event store write checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
