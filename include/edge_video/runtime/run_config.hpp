/*
 * 模块接口：runtime/run_config
 * 向 main 提供 CPU 上的运行配置与输出布局；字符串和路径由返回值拥有。
 * YAML 相对路径以配置文件目录为基准；video_path 可指定普通文件或 V4L2 字符设备。
 * 输出固定为 output_root/run_id，创建时拒绝复用，避免覆盖既有证据。
 */
#pragma once

#include <filesystem>
#include <string>
#include <optional>

#include "edge_video/video/v4l2_capture_mode.hpp"

namespace edge_video {

struct RunConfig {
    std::filesystem::path video_path;
    std::optional<V4l2CaptureMode> v4l2;
    std::optional<unsigned int> csi_sensor_id;
    std::filesystem::path engine_path;
    std::filesystem::path zone_config;
    std::filesystem::path output_root;
    std::string source_id;
    std::string run_id;
};

struct RunPaths {
    std::filesystem::path directory;
    std::filesystem::path database;
    std::filesystem::path snapshots;
    std::filesystem::path log;
    std::filesystem::path first_frame;
};

RunConfig load_run_config(
    const std::filesystem::path& path,
    const std::string& run_id_override = {});

RunPaths create_run_paths(const RunConfig& config);

} // namespace edge_video
