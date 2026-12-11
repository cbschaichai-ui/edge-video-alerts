/*
 * 模块实现：api/clip_routes
 * 用完整告警身份定位当前运行的录像文件，支持浏览器按范围读取。
 * 回调持有请求独立的文件流，访问范围限制在数据库旁的 clips 目录。
 */
#include "route_support.hpp"
#include "edge_video/storage/event_store.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <memory>
#include <stdexcept>

namespace edge_video::api_detail {

void register_clip_route(
    httplib::Server& server,
    const std::filesystem::path& database_path,
    const std::string& route_prefix)
{
    const auto root = database_path.parent_path() / "clips";
    server.Get(
        route_prefix + "/events/([^/]+)/clip",
        with_request_errors(
            "Clip request failed: ",
            [database_path, root](const httplib::Request& request, httplib::Response& response) {
                const auto event_id = read_event_id(request.matches[1].str());
                const auto identity = read_event_identity(request, false);
                EventStore store(database_path, EventStoreMode::ReadOnly);
                const auto transitions = store.find_event(
                    identity.source_id, identity.run_id, identity.zone_id, event_id);
                const auto alerted = std::any_of(transitions.begin(), transitions.end(),
                    [](const auto& row) { return row.transition == "dwell_reached"; });
                if (!alerted || !std::filesystem::is_directory(root)) {
                    send_json(response, 404, {{"error", "clip_not_found"}});
                    return;
                }
                if (std::filesystem::is_symlink(root)) {
                    throw std::runtime_error("Invalid clip directory");
                }

                const auto stem = "event_" + std::to_string(event_id);
                auto path = root / (stem + ".mp4");
                const char* mime = "video/mp4";
                if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path))) {
                    path = root / (stem + ".webm");
                    mime = "video/webm";
                }
                if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path))) {
                    response.set_header("Cache-Control", "no-store");
                    if (std::filesystem::exists(root / (stem + ".failed"))) {
                        send_json(response, 422, {{"error", "clip_failed"}});
                    } else {
                        send_json(response, 202, {{"status", "clip_pending"}});
                    }
                    return;
                }

                auto input = std::make_shared<std::ifstream>(path, std::ios::binary | std::ios::ate);
                const auto size = input->tellg();
                if (size <= 0) {
                    throw std::runtime_error("Cannot open clip");
                }
                response.set_header("X-Content-Type-Options", "nosniff");
                if (std::filesystem::exists(root / (stem + ".partial"))) {
                    response.set_header("X-Event-Clip-Partial", "1");
                }
                response.set_content_provider(static_cast<std::size_t>(size), mime,
                    [input](std::size_t offset, std::size_t length, httplib::DataSink& sink) {
                        std::array<char, 64 * 1024> buffer;
                        const auto count = std::min(length, buffer.size());
                        input->seekg(static_cast<std::streamoff>(offset));
                        input->read(buffer.data(), static_cast<std::streamsize>(count));
                        return *input && sink.write(buffer.data(), count);
                    });
            }));
}

} // namespace edge_video::api_detail
