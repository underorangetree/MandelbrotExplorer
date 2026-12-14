#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

// Everything a non-CPU render backend needs for one frame. The core framework
// keeps ownership of the view (coordinates and color map); the backend only
// writes the requested outputs.
struct FrameJob {
    int width = 0;          // padded storage width (the kernels render whole blocks)
    int height = 0;
    int max_iterations = 0;
    bool float32 = false;   // coordinates below are float instead of double
    const void* r_data = nullptr;
    const void* i_data = nullptr;
    const std::array<std::uint8_t, 3>* color_map = nullptr;
    std::uint8_t* color = nullptr;
    std::size_t color_stride = 0;
    std::int32_t* iterations = nullptr;
    std::size_t iterations_stride = 0;
    const std::atomic<bool>* cancelled = nullptr;
};

// Optional renderer for one frame. A backend may return false to ask the
// framework to fall back to the CPU kernels (for example when a GPU device is
// lost or a resource allocation failed); the CPU path then overwrites the
// whole frame.
class RenderBackend {
public:
    virtual ~RenderBackend() = default;
    virtual auto render(const FrameJob& job) -> bool = 0;
    [[nodiscard]] virtual auto name() const -> const char* = 0;
    [[nodiscard]] virtual auto device_name() const -> const char* { return name(); }
    [[nodiscard]] virtual auto supports_fp64() const -> bool { return true; }
    // Practical FP64/FP32 throughput ratio (1.0 = same speed). Backends may
    // measure this lazily; the default assumes no significant FP64 penalty.
    [[nodiscard]] virtual auto measure_fp64_ratio() -> double { return 1.0; }
    // Human-readable reason for the last failed render(); empty if none.
    [[nodiscard]] virtual auto last_error() const -> const char* { return ""; }
};
