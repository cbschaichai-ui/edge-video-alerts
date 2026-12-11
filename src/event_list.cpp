/*
 * 程序入口：event_list
 * 只读查询指定来源、运行和区域中的事件摘要，按事件编号降序输出。
 * 默认返回10个事件，允许1至100；不运行视频、不写入数据库。
 * 时间范围表示已保存记录的范围，不直接代表停留时长或结束状态。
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
    if (argc != 5 && argc != 6) {
        std::cerr << "Usage: " << argv[0]
                  << " <database_path> <source_id> <run_id>"
                  << " <zone_id> [limit]\n";
        return 2;
    }

    std::uint32_t limit = 10;

    if (argc == 6) {
        const std::string limit_text = argv[5];

        const auto parsed = std::from_chars(
            limit_text.data(),
            limit_text.data() + limit_text.size(),
            limit);

        if (parsed.ec != std::errc{} ||
            parsed.ptr != limit_text.data() + limit_text.size() ||
            limit == 0 || limit > 100) {
            std::cerr << "Limit must be an integer between 1 and 100\n";
            return 2;
        }
    }

    try {
        edge_video::EventStore store(
            argv[1], edge_video::EventStoreMode::ReadOnly);

        const auto rows = store.list_events(
            argv[2], argv[3], argv[4], limit);

        std::cout << "Event list: source=" << argv[2]
                  << ", run=" << argv[3]
                  << ", zone=" << argv[4]
                  << ", limit=" << limit << '\n';

        std::cout << "Returned events: " << rows.size() << '\n';
        std::cout << std::fixed << std::setprecision(3);

        for (const auto& row : rows) {
            std::cout << "event_id=" << row.event_id
                      << ", transitions=" << row.transition_count
                      << ", first_record_seconds="
                      << row.first_record_seconds
                      << ", last_record_seconds="
                      << row.last_record_seconds
                      << '\n';
        }

        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
