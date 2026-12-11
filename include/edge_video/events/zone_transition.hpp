/*
 * 公共类型：events/zone_transition
 * 定义区域事件转换，供状态器、事件记录和存储共同使用。
 * StreamEnded 表示分析流结束，包括 EOF 或主动停止；具体原因由运行日志记录。
 * 仅描述业务枚举，不依赖状态管理器、图像、跟踪或数据库资源。
 */

#pragma once

namespace edge_video {

enum class ZoneTransition {
    Entered,
    DwellReached,
    Left,
    Lost,
    StreamEnded
};

} // namespace edge_video
