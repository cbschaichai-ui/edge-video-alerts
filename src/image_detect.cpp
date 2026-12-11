/*
 * 单图片检测程序入口
 * 组织图片读取、CPU 预处理、TensorRT GPU 推理、CPU 后处理及标注图保存。
 * 局部对象拥有图像、结果向量和推理资源；独立于视频主循环，不执行跟踪或区域事件。
 * 通过复用推理模块验证单图片检测链路；绘图基于原图副本，错误由入口捕获并返回非零退出码。
 */

#include "edge_video/inference/preprocess.hpp"
#include "edge_video/inference/trt_runner.hpp"
#include "edge_video/inference/yolov8_postprocess.hpp"

#include <algorithm>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

int main(int argc, char* argv[])
{
    if (argc != 4) {
        std::cerr << "Usage: " << argv[0]
                  << " <engine_path> <image_path> <output_image>\n";
        return 2;
    }

    try {
        const cv::Mat image = cv::imread(argv[2], cv::IMREAD_COLOR);
        if (image.empty()) {
            throw std::runtime_error("Failed to read input image");
        }

        edge_video::TrtRunner runner(argv[1]);

        const auto prepared = edge_video::preprocess_bgr_cpu(image);
        const auto output = runner.infer(prepared.tensor);

        const auto candidates =
            edge_video::decode_yolov8_candidates(output, 0.25F);
        const auto selected =
            edge_video::class_aware_nms(candidates, 0.45F, 300);

        cv::Mat annotated = image.clone();
        std::size_t person_count = 0;

        std::cout << "Image: " << image.cols << 'x' << image.rows << '\n';
        std::cout << "Candidates: " << candidates.size() << '\n';
        std::cout << "Detections: " << selected.size() << '\n';

        for (const auto& candidate : selected) {
            const auto detection = edge_video::restore_detection(
                candidate, prepared.transform);
            const auto& box = detection.box;

            std::string name = "class_" + std::to_string(detection.class_id);
            if (detection.class_id == 0) {
                name = "person";
                ++person_count;
            } else if (detection.class_id == 5) {
                name = "bus";
            }

            std::cout << name
                      << ", confidence=" << detection.confidence
                      << ", box=[" << box.x1 << ',' << box.y1 << ','
                      << box.x2 << ',' << box.y2 << "]\n";

            const cv::Scalar color = detection.class_id == 0
                ? cv::Scalar(0, 255, 0)
                : cv::Scalar(0, 180, 255);

            cv::rectangle(
                annotated,
                cv::Point(cvRound(box.x1), cvRound(box.y1)),
                cv::Point(cvRound(box.x2), cvRound(box.y2)),
                color,
                2);

            std::ostringstream label;
            label << name << ' ' << std::fixed << std::setprecision(2)
                  << detection.confidence;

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

        if (!cv::imwrite(argv[3], annotated)) {
            throw std::runtime_error("Failed to save annotated image");
        }

        std::cout << "Persons: " << person_count << '\n';
        std::cout << "Saved: " << argv[3] << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Image detection failed: " << error.what() << '\n';
        return 1;
    }
}
