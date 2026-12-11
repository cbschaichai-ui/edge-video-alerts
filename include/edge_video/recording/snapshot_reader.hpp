/*
 * 公共接口：recording/snapshot_reader
 * 为 HTTP 抓拍查询和后台描述提供受限目录内的 PNG 文件读取接口。
 * 由 edge_evidence_reader 提供实现，不依赖 HTTP 类型或图像解码器。
 * 返回独立拥有的 CPU 图片字节，不负责事件查询或 HTTP 响应。
 */

#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace edge_video {

// 返回 PNG 字节；文件不存在返回 nullopt。
// 越界路径、无效文件或读取失败抛出异常。
std::optional<std::string> read_snapshot_png(
    const std::filesystem::path& allowed_root,
    const std::filesystem::path& snapshot_path);

} // namespace edge_video
