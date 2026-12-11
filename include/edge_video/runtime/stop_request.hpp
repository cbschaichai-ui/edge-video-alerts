/*
 * 模块接口：runtime/stop_request
 * 为单个主程序注册进程级 SIGINT/SIGTERM 处理，在 CPU 上保存停止请求。
 * main 在帧边界查询；本对象拥有信号注册的生命周期，析构恢复原处理方式。
 * 不操作帧、GPU、数据库或日志，不负责中断阻塞调用；一个进程只创建一个实例。
 */
#pragma once

#include <signal.h>

namespace edge_video {

class StopRequest {
public:
    StopRequest();
    ~StopRequest();

    StopRequest(const StopRequest&) = delete;
    StopRequest& operator=(const StopRequest&) = delete;

    int signal_number() const noexcept;

private:
    struct sigaction previous_int_ {};
    struct sigaction previous_term_ {};
};

} // namespace edge_video
