#pragma once

namespace mandelbrot {

inline constexpr int gpu_series_max_terms = 8;

// Plain layout shared with the Vulkan shader (GLSL std430) and the CUDA kernel.
// Keep the fields in this order: two ints, then the two coefficient arrays.
struct SeriesApproximationGpu {
    int skip_iterations = 0;
    int term_count = 0;
    double coeff_real[gpu_series_max_terms]{};
    double coeff_imag[gpu_series_max_terms]{};
};

static_assert(sizeof(SeriesApproximationGpu) == 8 + 2 * gpu_series_max_terms * sizeof(double),
              "SeriesApproximationGpu layout must match the GPU shaders/kernels");

} // namespace mandelbrot
