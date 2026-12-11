/*
 * 公共类型与接口：inference/cuda_buffer
 * 封装 CUDA 设备缓冲区，供 TensorRT 输入输出张量复用。
 * 对象拥有 cudaMalloc 分配的设备内存，析构时 cudaFree；禁止复制，data 只借出地址、不转移所有权。
 * 大小以字节计；设备地址不能当普通 CPU 数组解引用，数据传输由调用方安排。
 */


#pragma once

#include <cstddef>

namespace edge_video {

class CudaBuffer {
public:
    explicit CudaBuffer(std::size_t bytes);
    ~CudaBuffer() noexcept;

    CudaBuffer(const CudaBuffer&) = delete;
    CudaBuffer& operator=(const CudaBuffer&) = delete;

    void* data() const noexcept;
    std::size_t size_bytes() const noexcept;

private:
    void* data_ = nullptr;
    std::size_t size_bytes_ = 0;
};

} // namespace edge_video