/*
 * 模块实现：inference/cuda_buffer
 * 封装 CUDA 设备缓冲区，供 TensorRT 输入输出张量复用。
 * 对象拥有 cudaMalloc 分配的设备内存，析构时 cudaFree；禁止复制，data 只借出地址、不转移所有权。
 * 大小以字节计；设备地址不能当普通 CPU 数组解引用，数据传输由调用方安排。
 */

#include "edge_video/inference/cuda_buffer.hpp"

#include <cuda_runtime_api.h>

#include <cstdio>
#include <stdexcept>
#include <string>

namespace edge_video {

CudaBuffer::CudaBuffer(std::size_t bytes)
{
    if (bytes == 0) {
        throw std::invalid_argument("CUDA buffer size must be positive");
    }

    const cudaError_t status = cudaMalloc(&data_, bytes);
    if (status != cudaSuccess) {
        throw std::runtime_error(
            std::string("cudaMalloc failed: ") + cudaGetErrorString(status));
    }

    size_bytes_ = bytes;
}

CudaBuffer::~CudaBuffer() noexcept
{
    if (data_ != nullptr) {
        const cudaError_t status = cudaFree(data_);
        if (status != cudaSuccess) {
            std::fprintf(
                stderr, "[CUDA] cudaFree failed: %s\n",
                cudaGetErrorString(status));
        }
    }
}

void* CudaBuffer::data() const noexcept
{
    return data_;
}

std::size_t CudaBuffer::size_bytes() const noexcept
{
    return size_bytes_;
}

} // namespace edge_video