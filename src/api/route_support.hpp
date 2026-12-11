/*
 * 模块内部接口：api/route_support
 * 复用事件和告警查询的HTTP参数检查、JSON响应和异常映射。
 * 声明支持摄像头路由前缀的抓拍、录像和告警注册函数，不包含业务SQL。
 * 身份结果拥有CPU字符串，包装后的回调拥有处理器和日志标签。
 * 仅供src/api内部使用，不作为项目公共API。
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

#include <httplib.h>
#include <nlohmann/json.hpp>

namespace edge_video::api_detail {

struct EventQueryIdentity {
    std::string source_id;
    std::string run_id;
    std::string zone_id;
};

void send_json(
    httplib::Response& response,
    int status,
    const nlohmann::json& body);

EventQueryIdentity read_event_identity(
    const httplib::Request& request,
    bool allow_limit);

std::uint32_t read_limit(const httplib::Request& request);
std::uint64_t read_event_id(const std::string& text);

httplib::Server::Handler with_request_errors(
    std::string failure_label,
    httplib::Server::Handler handler);

void register_snapshot_route(
    httplib::Server& server,
    const std::filesystem::path& database_path,
    const std::filesystem::path& snapshot_root,
    const std::filesystem::path& working_directory,
    const std::string& route_prefix);

void register_alert_routes(
    httplib::Server& server,
    const std::filesystem::path& database_path,
    const std::string& route_prefix);

void register_clip_route(
    httplib::Server& server,
    const std::filesystem::path& database_path,
    const std::string& route_prefix);

} // namespace edge_video::api_detail
