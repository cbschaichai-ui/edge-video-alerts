/*
 * 模块实现：visualization/frame_annotation
 * 提供区域轮廓绘制及带轨迹编号、IN/OUT 标签的调试图片保存，供主流程和事件抓拍复用。
 * 全部在 CPU 上执行；draw_zone_outline 修改调用者提供的图像，save_tracking_frame 先 clone 原图再绘制。
 * 仅借用帧、轨迹和可选区域，不保存引用或管理事件；区域指针为空时只绘制轨迹。
 */

#include "edge_video/visualization/frame_annotation.hpp"

#include <algorithm>
#include <sstream>
#include <stdexcept>
#include <string>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

namespace edge_video {

void draw_zone_outline(cv::Mat& image, const ConvexZone& zone)
{
    if (image.empty() || image.type() != CV_8UC3) {
        throw std::invalid_argument("Zone drawing requires a BGR image");
    }

    std::vector<cv::Point> polygon;
    for (const auto& point : zone.vertices()) {
        polygon.emplace_back(
            std::clamp(cvRound(point.x * image.cols), 0, image.cols - 1),
            std::clamp(cvRound(point.y * image.rows), 0, image.rows - 1));
    }

    const std::vector<std::vector<cv::Point>> contours{polygon};
    cv::polylines(image, contours, true, cv::Scalar(255, 255, 0), 2);
}

std::filesystem::path save_tracking_frame(
    const std::filesystem::path& output_prefix,
    const Frame& frame,
    const std::vector<Track>& visible_tracks,
    const ConvexZone* zone)
{
    if (frame.image.empty() || frame.image.type() != CV_8UC3) {
        throw std::invalid_argument("Tracking drawing requires a BGR image");
    }

    cv::Mat annotated = frame.image.clone();

    if (zone) {
        draw_zone_outline(annotated, *zone);
    }

    for (const auto& track : visible_tracks) {
        const auto& detection = track.last_detection;
        const auto& box = detection.box;
        const bool inside =
            zone && zone->contains_bottom_center(
                box,
                frame.image.cols,
                frame.image.rows);

        const cv::Scalar color =
            inside ? cv::Scalar(0, 0, 255)
                   : cv::Scalar(0, 255, 0);

        cv::rectangle(
            annotated,
            cv::Point(cvRound(box.x1), cvRound(box.y1)),
            cv::Point(cvRound(box.x2), cvRound(box.y2)),
            color,
            2);

        std::ostringstream label;
        label << "ID " << track.track_id;

        if (zone) {
            label << (inside ? " IN" : " OUT");
        }

        cv::putText(
            annotated,
            label.str(),
            cv::Point(
                std::max(0, cvRound(box.x1)),
                std::max(20, cvRound(box.y1) - 5)),
            cv::FONT_HERSHEY_SIMPLEX,
            0.6,
            color,
            2);
    }

    const std::string annotated_path =
        output_prefix.string() + ".tracks." +
        std::to_string(frame.sequence) + ".png";

    if (!cv::imwrite(annotated_path, annotated)) {
        throw std::runtime_error(
            "Failed to save annotated tracking frame");
    }

    return annotated_path;
}

} // namespace edge_video
