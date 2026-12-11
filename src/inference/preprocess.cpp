/*
 * 模块实现：inference/preprocess
 * 将 CPU BGR 图像缩放补边，并转换为归一化 RGB FP32 CHW 张量，供 TrtRunner 推理。
 * 输入图像只读借用；返回值拥有 CPU tensor 向量及 letterbox 变换，不保留输入图像引用。
 * OpenCV 完成缩放与补边，本模块整理通道和数值布局；GPU 上传由 TrtRunner 负责。
 */

#include "edge_video/inference/preprocess.hpp"

#include <cstddef>
#include <stdexcept>

#include <opencv2/imgproc.hpp>

namespace edge_video {

PreprocessedImage preprocess_bgr_cpu(
    const cv::Mat& image,
    int target_width,
    int target_height)
{
    if (image.empty() || image.dims != 2 || image.type() != CV_8UC3) {
        throw std::invalid_argument(
            "Expected a non-empty CV_8UC3 BGR image");
    }

    PreprocessedImage result;
    result.transform = make_letterbox_transform(
        image.cols, image.rows, target_width, target_height);

    const auto& transform = result.transform;

    cv::Mat resized;
    if (image.cols == transform.resized_width
        && image.rows == transform.resized_height) {
        resized = image;
    } else {
        cv::resize(
            image,
            resized,
            cv::Size(transform.resized_width, transform.resized_height),
            0.0,
            0.0,
            cv::INTER_LINEAR);
    }

    cv::Mat padded;
    cv::copyMakeBorder(
        resized,
        padded,
        transform.pad_top,
        transform.pad_bottom,
        transform.pad_left,
        transform.pad_right,
        cv::BORDER_CONSTANT | cv::BORDER_ISOLATED,
        cv::Scalar(114, 114, 114));

    const std::size_t width = static_cast<std::size_t>(padded.cols);
    const std::size_t height = static_cast<std::size_t>(padded.rows);
    const std::size_t plane_size = width * height;

    result.tensor.resize(3 * plane_size);

    for (int y = 0; y < padded.rows; ++y) {
        const cv::Vec3b* row = padded.ptr<cv::Vec3b>(y);

        for (int x = 0; x < padded.cols; ++x) {
            const std::size_t index =
                static_cast<std::size_t>(y) * width
                + static_cast<std::size_t>(x);

            result.tensor[index] =
                static_cast<float>(row[x][2]) / 255.0F;
            result.tensor[plane_size + index] =
                static_cast<float>(row[x][1]) / 255.0F;
            result.tensor[2 * plane_size + index] =
                static_cast<float>(row[x][0]) / 255.0F;
        }
    }

    return result;
}

} // namespace edge_video
