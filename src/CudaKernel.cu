#include <cuda_runtime.h>

namespace {

template <typename Real>
__device__ __forceinline__ Real fma_real(Real a, Real b, Real c) {
    if constexpr (sizeof(Real) == sizeof(float)) {
        return __fmaf_rn(a, b, c);
    } else {
        return __fma_rn(a, b, c);
    }
}

// Mirrors the CPU scalar kernel (and the Vulkan shader) operation for
// operation. Each thread renders one pixel of the padded storage width.
template <typename Real>
__device__ __forceinline__ void mandelbrot_pixel(
    const Real* r_data,
    const Real* i_data,
    const unsigned int* color_map,
    unsigned char* colors,
    int* iterations_out,
    int width,
    int height,
    int max_iterations,
    int write_mask) {
    const int x = static_cast<int>(blockIdx.x * blockDim.x + threadIdx.x);
    const int y = static_cast<int>(blockIdx.y * blockDim.y + threadIdx.y);
    if (x >= width || y >= height) {
        return;
    }

    const Real ci = i_data[y];
    const Real y2 = ci * ci;
    const Real y2_over_4 = y2 * static_cast<Real>(0.25);
    const Real cr = r_data[x];
    const Real xq = cr - static_cast<Real>(0.25);
    const Real q = fma_real(xq, xq, y2);
    const bool in_cardioid = q * (q + xq) <= y2_over_4;
    const Real xp1 = cr + static_cast<Real>(1.0);
    const bool in_bulb = fma_real(xp1, xp1, y2) <= static_cast<Real>(1.0 / 16.0);

    int iter = 0;
    if (in_cardioid || in_bulb) {
        iter = max_iterations;
    } else {
        Real r = static_cast<Real>(0.0);
        Real i = static_cast<Real>(0.0);
        Real ri = static_cast<Real>(0.0);
        Real r2 = static_cast<Real>(0.0);
        Real i2 = static_cast<Real>(0.0);
        while (r2 + i2 < static_cast<Real>(4.0) && iter < max_iterations) {
            i = fma_real(static_cast<Real>(2.0), ri, ci);
            r = r2 + (cr - i2);
            i2 = i * i;
            r2 = r * r;
            ri = r * i;
            ++iter;
        }
    }

    const unsigned int index = static_cast<unsigned int>(y) * static_cast<unsigned int>(width) +
                               static_cast<unsigned int>(x);
    if ((write_mask & 1) != 0) {
        iterations_out[index] = iter;
    }
    if ((write_mask & 2) != 0) {
        const unsigned int color = color_map[iter];
        const unsigned int offset = index * 3U;
        colors[offset + 0] = static_cast<unsigned char>(color & 0xFFU);
        colors[offset + 1] = static_cast<unsigned char>((color >> 8U) & 0xFFU);
        colors[offset + 2] = static_cast<unsigned char>((color >> 16U) & 0xFFU);
    }
}

} // namespace

extern "C" __global__ void mandelbrot_f32(
    const float* r_data,
    const float* i_data,
    const unsigned int* color_map,
    unsigned char* colors,
    int* iterations,
    int width,
    int height,
    int max_iterations,
    int write_mask) {
    mandelbrot_pixel<float>(r_data, i_data, color_map, colors, iterations,
                            width, height, max_iterations, write_mask);
}

extern "C" __global__ void mandelbrot_f64(
    const double* r_data,
    const double* i_data,
    const unsigned int* color_map,
    unsigned char* colors,
    int* iterations,
    int width,
    int height,
    int max_iterations,
    int write_mask) {
    mandelbrot_pixel<double>(r_data, i_data, color_map, colors, iterations,
                             width, height, max_iterations, write_mask);
}
