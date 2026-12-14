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

struct BlaEntryGpu {
    int start;
    int length;
    double a_real;
    double a_imag;
    double b_real;
    double b_imag;
    double radius;
};

__device__ __forceinline__ void bla_direct_finish(
    double zr, double zi, double cr, double ci, int& iter, int max_iterations) {
    while (iter < max_iterations && zr * zr + zi * zi < 4.0) {
        const double zr2 = zr * zr;
        const double zi2 = zi * zi;
        zi = __fma_rn(2.0 * zr, zi, ci);
        zr = zr2 - zi2 + cr;
        ++iter;
    }
}

// Per-pixel BLA perturbation. Each thread resolves its own block sequence, so
// neighboring pixels may diverge; glitched pixels finish with direct double
// iteration. This mirrors the CPU scalar BLA kernel.
extern "C" __global__ void mandelbrot_bla_f64(
    const double* z_real,
    const double* z_imag,
    const BlaEntryGpu* entries,
    const int* entry_offsets,
    const unsigned int* color_map,
    unsigned char* colors,
    int* iterations_out,
    int width,
    int height,
    int frame_height,
    int first_row,
    int max_iterations,
    int reference_points,
    double center_low_real,
    double center_low_imag,
    double delta,
    double glitch_g,
    int write_mask) {
    const int x = static_cast<int>(blockIdx.x * blockDim.x + threadIdx.x);
    const int y = static_cast<int>(blockIdx.y * blockDim.y + threadIdx.y);
    if (x >= width || y >= height) {
        return;
    }
    const int row = first_row + y;
    const double dc_real =
        center_low_real + static_cast<double>(x - width / 2) * delta;
    const double dc_imag =
        center_low_imag + static_cast<double>(row - frame_height / 2) * delta;

    double dzr = 0.0;
    double dzi = 0.0;
    int iter = 0;
    while (iter < max_iterations) {
        if (iter + 1 >= reference_points) {
            break;
        }
        if (iter > 0) {
            const double zr = z_real[iter] + dzr;
            const double zi = z_imag[iter] + dzi;
            const double magnitude = __fma_rn(zr, zr, zi * zi);
            if (magnitude >= 4.0) {
                break;
            }
            const double ref_real = z_real[iter];
            const double ref_imag = z_imag[iter];
            const double ref_magnitude = ref_real * ref_real + ref_imag * ref_imag;
            if (magnitude < glitch_g * ref_magnitude) {
                const double cr = z_real[1] + dc_real;
                const double ci = z_imag[1] + dc_imag;
                bla_direct_finish(zr, zi, cr, ci, iter, max_iterations);
                break;
            }
        }

        bool skipped = false;
        const int begin = entry_offsets[iter];
        const int end = entry_offsets[iter + 1];
        for (int index = begin; index < end; ++index) {
            const BlaEntryGpu entry = entries[index];
            if (iter + entry.length > max_iterations) {
                continue;
            }
            if (dzr * dzr + dzi * dzi >= entry.radius * entry.radius) {
                continue;
            }
            const double new_r =
                (entry.a_real * dzr - entry.a_imag * dzi) +
                (entry.b_real * dc_real - entry.b_imag * dc_imag);
            const double new_i =
                (entry.a_real * dzi + entry.a_imag * dzr) +
                (entry.b_real * dc_imag + entry.b_imag * dc_real);
            const int next_iter = iter + entry.length;
            const double escaped_r = z_real[next_iter] + new_r;
            const double escaped_i = z_imag[next_iter] + new_i;
            if (__fma_rn(escaped_r, escaped_r, escaped_i * escaped_i) >= 4.0) {
                break;
            }
            dzr = new_r;
            dzi = new_i;
            iter = next_iter;
            skipped = true;
            break;
        }
        if (skipped) {
            continue;
        }

        const double two_zr = 2.0 * z_real[iter];
        const double two_zi = 2.0 * z_imag[iter];
        double next_dzr = __fma_rn(two_zr, dzr, dc_real);
        next_dzr = __fma_rn(-two_zi, dzi, next_dzr);
        next_dzr = __fma_rn(dzr, dzr, next_dzr);
        next_dzr = __fma_rn(-dzi, dzi, next_dzr);
        double next_dzi = __fma_rn(two_zr, dzi, dc_imag);
        next_dzi = __fma_rn(two_zi, dzr, next_dzi);
        next_dzi = __fma_rn(2.0 * dzr, dzi, next_dzi);
        dzr = next_dzr;
        dzi = next_dzi;
        ++iter;
    }

    const unsigned int index =
        static_cast<unsigned int>(y) * static_cast<unsigned int>(width) +
        static_cast<unsigned int>(x);
    if ((write_mask & 1) != 0) {
        iterations_out[index] = iter;
    }
    if ((write_mask & 2) != 0) {
        const unsigned int color = color_map[iter];
        const unsigned int offset = index * 3U;
        colors[offset + 0U] = static_cast<unsigned char>(color & 0xFFU);
        colors[offset + 1U] = static_cast<unsigned char>((color >> 8U) & 0xFFU);
        colors[offset + 2U] = static_cast<unsigned char>((color >> 16U) & 0xFFU);
    }
}
