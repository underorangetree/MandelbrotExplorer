#pragma once
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include "RenderBackend.h"
#ifdef MANDELBROT_EXPLORER_WITH_GPU
#include "VulkanBackend.h"
#endif
#ifdef MANDELBROT_EXPLORER_WITH_CUDA
#include "CudaBackend.h"
#endif

// Backend selection shared by the C ABI, video API and CLI/benchmark.
enum class BackendChoice : std::uint8_t { Cpu, Auto, Gpu, Vulkan, Cuda };

// Thrown when an explicitly requested GPU backend cannot be used; the C ABI
// maps it to MB_GPU_UNAVAILABLE and the CLI to ExitStatus::GpuUnavailable.
struct GpuUnavailableError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

inline auto backend_choice_name(BackendChoice choice) -> const char* {
    switch (choice) {
        case BackendChoice::Cpu: return "cpu";
        case BackendChoice::Auto: return "auto";
        case BackendChoice::Gpu: return "gpu";
        case BackendChoice::Vulkan: return "vulkan";
        case BackendChoice::Cuda: return "cuda";
    }
    return "unknown";
}

// Creates the requested backend. For Gpu/Auto, CUDA is tried before Vulkan.
// Returns nullptr for Cpu or when no requested backend is available; `error`
// then contains the reason. Auto callers should fall back to CPU.
inline auto create_backend(BackendChoice choice, std::string& error,
                           [[maybe_unused]] int device_index = -1)
    -> std::unique_ptr<RenderBackend> {
#ifdef MANDELBROT_EXPLORER_WITH_CUDA
    if (choice == BackendChoice::Cuda || choice == BackendChoice::Gpu || choice == BackendChoice::Auto) {
        std::string cuda_error;
        if (auto cuda = CudaBackend::create_with_error(device_index, cuda_error)) {
            return cuda;
        }
        if (choice == BackendChoice::Cuda) {
            error = cuda_error;
            return nullptr;
        }
        error = cuda_error;
    }
#endif
#ifdef MANDELBROT_EXPLORER_WITH_GPU
    if (choice == BackendChoice::Vulkan || choice == BackendChoice::Gpu || choice == BackendChoice::Auto) {
        std::string vulkan_error;
        if (auto vulkan = VulkanBackend::create_with_error(device_index, vulkan_error)) {
            return vulkan;
        }
        error = vulkan_error;
        return nullptr;
    }
#endif
    if (error.empty()) {
        switch (choice) {
            case BackendChoice::Cuda:
                error = "the CUDA backend was not built (configure with -DMANDELBROT_EXPLORER_WITH_CUDA=ON)";
                break;
            case BackendChoice::Vulkan:
                error = "the Vulkan backend was not built (configure with -DMANDELBROT_EXPLORER_WITH_GPU=ON)";
                break;
            case BackendChoice::Gpu:
            case BackendChoice::Auto:
                error = "no GPU backend is available";
                break;
            case BackendChoice::Cpu:
                break;
        }
    }
    return nullptr;
}
