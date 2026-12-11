/*
 * 公共类型与接口：inference/trt_logger
 * 适配 TensorRT ILogger 回调，将警告及更严重的运行库消息写入标准错误。
 * 不拥有 TensorRT runtime/engine；使用它的 TrtRunner 保证日志对象在这些资源使用期间存活。
 * 回调为 noexcept，不向 TensorRT 抛出 C++ 异常；不负责业务事件日志。
 */

#pragma once

#include <NvInferRuntime.h>

namespace edge_video {

class TrtLogger : public nvinfer1::ILogger {
public:
    void log(Severity severity, const char* message) noexcept override;
};

} // namespace edge_video