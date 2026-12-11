/*
 * 公共类型与接口：events/zone_presence
 * 管理一条轨迹的区域停留状态，将观测转成进入、停留达标、离开或丢失。
 * 转换枚举由轻量公共头文件 zone_transition 提供。
 * 拥有该轨迹的 CPU 时间与状态数据；依赖调用方提供严格递增的媒体秒，不使用实际推理速度计时。
 * 不分配业务事件编号、不保存图片；finish 处理正常流结束（EOF 或主动停止），返回 StreamEnded 并禁止后续更新。
 */

#pragma once

#include "edge_video/events/zone_transition.hpp"

#include <optional>
#include <vector>

namespace edge_video {

enum class ZoneObservation {
    Inside,
    Outside,
    Missing
};

struct ZoneRuleConfig {
    double dwell_seconds = 1.0;
    double missing_timeout_seconds = 1.0;
};

class ZonePresence {
public:
    explicit ZonePresence(
        const ZoneRuleConfig& config = ZoneRuleConfig{});

    std::vector<ZoneTransition> update(
        ZoneObservation observation,
        double media_seconds);

    std::vector<ZoneTransition> finish();

    bool active() const;

private:
    void reset_presence();

    ZoneRuleConfig config_;

    bool active_ = false;
    bool dwell_reported_ = false;
    bool finished_ = false;

    double accumulated_inside_seconds_ = 0.0;
    double last_seen_seconds_ = 0.0;

    std::optional<double> last_update_seconds_;
    ZoneObservation last_observation_ = ZoneObservation::Outside;
};

} // namespace edge_video
