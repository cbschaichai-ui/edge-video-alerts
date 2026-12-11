/*
 * 模块接口：video/v4l2_capture_mode
 * 保存从运行配置传给视频输入层的 V4L2 采集参数。
 * 三个字符串由结构体拥有；设备句柄和解码资源由视频输入层管理。
 */
#pragma once

#include <string>

namespace edge_video {

struct V4l2CaptureMode {
    std::string input_format;
    std::string video_size;
    std::string framerate;
};

} // namespace edge_video