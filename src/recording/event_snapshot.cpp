/*
 * 模块实现：recording/event_snapshot
 * 为进入事件生成带区域、人员框及事件身份的 PNG 证据，并返回文件路径。
 * 只读借用 CPU Frame、检测框和区域，clone 图像后绘制；不修改原图、不拥有区域事件状态。
 * 通过 OpenCV 编码，先写同目录临时 PNG 再重命名；已有文件报错，异常向上传递，不提供崩溃恢复。
 */

#include "edge_video/recording/event_snapshot.hpp"
#include "edge_video/visualization/frame_annotation.hpp"

#include <stdexcept>
#include <string>
#include <system_error>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

namespace edge_video {

std::filesystem::path save_event_snapshot(
    const std::filesystem::path& directory,
    std::uint64_t event_id,
    std::uint64_t track_id,
    const Frame& frame,
    const BoundingBox& box,
    const ConvexZone& zone)
{
    if (directory.empty() || event_id == 0 || track_id == 0 ||
        frame.sequence == 0) {
        throw std::invalid_argument(
            "Invalid event snapshot identity or directory");
    }

    if (frame.image.empty() || frame.image.type() != CV_8UC3) {
        throw std::invalid_argument(
            "Event snapshot requires a BGR image");
    }

    if (!zone.contains_bottom_center(
            box, frame.image.cols, frame.image.rows)) {
        throw std::invalid_argument(
            "Entered snapshot requires a person inside the zone");
    }

    std::filesystem::create_directories(directory);

    const std::string stem =
        "event_" + std::to_string(event_id);

    const auto output_path = directory / (stem + ".png");
    const auto temporary_path = directory / (stem + ".tmp.png");

    if (std::filesystem::exists(output_path) ||
        std::filesystem::exists(temporary_path)) {
        throw std::runtime_error(
            "Event snapshot already exists: " + output_path.string());
    }

    cv::Mat annotated = frame.image.clone();
    draw_zone_outline(annotated, zone);

    cv::rectangle(
        annotated,
        cv::Point(cvRound(box.x1), cvRound(box.y1)),
        cv::Point(cvRound(box.x2), cvRound(box.y2)),
        cv::Scalar(0, 0, 255),
        2);

    const std::string label =
        "event " + std::to_string(event_id) +
        " | track " + std::to_string(track_id) +
        " | frame " + std::to_string(frame.sequence);

    cv::putText(
        annotated,
        label,
        cv::Point(10, 25),
        cv::FONT_HERSHEY_SIMPLEX,
        0.6,
        cv::Scalar(0, 0, 0),
        4);

    cv::putText(
        annotated,
        label,
        cv::Point(10, 25),
        cv::FONT_HERSHEY_SIMPLEX,
        0.6,
        cv::Scalar(255, 255, 255),
        1);

    try {
        if (!cv::imwrite(temporary_path.string(), annotated)) {
            throw std::runtime_error(
                "Failed to write event snapshot: " +
                temporary_path.string());
        }

        std::filesystem::rename(temporary_path, output_path);
    } catch (...) {
        std::error_code cleanup_error;
        std::filesystem::remove(temporary_path, cleanup_error);
        throw;
    }

    return output_path;
}

} // namespace edge_video
