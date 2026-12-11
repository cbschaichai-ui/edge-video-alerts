/*
 * 公共类型与接口：events/zone_event_manager
 * 组合区域几何和单轨迹状态器，管理一个来源、运行、区域内的全部活动事件及事件编号。
 * 只借用 CPU 帧元数据和可见轨迹，拥有配置及活动状态；输出独立的观测和事件记录，不持有像素。
 * 事件数据类型来自 zone_event_record，进入记录带检测框，其他转换沿用事件身份。
 * 处理器负责抓拍和日志，本模块负责媒体时间检查及正常流结束收尾（EOF 或主动停止）。
 */

#pragma once

#include "edge_video/core/detection_result.hpp"
#include "edge_video/events/zone.hpp"
#include "edge_video/events/zone_event_record.hpp"
#include "edge_video/events/zone_presence.hpp"
#include "edge_video/tracking/track.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace edge_video {

struct ZoneTrackObservation {
    std::uint64_t track_id = 0;
    ZoneObservation observation = ZoneObservation::Outside;
};

struct ZoneUpdateResult {
    std::vector<ZoneTrackObservation> observations;
    std::vector<ZoneEventRecord> events;
};

class ZoneEventManager {
public:
    ZoneEventManager(
        const std::string& source_id,
        const std::string& run_id,
        const ConvexZone& zone,
        const ZoneRuleConfig& rules);

    ZoneUpdateResult update(
        const DetectionResult& frame_result,
        const std::vector<Track>& visible_tracks);

    std::vector<ZoneEventRecord> finish();

    std::uint64_t events_started() const;
    std::uint64_t transitions_total() const;
    std::size_t active_count() const;

private:
    struct ActiveEvent {
        explicit ActiveEvent(const ZoneRuleConfig& rules)
            : presence(rules)
        {
        }

        ZonePresence presence;
        std::uint64_t event_id = 0;
    };

    std::string source_id_;
    std::string run_id_;

    ConvexZone zone_;
    ZoneRuleConfig rules_;

    std::map<std::uint64_t, ActiveEvent> active_events_;

    std::uint64_t next_event_id_ = 1;
    std::uint64_t transition_count_ = 0;
    std::uint64_t last_sequence_ = 0;

    std::optional<double> last_media_seconds_;
    bool finished_ = false;
};

} // namespace edge_video
