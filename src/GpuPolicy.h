#pragma once
#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include "RenderBackend.h"

// Conservative GPU-vs-CPU perturbation policy. Consumer GPUs with slow FP64
// (for example 1/18 FP32 throughput) lose to the CPU BLA/SA kernels even at
// 8K; only fast-FP64 GPUs are selected automatically, and only for large
// frames where launch/readback overhead is amortized.
inline auto auto_gpu_perturbation_preferred(double fp64_ratio, int width, int height) -> bool {
    if (!(fp64_ratio >= 0.25) || width <= 0 || height <= 0) {
        return false;
    }
    const long long pixels = static_cast<long long>(width) * static_cast<long long>(height);
    if (fp64_ratio >= 0.5) {
        return pixels >= 3840LL * 2160LL;
    }
    return pixels >= 7680LL * 4320LL;
}

// Policy used by the CLI to decide whether a created GPU backend should render
// float64 frames. AUTO has no explicit target, so it silently falls back to the
// CPU when the device lacks FP64 or its FP64 throughput is much lower than
// FP32; an explicit request only warns and still uses the GPU.
enum class GpuPolicyAction { Use, FallBack, Unavailable };

struct GpuPolicyDecision {
    GpuPolicyAction action = GpuPolicyAction::Use;
    std::string message; // empty when no warning or error is needed
};

inline auto evaluate_gpu_float64(RenderBackend& backend, bool gpu_auto, bool gpu_requested)
    -> GpuPolicyDecision {
    if (!backend.supports_fp64()) {
        if (gpu_requested) {
            return {GpuPolicyAction::Unavailable,
                    std::format("GPU \"{}\" does not support float64. Use --backend cpu for float64,"
                                " or --precision float32 for GPU rendering.",
                                backend.device_name())};
        }
        return {GpuPolicyAction::FallBack, {}};
    }
    constexpr double slow_fp64_threshold = 1.0 / 8.0;
    const double ratio = backend.measure_fp64_ratio();
    if (ratio > 0.0 && ratio < slow_fp64_threshold) {
        const int divisor = std::max(1, static_cast<int>(std::lround(1.0 / ratio)));
        if (gpu_auto) {
            return {GpuPolicyAction::FallBack,
                    std::format("GPU FP64 throughput is about 1/{} of FP32; using the CPU for float64"
                                " (use --backend gpu to force).", divisor)};
        }
        return {GpuPolicyAction::Use,
                std::format("Warning: GPU FP64 throughput is about 1/{} of FP32 (measured);"
                            " float64 is usually faster with --backend cpu.", divisor)};
    }
    if (ratio <= 0.0) {
        if (gpu_auto) {
            return {GpuPolicyAction::FallBack,
                    "Could not measure GPU FP64 throughput; using the CPU for float64."};
        }
        return {GpuPolicyAction::Use,
                "Warning: could not measure GPU FP64 throughput;"
                " compare --backend cpu if float64 is slow."};
    }
    return {};
}
