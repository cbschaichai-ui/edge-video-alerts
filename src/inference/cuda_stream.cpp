/*
 * 模块实现：inference/cuda_stream
 * 封装显式 CUDA stream，用于按顺序提交推理和主机/设备数据传输。
 * 对象拥有 stream，析构时销毁，禁止复制；get 只借出句柄，synchronize 等待已提交工作完成。
 * stream 不拥有输入输出缓冲区；调用方必须保证异步操作完成前相关内存仍有效。
 */

#include "edge_video/inference/cuda_stream.hpp"

#include <cstdio>
#include <stdexcept>
#include <string>

namespace edge_video {

CudaStream::CudaStream()
{
    const cudaError_t status =
        cudaStreamCreateWithFlags(&stream_, cudaStreamNonBlocking);

    if (status != cudaSuccess) {
        throw std::runtime_error(
            std::string("cudaStreamCreateWithFlags failed: ")
            + cudaGetErrorString(status));
    }
}

CudaStream::~CudaStream() noexcept
{
    if (stream_ != nullptr) {
        const cudaError_t sync_status = cudaStreamSynchronize(stream_);
        if (sync_status != cudaSuccess) {
            std::fprintf(
                stderr, "[CUDA] Stream cleanup synchronization failed: %s\n",
                cudaGetErrorString(sync_status));
        }

        const cudaError_t destroy_status = cudaStreamDestroy(stream_);
        if (destroy_status != cudaSuccess) {
            std::fprintf(
                stderr, "[CUDA] cudaStreamDestroy failed: %s\n",
                cudaGetErrorString(destroy_status));
        }
    }
}

cudaStream_t CudaStream::get() const noexcept
{
    return stream_;
}

void CudaStream::synchronize() const
{
    const cudaError_t status = cudaStreamSynchronize(stream_);
    if (status != cudaSuccess) {
        throw std::runtime_error(
            std::string("cudaStreamSynchronize failed: ")
            + cudaGetErrorString(status));
    }
}

} // namespace edge_video