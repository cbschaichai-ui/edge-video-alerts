#include "edge_video/inference/preprocess.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>

#include <opencv2/imgcodecs.hpp>

int main(int argc, char* argv[])
{
    if (argc != 3) {
        std::cerr << "Usage: " << argv[0]
                  << " <image_path> <output.bin>\n";
        return 2;
    }

    try {
        const cv::Mat image = cv::imread(argv[1], cv::IMREAD_COLOR);
        if (image.empty()) {
            throw std::runtime_error("Failed to read image");
        }

        const auto result = edge_video::preprocess_bgr_cpu(image);
        const auto& transform = result.transform;

        if (result.tensor.size() != 1 * 3 * 640 * 640) {
            throw std::runtime_error("Unexpected tensor element count");
        }

        for (float value : result.tensor) {
            if (!std::isfinite(value) || value < 0.0F || value > 1.0F) {
                throw std::runtime_error("Invalid preprocessed value");
            }
        }

        const auto bounds = std::minmax_element(
            result.tensor.begin(), result.tensor.end());

        std::cout << "Source: " << image.cols << 'x' << image.rows << '\n';
        std::cout << "Resized: "
                  << transform.resized_width << 'x'
                  << transform.resized_height << '\n';
        std::cout << "Padding L/T/R/B: "
                  << transform.pad_left << '/'
                  << transform.pad_top << '/'
                  << transform.pad_right << '/'
                  << transform.pad_bottom << '\n';
        std::cout << "Tensor: RGB FP32 [1,3,640,640]\n";
        std::cout << "Elements: " << result.tensor.size() << '\n';
        std::cout << "Range: "
                  << *bounds.first << '/' << *bounds.second << '\n';

        const std::size_t bytes = result.tensor.size() * sizeof(float);
        std::ofstream output(argv[2], std::ios::binary | std::ios::trunc);
        if (!output) {
            throw std::runtime_error("Failed to open output file");
        }

        output.write(
            reinterpret_cast<const char*>(result.tensor.data()),
            static_cast<std::streamsize>(bytes));
        output.close();

        if (!output) {
            throw std::runtime_error("Failed to write output tensor");
        }

        std::cout << "Saved bytes: " << bytes << '\n';
        std::cout << "Saved: " << argv[2] << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Preprocess probe failed: " << error.what() << '\n';
        return 1;
    }
}