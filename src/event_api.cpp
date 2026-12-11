/*
 * 程序入口：event_api
 * 按启动参数绑定单路或 CSI、USB 两路的运行数据库与预览目录。
 * Server 持有各路的路由，可选将页面目录挂载到 /ui。
 * 双路模式可通过环境变量指定后台描述队列，供告警描述路由只读查询。
 * 采集进程发布预览和录像，HTTP 请求局部拥有数据库连接或媒体数据读取资源。
 * 不启动视频处理或 GPU 推理；当前使用终端中断结束服务。
 */

#include "edge_video/api/event_routes.hpp"

#include <charconv>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>

#include <httplib.h>

namespace {

void register_live_preview(
    httplib::Server& server,
    const std::string& route_pattern,
    const std::filesystem::path& directory)
{
    const auto image_path = directory / "latest.jpg";

    server.Get(route_pattern, [image_path](
        const httplib::Request&, httplib::Response& response) {
        namespace fs = std::filesystem;
        using namespace std::chrono_literals;

        std::error_code error;
        const auto updated = fs::last_write_time(image_path, error);
        if (error || fs::file_time_type::clock::now() - updated > 3s) {
            response.status = 503;
            response.set_content("Camera preview unavailable", "text/plain");
            return;
        }

        response.set_header("Cache-Control", "no-store");
        response.set_chunked_content_provider(
            "multipart/x-mixed-replace; boundary=edgeframe",
            [image_path, previous = fs::file_time_type::min()](
                std::size_t, httplib::DataSink& sink) mutable {
                std::error_code read_error;
                const auto modified = fs::last_write_time(image_path, read_error);

                if (read_error ||
                    fs::file_time_type::clock::now() - modified > 3s) {
                    sink.done();
                    return true;
                }
                if (modified == previous) {
                    std::this_thread::sleep_for(20ms);
                    return true;
                }

                std::ifstream input(image_path, std::ios::binary);
                if (!input) {
                    sink.done();
                    return true;
                }

                const std::string jpeg{
                    std::istreambuf_iterator<char>(input),
                    std::istreambuf_iterator<char>()};
                if (input.bad() || jpeg.empty()) {
                    sink.done();
                    return true;
                }

                const std::string header =
                    "--edgeframe\r\nContent-Type: image/jpeg\r\n"
                    "Content-Length: " + std::to_string(jpeg.size()) + "\r\n\r\n";

                previous = modified;
                return sink.write(header.data(), header.size()) &&
                       sink.write(jpeg.data(), jpeg.size()) &&
                       sink.write("\r\n", 2);
            });
    });
}

} // namespace

int main(int argc, char* argv[])
{
    if (argc != 4 && argc != 5) {
        std::cerr << "Usage: " << argv[0]
                  << " <database_path> <bind_address> <port>"
                  << " [web_root]\n";
        return 2;
    }

    const std::string address = argv[2];
    const std::string port_text = argv[3];
    int port = 0;

    const auto parsed = std::from_chars(
        port_text.data(),
        port_text.data() + port_text.size(),
        port);

    if (address.empty() ||
        parsed.ec != std::errc{} ||
        parsed.ptr != port_text.data() + port_text.size() ||
        port < 1 || port > 65535) {
        std::cerr << "Invalid bind address or port\n";
        return 2;
    }

    try {
        httplib::Server server;

        const char* preview_directory = std::getenv("EDGE_VIDEO_PREVIEW_DIR");
        const char* usb_database = std::getenv("EDGE_VIDEO_USB_EVENT_DB");
        const bool dual_camera = usb_database != nullptr && *usb_database != '\0';

        if (dual_camera) {
            const char* usb_preview = std::getenv("EDGE_VIDEO_USB_PREVIEW_DIR");
            if (preview_directory == nullptr || *preview_directory == '\0' ||
                usb_preview == nullptr || *usb_preview == '\0') {
                throw std::invalid_argument(
                    "Dual camera mode requires both preview directories");
            }

            edge_video::register_event_routes(server, argv[1], "/cameras/csi");
            edge_video::register_event_routes(server, usb_database, "/cameras/usb");
            const char* description_db = std::getenv("EDGE_VIDEO_ALERT_DESCRIPTION_DB");
            if (description_db != nullptr && *description_db != '\0') {
                edge_video::register_alert_description_route(
                    server, description_db, "csi");
                edge_video::register_alert_description_route(
                    server, description_db, "usb");
            }
            register_live_preview(
                server, "/cameras/csi/live\\.mjpg", preview_directory);
            register_live_preview(
                server, "/cameras/usb/live\\.mjpg", usb_preview);
        } else {
            edge_video::register_event_routes(server, argv[1]);
            if (preview_directory != nullptr && *preview_directory != '\0') {
                register_live_preview(server, "/live\\.mjpg", preview_directory);
            }
        }

        server.Get("/cameras", [dual_camera](
            const httplib::Request&, httplib::Response& response) {
            response.set_content(
                dual_camera ? R"({"cameras":["csi","usb"]})" : R"({"cameras":[]})",
                "application/json");
        });

        if (argc == 5) {
            if (!server.set_mount_point("/ui", argv[4])) {
                throw std::runtime_error(
                    "Failed to mount web directory");
            }
        }

        std::cout << "Starting HTTP service at http://"
                  << address << ':' << port << std::endl;

        if (!server.listen(address.c_str(), port)) {
            throw std::runtime_error(
                "HTTP service failed to bind or listen");
        }

        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
