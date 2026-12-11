/*
 * 公共类型与接口：events/zone
 * 定义凸多边形区域、配置加载和人员框底边中心的区域成员判断。
 * 区域拥有归一化顶点和区域编号；使用 CPU 上的 OpenCV 几何及 YAML 读取能力，不处理 GPU 数据。
 * 边界计入区域内，拒绝不符合凸区域要求的配置；这里只判断空间关系，时间状态由 ZonePresence 管理。
 */

#pragma once

#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "edge_video/core/detection.hpp"
#include "edge_video/events/zone_presence.hpp"

namespace edge_video {

class ConvexZone {
public:
    ConvexZone(
        const std::string& id,
        const std::vector<cv::Point2f>& normalized_vertices);

    const std::string& id() const;
    const std::vector<cv::Point2f>& vertices() const;

    bool contains_bottom_center(
        const BoundingBox& box,
        int image_width,
        int image_height) const;

private:
    std::string id_;
    std::vector<cv::Point2f> vertices_;
};

struct ZoneConfig {
    ConvexZone zone;
    ZoneRuleConfig rules;
};

ZoneConfig load_zone_config(const std::string& path);

} // namespace edge_video