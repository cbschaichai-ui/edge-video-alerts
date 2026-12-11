/*
 * 模块实现：events/zone
 * 定义凸多边形区域、配置加载和人员框底边中心的区域成员判断。
 * 区域拥有归一化顶点和区域编号；使用 CPU 上的 OpenCV 几何及 YAML 读取能力，不处理 GPU 数据。
 * 边界计入区域内，拒绝不符合凸区域要求的配置；这里只判断空间关系，时间状态由 ZonePresence 管理。
 */

#include "edge_video/events/zone.hpp"

#include <cmath>
#include <stdexcept>

#include <opencv2/imgproc.hpp>

namespace edge_video {

ConvexZone::ConvexZone(
    const std::string& id,
    const std::vector<cv::Point2f>& normalized_vertices)
    : id_(id)
{
    if (id_.empty()) {
        throw std::invalid_argument("Zone ID must not be empty");
    }

    if (normalized_vertices.size() < 3) {
        throw std::invalid_argument(
            "Zone requires at least three vertices");
    }

    for (const auto& point : normalized_vertices) {
        if (!std::isfinite(point.x) ||
            !std::isfinite(point.y) ||
            point.x < 0.0f || point.x > 1.0f ||
            point.y < 0.0f || point.y > 1.0f) {
            throw std::invalid_argument(
                "Zone vertices must be finite and in [0, 1]");
        }
    }

    cv::convexHull(normalized_vertices, vertices_);

    if (vertices_.size() < 3 ||
        vertices_.size() != normalized_vertices.size()) {
        throw std::invalid_argument(
            "Zone requires distinct convex corner points");
    }
}

const std::string& ConvexZone::id() const
{
    return id_;
}

const std::vector<cv::Point2f>& ConvexZone::vertices() const
{
    return vertices_;
}

bool ConvexZone::contains_bottom_center(
    const BoundingBox& box,
    int image_width,
    int image_height) const
{
    if (image_width <= 0 || image_height <= 0) {
        throw std::invalid_argument("Invalid zone image dimensions");
    }

    if (!std::isfinite(box.x1) ||
        !std::isfinite(box.y1) ||
        !std::isfinite(box.x2) ||
        !std::isfinite(box.y2) ||
        box.x2 <= box.x1 ||
        box.y2 <= box.y1 ||
        box.x1 < 0.0f || box.y1 < 0.0f ||
        box.x2 > image_width ||
        box.y2 > image_height) {
        throw std::invalid_argument("Invalid box for zone evaluation");
    }

    const cv::Point2f bottom_center(
        (box.x1 + box.x2) * 0.5f /
            static_cast<float>(image_width),
        box.y2 / static_cast<float>(image_height));

    return cv::pointPolygonTest(vertices_, bottom_center, false) >= 0.0;
}

ZoneConfig load_zone_config(const std::string& path)
{
    cv::FileStorage storage(path, cv::FileStorage::READ);

    if (!storage.isOpened()) {
        throw std::runtime_error("Failed to open zone configuration");
    }

    const cv::FileNode id_node = storage["zone_id"];
    const cv::FileNode vertices_node = storage["vertices"];

    if (!id_node.isString() || !vertices_node.isSeq()) {
        throw std::invalid_argument(
            "Zone configuration requires zone_id and vertices");
    }

    std::string id;
    id_node >> id;

    std::vector<cv::Point2f> vertices;

    for (const auto& item : vertices_node) {
        if (!item.isSeq() || item.size() != 2) {
            throw std::invalid_argument(
                "Each zone vertex must contain two numbers");
        }

        const cv::FileNode x_node = item[0];
        const cv::FileNode y_node = item[1];

        if ((!x_node.isInt() && !x_node.isReal()) ||
            (!y_node.isInt() && !y_node.isReal())) {
            throw std::invalid_argument(
                "Zone vertex coordinates must be numeric");
        }

        const double x = static_cast<double>(x_node);
        const double y = static_cast<double>(y_node);

        if (!std::isfinite(x) || !std::isfinite(y) ||
            x < 0.0 || x > 1.0 ||
            y < 0.0 || y > 1.0) {
            throw std::invalid_argument(
                "Zone coordinates must be finite and in [0, 1]");
        }

        vertices.emplace_back(
            static_cast<float>(x),
            static_cast<float>(y));
    }

    const cv::FileNode dwell_node = storage["dwell_seconds"];
    const cv::FileNode missing_node = storage["missing_timeout_seconds"];

    if ((!dwell_node.isInt() && !dwell_node.isReal()) ||
        (!missing_node.isInt() && !missing_node.isReal())) {
        throw std::invalid_argument(
            "Zone timing parameters must be numeric");
    }

    ZoneRuleConfig rules;
    rules.dwell_seconds = static_cast<double>(dwell_node);
    rules.missing_timeout_seconds = static_cast<double>(missing_node);

    if (!std::isfinite(rules.dwell_seconds) ||
        rules.dwell_seconds <= 0.0 ||
        !std::isfinite(rules.missing_timeout_seconds) ||
        rules.missing_timeout_seconds <= 0.0) {
        throw std::invalid_argument(
            "Zone timing parameters must be finite and positive");
    }

    return ZoneConfig{ConvexZone(id, vertices), rules};

}


} // namespace edge_video
