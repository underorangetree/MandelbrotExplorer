#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include "BlaTable.h"
#include "SeriesApproximation.h"

// Everything a non-CPU render backend needs for one frame. The core framework
// keeps ownership of the view (coordinates and color map); the backend only
// writes the requested outputs.
struct FrameJob {
    int width = 0;          // padded storage width (the kernels render whole blocks)
    int height = 0;
    int max_iterations = 0;
    bool float32 = false;   // coordinates below are float instead of double
    bool double_single = false; // GPU double-single direct path (r_data/i_data are double)
    const void* r_data = nullptr;
    const void* i_data = nullptr;
    const std::array<std::uint8_t, 3>* color_map = nullptr;
    std::uint8_t* color = nullptr;
    std::size_t color_stride = 0;
    std::int32_t* iterations = nullptr;
    std::size_t iterations_stride = 0;
    bool smooth_color = false;
    const std::atomic<bool>* cancelled = nullptr;
};

// One perturbed/BLA row band. The reference orbit and flattened BLA table are
// animation-wide and may be uploaded only once by a backend. `width` is the
// requested image width; `height` is the band height; the absolute first row is
// `first_row`, and `frame_height` is needed for row centering.
struct PerturbationFrameJob {
    int width = 0;
    int height = 0;
    int frame_height = 0;
    int first_row = 0;
    int max_iterations = 0;
    const double* reference_real = nullptr;
    const double* reference_imag = nullptr;
    int reference_points = 0;
    const mandelbrot::BlaEntry* entries = nullptr;
    int entry_count = 0;
    const std::int32_t* entry_offsets = nullptr; // length reference_points + 1
    const mandelbrot::SeriesApproximation* sa = nullptr;
    const mandelbrot::SecondaryReferenceOrbit* secondary_orbits = nullptr;
    int secondary_orbit_count = 0;
    // Optional legacy center offset for manually built orbits; HP orbits are
    // centered at the full parsed center and leave these zero.
    double center_low_real = 0.0;
    double center_low_imag = 0.0;
    double delta = 0.0;
    const std::array<std::uint8_t, 3>* color_map = nullptr;
    std::uint8_t* color = nullptr;
    std::size_t color_stride = 0;
    std::int32_t* iterations = nullptr;
    std::size_t iterations_stride = 0;
    bool smooth_color = false;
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
    // Optional perturbed/BLA path. Backends that return false from
    // supports_perturbation() (or fail render_perturbation) leave the frame to
    // the CPU BLA kernels.
    [[nodiscard]] virtual auto supports_perturbation() const -> bool { return false; }
    virtual auto render_perturbation(const PerturbationFrameJob& /*job*/) -> bool { return false; }
    [[nodiscard]] virtual auto name() const -> const char* = 0;
    [[nodiscard]] virtual auto device_name() const -> const char* { return name(); }
    // Physical device index selected by the backend; -1 for the CPU/unknown.
    [[nodiscard]] virtual auto device_index() const -> int { return -1; }
    [[nodiscard]] virtual auto supports_fp64() const -> bool { return true; }
    // Practical FP64/FP32 throughput ratio (1.0 = same speed). Backends may
    // measure this lazily; the default assumes no significant FP64 penalty.
    [[nodiscard]] virtual auto measure_fp64_ratio() -> double { return 1.0; }
    // Rows rendered per backend call. A backend returns a smaller band when a
    // full frame would exceed its device-memory budget; the framework then
    // calls render() once per band with sliced coordinates and outputs.
    [[nodiscard]] virtual auto tile_rows(int /*width*/, int height) const -> int { return height; }
    // Human-readable reason for the last failed render(); empty if none.
    [[nodiscard]] virtual auto last_error() const -> const char* { return ""; }
};
