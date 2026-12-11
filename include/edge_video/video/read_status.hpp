/*
 * 公共类型与接口：video/read_status
 * 定义读取器对外报告的结果：取得帧、确认流结束或暂未取得帧。
 * 这是不拥有资源的公共枚举；调用方按状态控制循环，已知读取错误仍通过异常报告。
 * 非阻塞 V4L2 和等待 CSI 样本时可返回 NoFrame；调用方可以稍后再取。
 */

#pragma once

namespace edge_video {

enum class ReadStatus {
    FrameReady,
    EndOfStream,
    NoFrame
};

} // namespace edge_video
