/*
 * 公共类型与接口：inference/trt_runner
 * 加载并执行固定接口的 YOLOv8 TensorRT 引擎：输入 1x3x640x640，输出 1x84x8400，FP32 I/O。
 * 拥有 runtime、engine、context、CUDA stream 及设备缓冲区；infer 借用 CPU 输入向量。
 * 执行 CPU→GPU 复制、GPU 推理和 GPU→CPU 复制，同步后返回自有 CPU 向量；不做预处理或 NMS。
 */

#pragma once

#include "edge_video/inference/cuda_buffer.hpp"
#include "edge_video/inference/cuda_stream.hpp"
#include "edge_video/inference/trt_logger.hpp"

#include <memory>
#include <string>
#include <vector>

namespace edge_video {

class TrtRunner {
public:
    explicit TrtRunner(const std::string& engine_path);

    TrtRunner(const TrtRunner&) = delete;
    TrtRunner& operator=(const TrtRunner&) = delete;

    std::vector<float> infer(const std::vector<float>& input);

private:
    TrtLogger logger_;
    std::unique_ptr<nvinfer1::IRuntime> runtime_;
    std::unique_ptr<nvinfer1::ICudaEngine> engine_;
    std::unique_ptr<nvinfer1::IExecutionContext> context_;

    CudaBuffer input_buffer_;
    CudaBuffer output_buffer_;
    CudaStream stream_;
};

} // namespace edge_video