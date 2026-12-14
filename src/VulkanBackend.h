#pragma once
#include <memory>
#include <string>
#include "RenderBackend.h"

// Optional Vulkan compute backend. It is compiled only when
// MANDELBROT_EXPLORER_WITH_GPU is ON and lives in a separate library so the
// core stays free of Vulkan/OpenCV dependencies.
class VulkanBackend final : public RenderBackend {
public:
    // Picks a compute-capable GPU (discrete preferred). `device_index` forces a
    // physical-device index; -1 uses MB_GPU_DEVICE when set, then the default
    // preference. Returns nullptr when Vulkan is unavailable; last_error() of a
    // temporary object is not accessible, so use create_with_error() when the
    // reason must be reported.
    static auto create(int device_index = -1) -> std::unique_ptr<VulkanBackend>;
    static auto create_with_error(int device_index, std::string& error) -> std::unique_ptr<VulkanBackend>;

    ~VulkanBackend() override;
    VulkanBackend(const VulkanBackend&) = delete;
    auto operator=(const VulkanBackend&) -> VulkanBackend& = delete;
    VulkanBackend(VulkanBackend&&) = delete;
    auto operator=(VulkanBackend&&) -> VulkanBackend& = delete;

    auto render(const FrameJob& job) -> bool override;
    [[nodiscard]] auto supports_perturbation() const -> bool override;
    auto render_perturbation(const PerturbationFrameJob& job) -> bool override;
    [[nodiscard]] auto name() const -> const char* override;

    [[nodiscard]] auto device_name() const -> const char* override;
    [[nodiscard]] auto device_index() const -> int override;
    [[nodiscard]] auto supports_fp64() const -> bool override;
    [[nodiscard]] auto is_discrete_gpu() const -> bool;
    [[nodiscard]] auto tile_rows(int width, int height) const -> int override;
    // Measures the practical FP64/FP32 throughput ratio with a small GPU
    // microbenchmark. Returns 0 when FP64 is unsupported. Cached per backend.
    [[nodiscard]] auto measure_fp64_ratio() -> double override;
    [[nodiscard]] auto last_error() const -> const char* override;

private:
    struct Impl;
    explicit VulkanBackend(std::unique_ptr<Impl> impl);

    std::unique_ptr<Impl> impl_;
};
