/*
 * 模块实现：inference/trt_logger
 * 适配 TensorRT ILogger 回调，将警告及更严重的运行库消息写入标准错误。
 * 不拥有 TensorRT runtime/engine；使用它的 TrtRunner 保证日志对象在这些资源使用期间存活。
 * 回调为 noexcept，不向 TensorRT 抛出 C++ 异常；不负责业务事件日志。
 */

#include "edge_video/inference/trt_logger.hpp"

#include <cstdio>

namespace edge_video {

void TrtLogger::log(Severity severity, const char* message) noexcept
{
    if (severity <= Severity::kWARNING) {
        std::fprintf(stderr, "[TensorRT] %s\n", message);
    }
}

} // namespace edge_video