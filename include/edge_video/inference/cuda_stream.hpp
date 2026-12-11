/*
 * 公共类型与接口：inference/cuda_stream
 * 封装显式 CUDA stream，用于按顺序提交推理和主机/设备数据传输。
 * 对象拥有 stream，析构时销毁，禁止复制；get 只借出句柄，synchronize 等待已提交工作完成。
 * stream 不拥有输入输出缓冲区；调用方必须保证异步操作完成前相关内存仍有效。
 */

#pragma once

#include <cuda_runtime_api.h>

namespace edge_video {

class CudaStream {
public:
    CudaStream();
    ~CudaStream() noexcept;

    CudaStream(const CudaStream&) = delete;
    CudaStream& operator=(const CudaStream&) = delete;

    cudaStream_t get() const noexcept;
    void synchronize() const;

private:
    cudaStream_t stream_ = nullptr;
};

} // namespace edge_video