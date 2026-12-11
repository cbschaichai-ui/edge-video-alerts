/*
 * 模块实现：api/alert_routes
 * 按路由前缀为当前数据库注册告警查询范围、告警列表及人工确认/关闭接口。
 * 复用公共参数检查和异常响应；查询范围来自当前数据库已有告警。
 * GET使用局部只读连接，POST使用局部已有库写连接，不初始化数据库。
 * 状态事务由EventStore执行，成功/重复返回200，不存在404，冲突409。
 * 回调按值保存路径，数据位于CPU，不运行视频或GPU推理。
 */

#include <stdexcept>

#include "route_support.hpp"
#include "edge_video/storage/event_store.hpp"

namespace edge_video::api_detail {

void register_alert_routes(
    httplib::Server& server,
    const std::filesystem::path& database_path,
    const std::string& route_prefix)
{
    server.Get(
        route_prefix + "/alert-scopes",
        with_request_errors(
            "Alert scopes request failed: ",
            [database_path](
                const httplib::Request& request,
                httplib::Response& response) {
                if (!request.params.empty()) {
                    throw std::invalid_argument(
                        "Alert scopes query does not accept parameters");
                }

                EventStore store(
                    database_path, EventStoreMode::ReadOnly);

                const auto rows = store.list_alert_scopes();

                nlohmann::json scopes = nlohmann::json::array();

                for (const auto& row : rows) {
                    scopes.push_back({
                        {"source_id", row.source_id},
                        {"run_id", row.run_id},
                        {"zone_id", row.zone_id}
                    });
                }

                send_json(
                    response,
                    200,
                    {
                        {"returned", rows.size()},
                        {"scopes", scopes}
                    });
            }));

    server.Get(
        route_prefix + "/alerts",
        with_request_errors(
            "Alert list request failed: ",
            [database_path](
                const httplib::Request& request,
                httplib::Response& response) {
                const auto [source_id, run_id, zone_id] =
                    read_event_identity(request, true);
                const std::uint32_t limit = read_limit(request);

                EventStore store(
                    database_path, EventStoreMode::ReadOnly);

                const auto rows = store.list_alerts(
                    source_id, run_id, zone_id, limit);

                nlohmann::json alerts = nlohmann::json::array();

                for (const auto& row : rows) {
                    alerts.push_back({
                        {"event_id", row.event_id},
                        {"status", row.status},
                        {"created_utc_ms", row.created_utc_ms},
                        {"updated_utc_ms", row.updated_utc_ms}
                    });
                }

                send_json(
                    response,
                    200,
                    {
                        {"source_id", source_id},
                        {"run_id", run_id},
                        {"zone_id", zone_id},
                        {"limit", limit},
                        {"returned", rows.size()},
                        {"alerts", alerts}
                    });
            }));

    server.Post(
        route_prefix + "/alerts/([^/]+)/(acknowledge|close)",
        with_request_errors(
            "Alert update request failed: ",
            [database_path](
                const httplib::Request& request,
                httplib::Response& response) {
                if (request.matches.size() != 3) {
                    throw std::logic_error(
                        "Unexpected alert update route match");
                }

                const std::uint64_t event_id =
                    read_event_id(request.matches[1].str());

                const std::string action =
                    request.matches[2].str();

                const auto [source_id, run_id, zone_id] =
                    read_event_identity(request, false);

                if (!request.body.empty()) {
                    throw std::invalid_argument(
                        "Alert action requires an empty request body");
                }

                const std::string target_status =
                    action == "acknowledge"
                        ? "acknowledged"
                        : "closed";

                EventStore store(
                    database_path,
                    EventStoreMode::ReadWriteExisting);

                const auto result = store.update_alert_status(
                    source_id, run_id, zone_id,
                    event_id, target_status);

                if (result == AlertUpdateResult::NotFound) {
                    send_json(
                        response,
                        404,
                        {{"error", "alert_not_found"}});
                    return;
                }

                if (result == AlertUpdateResult::Conflict) {
                    send_json(
                        response,
                        409,
                        {{"error", "alert_state_conflict"}});
                    return;
                }

                if (result != AlertUpdateResult::Updated &&
                    result != AlertUpdateResult::Unchanged) {
                    throw std::logic_error(
                        "Unexpected alert update result");
                }

                send_json(
                    response,
                    200,
                    {
                        {"source_id", source_id},
                        {"run_id", run_id},
                        {"zone_id", zone_id},
                        {"event_id", event_id},
                        {"status", target_status},
                        {"result",
                         result == AlertUpdateResult::Updated
                             ? "updated"
                             : "unchanged"}
                    });
            }));
}

} // namespace edge_video::api_detail
