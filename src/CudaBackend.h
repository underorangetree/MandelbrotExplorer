#pragma once
#include <memory>
#include <string>
#include "RenderBackend.h"

// Optional CUDA compute backend. It uses the CUDA Driver API loaded at runtime
// (nvcuda.dll / libcuda.so.1) and PTX embedded at build time, so the executable
// only needs the NVIDIA driver, not the CUDA runtime DLL. Built with
// MANDELBROT_EXPLORER_WITH_CUDA=ON.
class CudaBackend final : public RenderBackend {
public:
    static auto create(int device_index = -1) -> std::unique_ptr<CudaBackend>;
    static auto create_with_error(int device_index, std::string& error) -> std::unique_ptr<CudaBackend>;

    ~CudaBackend() override;
    CudaBackend(const CudaBackend&) = delete;
    auto operator=(const CudaBackend&) -> CudaBackend& = delete;
    CudaBackend(CudaBackend&&) = delete;
    auto operator=(CudaBackend&&) -> CudaBackend& = delete;

    auto render(const FrameJob& job) -> bool override;
    [[nodiscard]] auto supports_perturbation() const -> bool override;
    auto render_perturbation(const PerturbationFrameJob& job) -> bool override;
    [[nodiscard]] auto name() const -> const char* override;
    [[nodiscard]] auto device_name() const -> const char* override;
    [[nodiscard]] auto device_index() const -> int override;
    [[nodiscard]] auto supports_fp64() const -> bool override;
    [[nodiscard]] auto measure_fp64_ratio() -> double override;
    [[nodiscard]] auto tile_rows(int width, int height) const -> int override;
    [[nodiscard]] auto last_error() const -> const char* override;

private:
    struct Impl;
    explicit CudaBackend(std::unique_ptr<Impl> impl);

    std::unique_ptr<Impl> impl_;
};
