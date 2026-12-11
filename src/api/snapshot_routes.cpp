/*
 * 模块实现：api/snapshot_routes
 * 为指定路由前缀注册进入抓拍接口，查询对应数据库的 entered 记录并读取受限目录内的 PNG。
 * 回调按值保存启动路径，请求局部拥有只读连接、查询结果和 CPU 图片字节。
 * 复用统一参数及错误处理；不写数据库，不改变根目录或相对路径解释规则。
 */

#include "route_support.hpp"
#include "edge_video/storage/event_store.hpp"
#include "edge_video/recording/snapshot_reader.hpp"

#include <stdexcept>

namespace edge_video::api_detail {

void register_snapshot_route(
    httplib::Server& server,
    const std::filesystem::path& absolute_path,
    const std::filesystem::path& snapshot_root,
    const std::filesystem::path& working_directory,
    const std::string& route_prefix)
{
    server.Get(
        route_prefix + "/events/([^/]+)/snapshot",
        api_detail::with_request_errors(
            "Snapshot request failed: ",
            [absolute_path, snapshot_root, working_directory](
                const httplib::Request& request,
                httplib::Response& response) {
                if (request.matches.size() != 2) {
                    throw std::logic_error(
                        "Unexpected snapshot route match");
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

                std::filesystem::path snapshot_path;

                for (const auto& row : rows) {
                    if (row.transition == "entered") {
                        snapshot_path = row.snapshot_path;
                        break;
                    }
                }

                if (snapshot_path.empty()) {
                    send_json(
                        response,
                        404,
                        {{"error", "snapshot_not_found"}});
                    return;
                }

                if (snapshot_path.is_relative()) {
                    snapshot_path =
                        working_directory / snapshot_path;
                }

                const auto content = read_snapshot_png(
                    snapshot_root, snapshot_path);

                if (!content) {
                    send_json(
                        response,
                        404,
                        {{"error", "snapshot_not_found"}});
                    return;
                }

                response.status = 200;
                response.set_header(
                    "X-Content-Type-Options", "nosniff");
                response.set_content(*content, "image/png");
            }));
}

} // namespace edge_video::api_detail
