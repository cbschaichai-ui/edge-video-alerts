/*
 * 公共接口：storage/alert_description_queue
 * 从已提交的 CSI、USB 告警填充有界队列，供单个描述 worker 串行领取。
 * 对象拥有独立的 SQLite 队列连接，只读接入两路告警库。
 * 返回拥有自身数据的 CPU 任务身份，抓拍读取和推理由 worker 负责。
 * HTTP 服务可用独立的请求级只读连接按完整告警身份读取描述。
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

struct sqlite3;

namespace edge_video {

struct AlertDescriptionJob {
    std::int64_t id;
    std::string camera;
    std::string source_id;
    std::string run_id;
    std::string zone_id;
    std::uint64_t event_id;
};

enum class AlertDescriptionStatus {
    Done,
    TimedOut,
    Failed,
};

const char* alert_description_status_text(AlertDescriptionStatus status) noexcept;

struct AlertDescriptionResult {
    std::string status;
    std::optional<std::string> description;
};

std::optional<AlertDescriptionResult> find_alert_description(
    const std::filesystem::path& queue_path,
    const std::string& camera,
    const std::string& source_id,
    const std::string& run_id,
    const std::string& zone_id,
    std::int64_t event_id);

class AlertDescriptionQueue {
public:
    // 单个 worker 独占队列。上次中断后遗留的 running 任务在打开时标为 failed。
    AlertDescriptionQueue(const std::filesystem::path& queue_path,
                          const std::filesystem::path& csi_database,
                          const std::filesystem::path& usb_database);

    // 两个告警库有短期锁竞争时返回 false，下一轮可再次补充。
    bool refill();
    std::optional<AlertDescriptionJob> start_next();

    // Done 保存描述文本。TimedOut 和 Failed 保存原因。
    void finish(std::int64_t id, AlertDescriptionStatus status,
                const std::string& message);

private:
    struct ConnectionCloser {
        void operator()(sqlite3* connection) const noexcept;
    };

    std::unique_ptr<sqlite3, ConnectionCloser> database_;
};

} // namespace edge_video
