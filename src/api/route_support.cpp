/*
 * 模块实现：api/route_support
 * 统一查询身份、数量和编号的检查，以及既有 JSON 错误响应。
 * 包装器按值持有回调与日志标签，请求数据仅在调用期间借用。
 * invalid_argument 返回400，其余标准异常记录日志并返回500。
 */

#include "route_support.hpp"

#include <charconv>
#include <exception>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace edge_video::api_detail {

void send_json(
    httplib::Response& response,
    int status,
    const nlohmann::json& body)
{
    const std::string content = body.dump();

    response.status = status;
    response.set_content(
        content,
        "application/json; charset=utf-8");
}

namespace {

std::string required_parameter(
    const httplib::Request& request,
    const char* name)
{
    if (request.get_param_value_count(name) != 1) {
        throw std::invalid_argument(
            std::string("Expected exactly one parameter: ") + name);
    }

    const std::string value = request.get_param_value(name);

    if (value.empty() ||
        value.size() > 256 ||
        value.find('\0') != std::string::npos) {
        throw std::invalid_argument(
            std::string("Invalid parameter: ") + name);
    }

    return value;
}

} // namespace

std::uint32_t read_limit(const httplib::Request& request)
{
    if (!request.has_param("limit")) {
        return 10;
    }

    const std::string text = required_parameter(request, "limit");
    std::uint32_t limit = 0;

    const auto parsed = std::from_chars(
        text.data(), text.data() + text.size(), limit);

    if (parsed.ec != std::errc{} ||
        parsed.ptr != text.data() + text.size() ||
        limit == 0 || limit > 100) {
        throw std::invalid_argument(
            "Limit must be an integer between 1 and 100");
    }

    return limit;
}

std::uint64_t read_event_id(const std::string& text)
{
    std::uint64_t event_id = 0;

    const auto parsed = std::from_chars(
        text.data(), text.data() + text.size(), event_id);

    const auto maximum = static_cast<std::uint64_t>(
        std::numeric_limits<std::int64_t>::max());

    if (parsed.ec != std::errc{} ||
        parsed.ptr != text.data() + text.size() ||
        event_id == 0 || event_id > maximum) {
        throw std::invalid_argument(
            "Event ID must be a positive SQLite integer");
    }

    return event_id;
}

EventQueryIdentity read_event_identity(
    const httplib::Request& request,
    bool allow_limit)
{
    for (const auto& parameter : request.params) {
        if (parameter.first != "source_id" &&
            parameter.first != "run_id" &&
            parameter.first != "zone_id" &&
            !(allow_limit && parameter.first == "limit")) {
            throw std::invalid_argument("Unsupported query parameter");
        }
    }

    return {
        required_parameter(request, "source_id"),
        required_parameter(request, "run_id"),
        required_parameter(request, "zone_id")
    };
}

httplib::Server::Handler with_request_errors(
    std::string failure_label,
    httplib::Server::Handler handler)
{
    return [failure_label = std::move(failure_label),
            handler = std::move(handler)](
               const httplib::Request& request,
               httplib::Response& response) {
        try {
            handler(request, response);
        } catch (const std::invalid_argument& error) {
            send_json(
                response,
                400,
                {
                    {"error", "invalid_argument"},
                    {"message", error.what()}
                });
        } catch (const std::exception& error) {
            std::cerr << failure_label << error.what() << '\n';
            send_json(response, 500, {{"error", "internal_error"}});
        }
    };
}

} // namespace edge_video::api_detail
