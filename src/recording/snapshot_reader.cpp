/*
 * 模块实现：recording/snapshot_reader
 * 接收路由或描述 worker 从数据库取得的抓拍路径，检查目录归属并读取 PNG。
 * 随 edge_evidence_reader 独立编译，仅使用标准库，不依赖 HTTP 或绘图模块。
 * 文件流由函数局部对象管理，返回的图片字节由调用方持有。
 * 文件不存在返回空值，路径越界、文件无效或读取失败抛出异常。
 */

#include "edge_video/recording/snapshot_reader.hpp"

#include <array>
#include <fstream>
#include <stdexcept>

namespace edge_video {

std::optional<std::string> read_snapshot_png(
    const std::filesystem::path& allowed_root,
    const std::filesystem::path& snapshot_path)
{
    if (allowed_root.empty() || snapshot_path.empty()) {
        throw std::runtime_error("Empty snapshot root or path");
    }

    // 解析已有路径中的符号链接，同时允许末端文件不存在。
    const auto root = std::filesystem::weakly_canonical(allowed_root);
    const auto file = std::filesystem::weakly_canonical(snapshot_path);

    // 按路径组成部分比较，不能用字符串前缀判断目录归属。
    auto root_part = root.begin();
    auto file_part = file.begin();

    for (; root_part != root.end(); ++root_part, ++file_part) {
        if (file_part == file.end() || *root_part != *file_part) {
            throw std::runtime_error(
                "Snapshot path is outside the allowed directory");
        }
    }

    if (file_part == file.end()) {
        throw std::runtime_error("Snapshot path points to the root directory");
    }

    if (!std::filesystem::exists(file)) {
        return std::nullopt;
    }

    if (!std::filesystem::is_regular_file(file) ||
        file.extension() != ".png") {
        throw std::runtime_error("Snapshot is not a regular PNG file");
    }

    // ate：打开后先定位到末尾，用于取得文件长度。
    std::ifstream input(file, std::ios::binary | std::ios::ate);

    if (!input) {
        throw std::runtime_error("Failed to open snapshot");
    }

    const std::streamoff size = input.tellg();
    constexpr std::streamoff maximum_size = 16 * 1024 * 1024;

    if (size < 8 || size > maximum_size) {
        throw std::runtime_error("Invalid snapshot size");
    }

    std::string bytes(static_cast<std::size_t>(size), '\0');

    input.seekg(0, std::ios::beg);
    input.read(bytes.data(), static_cast<std::streamsize>(size));

    if (!input) {
        throw std::runtime_error("Failed to read complete snapshot");
    }

    constexpr std::array<unsigned char, 8> signature{
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a
    };

    for (std::size_t index = 0; index < signature.size(); ++index) {
        if (static_cast<unsigned char>(bytes[index]) != signature[index]) {
            throw std::runtime_error("Invalid PNG signature");
        }
    }

    return bytes;
}

} // namespace edge_video
