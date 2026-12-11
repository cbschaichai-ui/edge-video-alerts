/*
 * 模块实现：runtime/run_config
 * 使用已有 OpenCV FileStorage 读取 YAML，在启动解码/推理前校验输入和身份。
 * 配置路径转换为绝对路径；本模块创建独立运行目录，main 拥有日志文件流。
 * events 与数据库同级以兼容 HTTP 证据边界；不修改旧数据库的路径解释方式。
 */
#include "edge_video/runtime/run_config.hpp"

#include <set>
#include <stdexcept>
#include <opencv2/core.hpp>

namespace edge_video {
namespace {

std::string read_string(
    const cv::FileNode& storage, const char* key, bool required)
{
    const auto node = storage[key];
    if (node.empty() && !required) {
        return {};
    }
    if (!node.isString()) {
        throw std::invalid_argument(std::string("Expected string: ") + key);
    }
    const auto value = static_cast<std::string>(node);
    if ((required && value.empty()) || value.find('\0') != std::string::npos) {
        throw std::invalid_argument(std::string("Invalid value: ") + key);
    }
    return value;
}

void validate_run_id(const std::string& id)
{
    if (id.empty() || id.size() > 128 || id == "." || id == ".." ||
        id.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.") !=
            std::string::npos) {
        throw std::invalid_argument(
            "run_id must be 1..128 ASCII letters, digits, underscores, dots or hyphens; not . or ..");
    }
}

} // namespace

RunConfig load_run_config(
    const std::filesystem::path& path, const std::string& run_id_override)
{
    const auto config_path = std::filesystem::absolute(path).lexically_normal();
    cv::FileStorage storage(config_path.string(), cv::FileStorage::READ);
    if (!storage.isOpened()) {
        throw std::runtime_error("Failed to open run configuration: " + config_path.string());
    }
    const std::set<std::string> keys{
        "video_path", "v4l2", "engine_path", "zone_config",
        "output_root", "source_id", "run_id", "csi_sensor_id"};

    for (const auto& node : storage.root()) {
        if (keys.count(node.name()) == 0) {
            throw std::invalid_argument("Unknown run configuration key: " + node.name());
        }
    }
    const auto resolve = [&](const std::string& value) {
        if (value.empty()) {
            return std::filesystem::path{};
        }
        return (config_path.parent_path() / value).lexically_normal();
    };

    RunConfig config;

    const auto root = storage.root();
    const auto sensor = root["csi_sensor_id"];
    if (!sensor.empty()) {
        if (!sensor.isInt() || static_cast<int>(sensor) < 0) {
            throw std::invalid_argument(
                "csi_sensor_id must be a non-negative integer");
        }
        if (!root["video_path"].empty() || !root["v4l2"].empty()) {
            throw std::invalid_argument(
                "csi_sensor_id cannot be combined with video_path or v4l2");
        }
        config.csi_sensor_id = static_cast<unsigned int>(
            static_cast<int>(sensor));
    }

    config.video_path = resolve(
        read_string(root, "video_path", !config.csi_sensor_id.has_value()));
    const auto mode = root["v4l2"];
    if (!mode.empty()) {
        if (!mode.isMap()) {
            throw std::invalid_argument("v4l2 must be a mapping");
        }
        for (const auto& field : mode) {
            const auto key = field.name();
            if (key != "input_format" && key != "video_size" && key != "framerate") {
                throw std::invalid_argument("Unknown v4l2 key: " + key);
            }
        }
        config.v4l2 = V4l2CaptureMode{
            read_string(mode, "input_format", true),
            read_string(mode, "video_size", true),
            read_string(mode, "framerate", true)};
    }
    config.engine_path = resolve(read_string(root, "engine_path", false));
    config.zone_config = resolve(read_string(root, "zone_config", false));
    config.output_root = resolve(read_string(root, "output_root", true));
    config.source_id = read_string(root, "source_id", true);
    config.run_id = read_string(root, "run_id", true);
    if (!run_id_override.empty()) {
        config.run_id = run_id_override;
    }
    validate_run_id(config.run_id);
    if (config.source_id.size() > 256) {
        throw std::invalid_argument("source_id must contain at most 256 bytes");
    }
    if (!config.zone_config.empty() && config.engine_path.empty()) {
        throw std::invalid_argument("zone_config requires engine_path");
    }
    if (config.v4l2) {
        if (!std::filesystem::is_character_file(config.video_path)) {
            throw std::invalid_argument(
                "Expected a V4L2 character device: " + config.video_path.string());
        }
    } else if (!config.csi_sensor_id &&
               !std::filesystem::is_regular_file(config.video_path)) {
        throw std::invalid_argument(
            "Input file does not exist: " + config.video_path.string());
    }

    for (const auto& input : {config.engine_path, config.zone_config}) {
        if (!input.empty() && !std::filesystem::is_regular_file(input)) {
            throw std::invalid_argument("Input file does not exist: " + input.string());
        }
    }

    return config;
}

RunPaths create_run_paths(const RunConfig& config)
{
    validate_run_id(config.run_id);
    RunPaths paths;
    paths.directory = config.output_root / config.run_id;
    paths.database = paths.directory / "events.sqlite";
    paths.snapshots = paths.directory / "events";
    paths.log = paths.directory / "logs" / "run.log";
    paths.first_frame = paths.directory / "debug" / "first_frame.png";

    std::filesystem::create_directories(config.output_root);
    if (!std::filesystem::create_directory(paths.directory)) {
        throw std::runtime_error(
            "Run directory already exists; choose a new run_id: " + paths.directory.string());
    }
    std::filesystem::create_directory(paths.snapshots);
    std::filesystem::create_directory(paths.log.parent_path());
    std::filesystem::create_directory(paths.first_frame.parent_path());
    return paths;
}

} // namespace edge_video
