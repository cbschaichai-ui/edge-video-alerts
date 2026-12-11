/*
 * 模块实现：inference/trt_runner
 * 加载并执行固定接口的 YOLOv8 TensorRT 引擎：输入 1x3x640x640，输出 1x84x8400，FP32 I/O。
 * 拥有 runtime、engine、context、CUDA stream 及设备缓冲区；infer 借用 CPU 输入向量。
 * 执行 CPU→GPU 复制、GPU 推理和 GPU→CPU 复制，同步后返回自有 CPU 向量；不做预处理或 NMS。
 */

#include "edge_video/inference/trt_runner.hpp"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace edge_video {

namespace {

constexpr std::size_t input_elements = 1 * 3 * 640 * 640;
constexpr std::size_t output_elements = 1 * 84 * 8400;

void check_cuda(cudaError_t status, const char* operation)
{
    if (status != cudaSuccess) {
        throw std::runtime_error(
            std::string(operation) + ": " + cudaGetErrorString(status));
    }
}

} // namespace

TrtRunner::TrtRunner(const std::string& engine_path)
    : input_buffer_(input_elements * sizeof(float)),
      output_buffer_(output_elements * sizeof(float))
{
    std::ifstream file(engine_path, std::ios::binary | std::ios::ate);
    if (!file) {
        throw std::runtime_error("Failed to open engine file");
    }

    const std::streamoff bytes = file.tellg();
    if (bytes <= 0) {
        throw std::runtime_error("Engine file is empty or invalid");
    }

    std::vector<char> data(static_cast<std::size_t>(bytes));
    file.seekg(0, std::ios::beg);
    if (!file.read(data.data(), static_cast<std::streamsize>(bytes))) {
        throw std::runtime_error("Failed to read engine file");
    }

    runtime_.reset(nvinfer1::createInferRuntime(logger_));
    if (!runtime_) {
        throw std::runtime_error("Failed to create TensorRT runtime");
    }

    engine_.reset(
        runtime_->deserializeCudaEngine(data.data(), data.size()));
    if (!engine_) {
        throw std::runtime_error("Failed to deserialize engine");
    }

    if (engine_->getNbIOTensors() != 2
        || engine_->getTensorIOMode("images")
            != nvinfer1::TensorIOMode::kINPUT
        || engine_->getTensorIOMode("output0")
            != nvinfer1::TensorIOMode::kOUTPUT) {
        throw std::runtime_error("Unexpected model I/O names or modes");
    }

    const auto input_shape = engine_->getTensorShape("images");
    const auto output_shape = engine_->getTensorShape("output0");

    if (input_shape.nbDims != 4
        || input_shape.d[0] != 1
        || input_shape.d[1] != 3
        || input_shape.d[2] != 640
        || input_shape.d[3] != 640
        || output_shape.nbDims != 3
        || output_shape.d[0] != 1
        || output_shape.d[1] != 84
        || output_shape.d[2] != 8400) {
        throw std::runtime_error("Unexpected model I/O shapes");
    }

    const char* names[] = {"images", "output0"};
    for (const char* name : names) {
        if (engine_->getTensorDataType(name) != nvinfer1::DataType::kFLOAT
            || engine_->getTensorLocation(name)
                != nvinfer1::TensorLocation::kDEVICE
            || engine_->getTensorFormat(name)
                != nvinfer1::TensorFormat::kLINEAR) {
            throw std::runtime_error("Expected FP32 linear device tensors");
        }
    }

    context_.reset(engine_->createExecutionContext());
    if (!context_) {
        throw std::runtime_error("Failed to create execution context");
    }

    if (!context_->setTensorAddress("images", input_buffer_.data())
        || !context_->setTensorAddress("output0", output_buffer_.data())) {
        throw std::runtime_error("Failed to bind tensor addresses");
    }
}

std::vector<float> TrtRunner::infer(const std::vector<float>& input)
{
    if (input.size() != input_elements) {
        throw std::invalid_argument("Unexpected input tensor size");
    }

    for (float value : input) {
        if (!std::isfinite(value) || value < 0.0F || value > 1.0F) {
            throw std::invalid_argument("Expected input values in [0,1]");
        }
    }

    std::vector<float> output(output_elements);

    try {
        check_cuda(
            cudaMemcpyAsync(
                input_buffer_.data(),
                input.data(),
                input_buffer_.size_bytes(),
                cudaMemcpyHostToDevice,
                stream_.get()),
            "Copy input to GPU");

        if (!context_->enqueueV3(stream_.get())) {
            throw std::runtime_error("Failed to enqueue inference");
        }

        check_cuda(
            cudaMemcpyAsync(
                output.data(),
                output_buffer_.data(),
                output_buffer_.size_bytes(),
                cudaMemcpyDeviceToHost,
                stream_.get()),
            "Copy output to CPU");

        stream_.synchronize();
    } catch (...) {
        const cudaError_t status = cudaStreamSynchronize(stream_.get());
        if (status != cudaSuccess) {
            std::fprintf(
                stderr, "[CUDA] Inference cleanup failed: %s\n",
                cudaGetErrorString(status));
        }
        throw;
    }

    return output;
}

} // namespace edge_video