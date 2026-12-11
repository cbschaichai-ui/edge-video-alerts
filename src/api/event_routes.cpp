/*
 * 模块实现：api/event_routes
 * 按路由前缀注册健康检查和事件查询，委托内部模块注册同路抓拍、录像和告警接口。
 * 单条描述查询按摄像头和事件身份读取后台队列，返回 CPU 上的状态和文本。
 * 参数检查和错误响应复用route_support，连接由各请求局部持有。
 * 路径在启动时确定并按值捕获；本文件不执行视频或GPU推理。
 */
#include "edge_video/api/event_routes.hpp"
#include "edge_video/storage/alert_description_queue.hpp"
#include "edge_video/storage/event_store.hpp"
#include "route_support.hpp"

#include <stdexcept>

namespace edge_video {

using api_detail::read_event_id;
using api_detail::read_limit;
using api_detail::send_json;

void register_event_routes(
    httplib::Server& server,
    const std::filesystem::path& database_path,
    const std::string& route_prefix)
{
    if (database_path.empty()) {
        throw std::invalid_argument("Database path must not be empty");
    }

    const auto absolute_path =
        std::filesystem::absolute(database_path);

    const auto snapshot_root =
        absolute_path.parent_path() / "events";

    const auto working_directory =
        std::filesystem::current_path();

    // 启动前检查数据库及查询表是否可用，检查完成后关闭此连接。
    {
        EventStore validation_store(
            absolute_path, EventStoreMode::ReadOnly);

        validation_store.transition_count();
    }

    server.Get(
        route_prefix + "/health",
        [](const httplib::Request&, httplib::Response& response) {
            send_json(
                response,
                200,
                {
                    {"service", "edge_event_api"},
                    {"status", "ok"}
                });
        });

    server.Get(
        route_prefix + "/events",
        api_detail::with_request_errors(
            "Event list request failed: ",
            [absolute_path](
                const httplib::Request& request,
                httplib::Response& response) {
                const auto [source_id, run_id, zone_id] =
                    api_detail::read_event_identity(request, true);
                const std::uint32_t limit = read_limit(request);

                EventStore store(
                    absolute_path, EventStoreMode::ReadOnly);

                const auto rows = store.list_events(
                    source_id, run_id, zone_id, limit);

                nlohmann::json events = nlohmann::json::array();

                for (const auto& row : rows) {
                    events.push_back({
                        {"event_id", row.event_id},
                        {"transitions", row.transition_count},
                        {"first_record_seconds",
                         row.first_record_seconds},
                        {"last_record_seconds",
                         row.last_record_seconds}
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
                        {"events", events}
                    });
            }));

    server.Get(
        route_prefix + "/events/([^/]+)",
        api_detail::with_request_errors(
            "Event detail request failed: ",
            [absolute_path](
                const httplib::Request& request,
                httplib::Response& response) {
                if (request.matches.size() != 2) {
                    throw std::logic_error(
                        "Unexpected event detail route match");
                }

                const std::uint64_t event_id =
                    read_event_id(request.matches[1].str());

                const auto [source_id, run_id, zone_id] =
                    api_detail::read_event_identity(request, false);

                EventStore store(
                    absolute_path, EventStoreMode::ReadOnly);

                const auto rows = store.find_event(
                    source_id, run_id, zone_id, event_id);

                if (rows.empty()) {
                    send_json(
                        response,
                        404,
                        {{"error", "event_not_found"}});
                    return;
                }

                nlohmann::json transitions =
                    nlohmann::json::array();

                for (const auto& row : rows) {
                    transitions.push_back({
                        {"track_id", row.track_id},
                        {"sequence", row.sequence},
                        {"type", row.transition},
                        {"media_seconds", row.media_seconds},
                        {"snapshot_path", row.snapshot_path}
                    });
                }

                send_json(
                    response,
                    200,
                    {
                        {"source_id", source_id},
                        {"run_id", run_id},
                        {"zone_id", zone_id},
                        {"event_id", event_id},
                        {"returned", rows.size()},
                        {"transitions", transitions}
                    });
            }));

    api_detail::register_snapshot_route(
        server, absolute_path, snapshot_root, working_directory, route_prefix);

    api_detail::register_clip_route(server, absolute_path, route_prefix);
    api_detail::register_alert_routes(server, absolute_path, route_prefix);
}

void register_alert_description_route(
    httplib::Server& server,
    const std::filesystem::path& queue_path,
    const std::string& camera)
{
    const auto absolute_path = std::filesystem::absolute(queue_path);

    server.Get(
        "/cameras/" + camera + "/alerts/([^/]+)/description",
        api_detail::with_request_errors(
            "Alert description request failed: ",
            [absolute_path, camera](
                const httplib::Request& request,
                httplib::Response& response) {
                if (request.matches.size() != 2) {
                    throw std::logic_error("Unexpected description route match");
                }

                const auto event_id = read_event_id(request.matches[1].str());
                const auto [source_id, run_id, zone_id] =
                    api_detail::read_event_identity(request, false);

                const auto result = find_alert_description(
                    absolute_path, camera, source_id, run_id, zone_id,
                    static_cast<std::int64_t>(event_id));

                nlohmann::json body = {
                    {"status", result ? result->status : "not_queued"},
                    {"description", nullptr}
                };
                if (result && result->description) {
                    body["description"] = *result->description;
                }
                response.set_header("Cache-Control", "no-store");
                send_json(response, 200, body);
            }));
}

} // namespace edge_video
