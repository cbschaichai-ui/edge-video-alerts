/*
 * 程序入口：event_query
 * 以只读模式打开已有数据库，按完整事件身份输出转换明细。
 * 不创建数据库或表，不运行视频推理，不写测试记录。
 * 数据库错误返回1，参数错误返回2；没有匹配事件时输出0行并返回0。
 */

#include "edge_video/storage/event_store.hpp"

#include <charconv>
#include <cstdint>
#include <exception>
#include <iomanip>
#include <iostream>
#include <string>
#include <system_error>

int main(int argc, char* argv[])
{
    if (argc != 6) {
        std::cerr << "Usage: " << argv[0]
                  << " <database_path> <source_id> <run_id>"
                  << " <zone_id> <event_id>\n";
        return 2;
    }

    const std::string id_text = argv[5];
    std::uint64_t event_id = 0;

    const auto parsed = std::from_chars(
        id_text.data(),
        id_text.data() + id_text.size(),
        event_id);

    if (parsed.ec != std::errc{} ||
        parsed.ptr != id_text.data() + id_text.size() ||
        event_id == 0 ||
        event_id > UINT64_C(9223372036854775807)) {
        std::cerr << "Invalid event ID\n";
        return 2;
    }

    try {
        edge_video::EventStore store(
            argv[1], edge_video::EventStoreMode::ReadOnly);

        const auto rows = store.find_event(
            argv[2], argv[3], argv[4], event_id);

        std::cout << "Event query: source=" << argv[2]
                  << ", run=" << argv[3]
                  << ", zone=" << argv[4]
                  << ", event_id=" << event_id << '\n';

        std::cout << "Database transitions total: "
                  << store.transition_count() << '\n';

        std::cout << "Matched transitions: " << rows.size() << '\n';
        std::cout << std::fixed << std::setprecision(3);

        for (const auto& row : rows) {
            std::cout << "track_id=" << row.track_id
                      << ", sequence=" << row.sequence
                      << ", type=" << row.transition
                      << ", media_seconds=" << row.media_seconds
                      << ", snapshot=" << row.snapshot_path
                      << '\n';
        }

        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}