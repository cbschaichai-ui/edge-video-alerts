/*
 * 模块实现：runtime/stop_request
 * Linux sigaction 处理函数只向无锁原子变量写入信号编号，主循环读取并收尾。
 * 原子变量避免信号落在第三方工作线程时与主线程发生数据竞争。
 * 注册失败时恢复已修改的处理方式；析构恢复注册，不执行业务资源释放。
 */
#include "edge_video/runtime/stop_request.hpp"

#include <atomic>
#include <cerrno>
#include <system_error>

namespace edge_video {
namespace {

static_assert(std::atomic<int>::is_always_lock_free,
              "Signal handling requires a lock-free atomic int");
std::atomic<int> requested_signal{0};

extern "C" void record_stop_signal(int signal_number)
{
    requested_signal.store(signal_number, std::memory_order_relaxed);
}

} // namespace

StopRequest::StopRequest()
{
    requested_signal.store(0, std::memory_order_relaxed);
    struct sigaction action {};
    action.sa_handler = record_stop_signal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;

    if (sigaction(SIGINT, &action, &previous_int_) != 0) {
        throw std::system_error(errno, std::generic_category(), "Register SIGINT");
    }
    if (sigaction(SIGTERM, &action, &previous_term_) != 0) {
        const int error = errno;
        sigaction(SIGINT, &previous_int_, nullptr);
        throw std::system_error(error, std::generic_category(), "Register SIGTERM");
    }
}

StopRequest::~StopRequest()
{
    sigaction(SIGTERM, &previous_term_, nullptr);
    sigaction(SIGINT, &previous_int_, nullptr);
}

int StopRequest::signal_number() const noexcept
{
    return requested_signal.load(std::memory_order_relaxed);
}

} // namespace edge_video
