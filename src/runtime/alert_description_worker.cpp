/*
 * 程序入口：runtime/alert_description_worker
 * 从两路告警库领取任务，按完整事件身份读取入区抓拍，串行调用视觉模型。
 * worker 管理进程锁、CPU 侧证据校验、模型日志及队列状态。
 * llama-mtmd-cli 子进程管理图像编码和推理资源，结束后由 worker 回收。
 */
#include "edge_video/recording/snapshot_reader.hpp"
#include "edge_video/runtime/stop_request.hpp"
#include "edge_video/storage/alert_description_queue.hpp"
#include "edge_video/storage/event_store.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

#include <fcntl.h>
#include <spawn.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace {

using edge_video::AlertDescriptionJob;
using edge_video::AlertDescriptionStatus;
using edge_video::StopRequest;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

constexpr auto llama = "build/jetson-vlm-b12242/out/bin/llama-mtmd-cli";
constexpr auto model = "models/source/qwen3-vl-2b-instruct-gguf/"
                       "Qwen3VL-2B-Instruct-Q4_K_M.gguf";
constexpr auto projector = "models/source/qwen3-vl-2b-instruct-gguf/"
                           "mmproj-Qwen3VL-2B-Instruct-Q8_0.gguf";
constexpr auto prompt = "请用一句中文描述红框中人物清楚可见的衣着。"
                        "看不清的细节请说看不清。";
constexpr auto model_timeout = 60s;

struct DescriptionResult {
    AlertDescriptionStatus status;
    std::string text;
};

void check_system(int error, const char* operation)
{
    if (error != 0) {
        throw std::system_error(error, std::generic_category(), operation);
    }
}

class WorkerLock {
public:
    explicit WorkerLock(const fs::path& path)
    {
        fd_ = open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (fd_ < 0) {
            check_system(errno, "Open description worker lock");
        }
        if (flock(fd_, LOCK_EX | LOCK_NB) != 0) {
            const int error = errno;
            close(fd_);
            check_system(error, "Acquire description worker lock");
        }
    }

    ~WorkerLock() { close(fd_); }
    WorkerLock(const WorkerLock&) = delete;
    WorkerLock& operator=(const WorkerLock&) = delete;

private:
    int fd_;
};

class ModelFileActions {
public:
    explicit ModelFileActions(const fs::path& log_directory)
    {
        check_system(posix_spawn_file_actions_init(&actions_), "Initialize model file actions");
        try {
            add_open(STDIN_FILENO, "/dev/null", O_RDONLY);
            constexpr int log_flags = O_WRONLY | O_CREAT | O_TRUNC;
            add_open(STDOUT_FILENO, log_directory / "model.stdout.log", log_flags);
            add_open(STDERR_FILENO, log_directory / "model.stderr.log", log_flags);
        } catch (...) {
            posix_spawn_file_actions_destroy(&actions_);
            throw;
        }
    }

    ~ModelFileActions() { posix_spawn_file_actions_destroy(&actions_); }
    ModelFileActions(const ModelFileActions&) = delete;
    ModelFileActions& operator=(const ModelFileActions&) = delete;

    const posix_spawn_file_actions_t* get() const noexcept { return &actions_; }

private:
    void add_open(int fd, const fs::path& path, int flags)
    {
        check_system(posix_spawn_file_actions_addopen(
            &actions_, fd, path.c_str(), flags, 0600), "Redirect model file");
    }

    posix_spawn_file_actions_t actions_;
};

fs::path snapshot_for_job(const fs::path& database, const AlertDescriptionJob& job)
{
    const edge_video::EventStore store(database, edge_video::EventStoreMode::ReadOnly);
    const auto rows = store.find_event(job.source_id, job.run_id, job.zone_id, job.event_id);
    const auto entered = std::find_if(rows.begin(), rows.end(), [](const auto& row) {
        return row.transition == "entered";
    });
    if (entered == rows.end() || entered->snapshot_path.empty()) {
        throw std::runtime_error("Enter snapshot is not recorded");
    }
    const auto path = fs::absolute(entered->snapshot_path);
    if (!edge_video::read_snapshot_png(database.parent_path() / "events", path)) {
        throw std::runtime_error("Enter snapshot is missing");
    }
    return path;
}

std::string read_description(const fs::path& file)
{
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    if (!input) {
        throw std::runtime_error("Open model output failed");
    }
    const std::streamoff size = input.tellg();
    constexpr std::streamoff max_output_bytes = 64 * 1024;
    if (size <= 0 || size > max_output_bytes) {
        throw std::runtime_error("Invalid model output size");
    }
    std::string text(static_cast<std::size_t>(size), '\0');
    input.seekg(0);
    input.read(text.data(), size);
    if (!input) {
        throw std::runtime_error("Read model output failed");
    }
    constexpr auto whitespace = " \t\r\n";
    const auto first = text.find_first_not_of(whitespace);
    if (first == std::string::npos) {
        throw std::runtime_error("Model did not return a description");
    }
    return text.substr(first, text.find_last_not_of(whitespace) - first + 1);
}

pid_t start_model(const fs::path& snapshot, const fs::path& log_directory)
{
    std::array<std::string, 13> arguments{
        llama, "-m", model, "--mmproj", projector, "--image", snapshot.string(),
        "-c", "4096", "-n", "128", "-p", prompt
    };
    std::array<char*, arguments.size() + 1> argv{};
    for (std::size_t index = 0; index < arguments.size(); ++index) {
        argv[index] = arguments[index].data();
    }
    const ModelFileActions file_actions(log_directory);
    pid_t child = 0;
    check_system(posix_spawn(&child, llama, file_actions.get(), nullptr, argv.data(), environ),
                 "Start vision model");
    return child;
}

void terminate_and_reap(pid_t child)
{
    if (kill(child, SIGKILL) != 0 && errno != ESRCH) {
        check_system(errno, "Stop vision model");
    }
    while (waitpid(child, nullptr, 0) < 0) {
        if (errno != EINTR) {
            check_system(errno, "Reap stopped vision model");
        }
    }
}

DescriptionResult describe(const fs::path& snapshot, const fs::path& log_directory,
                           const StopRequest& stop)
{
    if (stop.signal_number() != 0) {
        return {AlertDescriptionStatus::Failed, "Worker interrupted"};
    }
    const auto started = std::chrono::steady_clock::now();
    const auto deadline = started + model_timeout;
    const auto child = start_model(snapshot, log_directory);
    for (;;) {
        int status = 0;
        const auto waited = waitpid(child, &status, WNOHANG);
        if (waited < 0 && errno != EINTR) {
            check_system(errno, "Wait for vision model");
        }

        const bool stopping = stop.signal_number() != 0;
        if (waited == child) {
            if (stopping) {
                return {AlertDescriptionStatus::Failed, "Worker interrupted"};
            }
            if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
                const std::chrono::duration<double> elapsed =
                    std::chrono::steady_clock::now() - started;
                std::cout << "Model time: " << elapsed.count() << " s\n";
                return {AlertDescriptionStatus::Done,
                        read_description(log_directory / "model.stdout.log")};
            }
            return {AlertDescriptionStatus::Failed,
                    WIFEXITED(status)
                        ? "Model exit code " + std::to_string(WEXITSTATUS(status))
                        : "Model terminated by signal " + std::to_string(WTERMSIG(status))};
        }
        if (stopping || std::chrono::steady_clock::now() >= deadline) {
            terminate_and_reap(child);
            if (stopping) {
                return {AlertDescriptionStatus::Failed, "Worker interrupted"};
            }
            return {AlertDescriptionStatus::TimedOut, "Model exceeded 60 seconds"};
        }
        std::this_thread::sleep_for(100ms);
    }
}

DescriptionResult run_job(const AlertDescriptionJob& job, const fs::path& database,
                          const StopRequest& stop)
{
    try {
        const auto snapshot = snapshot_for_job(database, job);
        std::string directory = "runtime/logs/vlm_alert.XXXXXX";
        if (mkdtemp(directory.data()) == nullptr) {
            check_system(errno, "Create model log directory");
        }
        std::cout << job.camera << '/' << job.event_id << " logs: " << directory << std::endl;
        return describe(snapshot, directory, stop);
    } catch (const std::exception& error) {
        return {AlertDescriptionStatus::Failed, error.what()};
    }
}

int run_worker(const fs::path& csi, const fs::path& usb, bool once)
{
    for (const auto* file : {llama, model, projector}) {
        if (!fs::is_regular_file(file)) {
            throw std::runtime_error(std::string("Missing model component: ") + file);
        }
    }
    if (access(llama, X_OK) != 0) {
        check_system(errno, "Check vision model executable");
    }

    const fs::path directory = "runtime/database";
    fs::create_directories(directory);
    fs::create_directories("runtime/logs");
    const WorkerLock lock(directory / "alert_description_worker.lock");
    const StopRequest stop;
    const auto queue_path = directory / ("vlm_" + csi.parent_path().filename().string() +
        "__" + usb.parent_path().filename().string() + ".sqlite");
    edge_video::AlertDescriptionQueue queue(queue_path, csi, usb);
    std::cout << "Queue database: " << queue_path.string() << std::endl;

    while (stop.signal_number() == 0) {
        if (!queue.refill()) {
            std::cerr << "Alert database busy; refill deferred\n";
            if (once) {
                return 1;
            }
        }
        if (stop.signal_number() != 0) {
            break;
        }
        if (const auto job = queue.start_next()) {
            const auto result = run_job(*job, job->camera == "csi" ? csi : usb, stop);
            queue.finish(job->id, result.status, result.text);
            std::cout << job->camera << '/' << job->event_id << ' '
                      << edge_video::alert_description_status_text(result.status)
                      << ": " << result.text << std::endl;
            if (once && stop.signal_number() == 0) {
                return result.status == AlertDescriptionStatus::Done ? 0 : 1;
            }
        } else if (once) {
            std::cout << "No pending alert description jobs\n";
            return 0;
        } else {
            std::this_thread::sleep_for(1s);
        }
    }
    return 128 + stop.signal_number();
}

} // namespace

int main(int argc, char* argv[])
{
    if (argc < 3 || argc > 4 || (argc == 4 && std::string_view(argv[3]) != "--once")) {
        std::cerr << "Usage: " << argv[0] << " <csi-events.sqlite> <usb-events.sqlite> [--once]\n";
        return 2;
    }
    try {
        const auto csi = fs::canonical(argv[1]);
        const auto usb = fs::canonical(argv[2]);
        if (csi == usb) {
            throw std::invalid_argument("CSI and USB must use different alert databases");
        }
        return run_worker(csi, usb, argc == 4);
    } catch (const std::exception& error) {
        std::cerr << "Alert description worker: " << error.what() << '\n';
        return 1;
    }
}
