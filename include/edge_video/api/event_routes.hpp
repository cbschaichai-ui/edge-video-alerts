/*
 * 公共接口：api/event_routes
 * 按可选的路由前缀注册某一路的查询、抓拍、录像及告警操作接口。
 * 各路由共用参数检查和错误响应，按请求创建独立数据库连接。
 * 查询使用只读模式，告警操作只读写已有库，不负责数据库初始化。
 * 抓拍和录像分别从数据库同级 events、clips 目录读取。
 * 抓拍描述通过专用路由从 worker 的 SQLite 队列只读获取。
 */

#pragma once

#include <filesystem>
#include <string>

namespace httplib {
class Server;
}

namespace edge_video {

void register_event_routes(
    httplib::Server& server,
    const std::filesystem::path& database_path,
    const std::string& route_prefix = "");

void register_alert_description_route(
    httplib::Server& server,
    const std::filesystem::path& queue_path,
    const std::string& camera);

} // namespace edge_video
