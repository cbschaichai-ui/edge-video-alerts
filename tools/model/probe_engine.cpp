#include "edge_video/inference/trt_runner.hpp"

#include <cuda_runtime_api.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

int main(int argc, char* argv[])
{
    if (argc != 2 && argc != 4) {
        std::cerr << "Usage: " << argv[0]
                  << " <engine_path> [input.bin output.bin]\n";
        return 2;
    }

    try {
        edge_video::TrtRunner runner(argv[1]);
        std::cout << "TensorRT runner ready\n";

        constexpr std::size_t input_elements = 1 * 3 * 640 * 640;
        constexpr std::size_t output_elements = 1 * 84 * 8400;
        constexpr std::size_t input_bytes = input_elements * sizeof(float);
        constexpr std::size_t output_bytes = output_elements * sizeof(float);

        std::vector<float> input(input_elements, 0.0F);

        if (argc == 4) {
            std::ifstream input_file(
                argv[2], std::ios::binary | std::ios::ate);
            if (!input_file) {
                throw std::runtime_error("Failed to open input tensor");
            }

            const std::streamoff input_file_size = input_file.tellg();
            if (input_file_size
                != static_cast<std::streamoff>(input_bytes)) {
                throw std::runtime_error("Input tensor byte count mismatch");
            }

            input_file.seekg(0, std::ios::beg);
            if (!input_file.read(
                    reinterpret_cast<char*>(input.data()),
                    static_cast<std::streamsize>(input_bytes))) {
                throw std::runtime_error("Failed to read input tensor");
            }

            for (float value : input) {
                if (!std::isfinite(value) || value < 0.0F || value > 1.0F) {
                    throw std::runtime_error(
                        "Expected finite input values in [0, 1]");
                }
            }

            std::cout << "Input mode: file\n";
        } else {
            std::cout << "Input mode: zeros\n";
        }

        const auto output = runner.infer(input);

        float min_value = output[0];
        float max_value = output[0];

        for (float value : output) {
            if (!std::isfinite(value)) {
                throw std::runtime_error("Output contains NaN or infinity");
            }

            min_value = std::min(min_value, value);
            max_value = std::max(max_value, value);
        }

        std::cout << "Inference completed\n";
        std::cout << "Output elements: " << output.size() << '\n';
        std::cout << "Output finite: yes\n";
        std::cout << "Output min/max: "
                  << min_value << '/' << max_value << '\n';

        if (argc == 4) {
            std::ofstream output_file(
                argv[3], std::ios::binary | std::ios::trunc);
            if (!output_file) {
                throw std::runtime_error("Failed to open output tensor file");
            }

            output_file.write(
                reinterpret_cast<const char*>(output.data()),
                static_cast<std::streamsize>(output_bytes));

            output_file.close();
            if (!output_file) {
                throw std::runtime_error("Failed to write output tensor");
            }

            std::cout << "Saved output tensor: " << argv[3] << '\n';
        }

        return 0;


    } catch (const std::exception& error) {
        std::cerr << "Engine probe failed: " << error.what() << '\n';
        return 1;
    }
}
