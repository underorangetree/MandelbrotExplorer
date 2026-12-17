#include <cuda_runtime.h>
#include "SecondaryReferenceGpu.h"
#include "SeriesApproximationGpu.h"

namespace {

template <typename Real>
__device__ __forceinline__ Real fma_real(Real a, Real b, Real c) {
    if constexpr (sizeof(Real) == sizeof(float)) {
        return __fmaf_rn(a, b, c);
    } else {
        return __fma_rn(a, b, c);
    }
}

__device__ __forceinline__ unsigned int cuda_color_for_pixel(
    const unsigned int* color_map,
    int max_iterations,
    int iter,
    double escape_r2,
    bool smooth) {
    if (!smooth || iter >= max_iterations) {
        return color_map[iter];
    }
    double value = escape_r2;
    if (!(value >= 4.0)) {
        value = 4.0;
    } else if (value > 256.0) {
        value = 256.0;
    }
    const double scaled = (value - 4.0) * (512.0 / 252.0);
    int table_index = static_cast<int>(scaled);
    if (table_index >= 512) {
        table_index = 511;
    }
    if (table_index < 0) {
        table_index = 0;
    }
    const double fraction = scaled - static_cast<double>(table_index);
    const unsigned int table_base =
        static_cast<unsigned int>(max_iterations + 1 + table_index);
    const double a = static_cast<double>(__uint_as_float(color_map[table_base]));
    const double b = static_cast<double>(__uint_as_float(color_map[table_base + 1U]));
    const double correction = a + ((b - a) * fraction);
    const double max_position =
        max_iterations > 1 ? static_cast<double>(max_iterations - 1) : 0.0;
    double position = static_cast<double>(iter) + correction;
    if (!(position >= 0.0)) {
        position = 0.0;
    } else if (position > max_position) {
        position = max_position;
    }
    int index = static_cast<int>(position);
    if (index >= max_iterations) {
        index = max_iterations - 1;
    }
    if (index < 0) {
        index = 0;
    }
    const int next = index + 1 < max_iterations ? index + 1 : index;
    const double t = position - static_cast<double>(index);
    const unsigned int ca = color_map[index];
    const unsigned int cb = color_map[next];
    unsigned int result = 0U;
    for (int shift = 0; shift < 24; shift += 8) {
        const double av = static_cast<double>((ca >> shift) & 255U);
        const double bv = static_cast<double>((cb >> shift) & 255U);
        int rounded = static_cast<int>(av + ((bv - av) * t) + 0.5);
        if (rounded < 0) {
            rounded = 0;
        } else if (rounded > 255) {
            rounded = 255;
        }
        result |= static_cast<unsigned int>(rounded) << shift;
    }
    return result;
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
    Real escape_r2 = static_cast<Real>(0.0);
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
        escape_r2 = r2 + i2;
    }

    const unsigned int index = static_cast<unsigned int>(y) * static_cast<unsigned int>(width) +
                               static_cast<unsigned int>(x);
    if ((write_mask & 1) != 0) {
        iterations_out[index] = iter;
    }
    if ((write_mask & 2) != 0) {
        const unsigned int color = cuda_color_for_pixel(
            color_map, max_iterations, iter, static_cast<double>(escape_r2),
            (write_mask & 4) != 0);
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

struct DsFloat {
    float hi;
    float lo;
};

__device__ __forceinline__ DsFloat ds_add(DsFloat a, DsFloat b) {
    const float s = a.hi + b.hi;
    const float v = s - a.hi;
    const float e = (a.hi - (s - v)) + (b.hi - v) + a.lo + b.lo;
    const float hi = s + e;
    return {hi, e - (hi - s)};
}

__device__ __forceinline__ DsFloat ds_sub(DsFloat a, DsFloat b) {
    return ds_add(a, {-b.hi, -b.lo});
}

__device__ __forceinline__ DsFloat ds_mul(DsFloat a, DsFloat b) {
    const float p = a.hi * b.hi;
    float e = __fmaf_rn(a.hi, b.hi, -p);
    e += a.hi * b.lo + a.lo * b.hi;
    const float hi = p + e;
    return {hi, e - (hi - p)};
}

__device__ __forceinline__ float ds_value(DsFloat a) {
    return a.hi + a.lo;
}

extern "C" __global__ void mandelbrot_ds(
    const float2* r_data,
    const float2* i_data,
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
    const DsFloat ci{i_data[y].x, i_data[y].y};
    const DsFloat cr{r_data[x].x, r_data[x].y};
    const DsFloat y2 = ds_mul(ci, ci);
    const DsFloat y2_over_4 = ds_mul(y2, DsFloat{0.25F, 0.0F});
    const DsFloat xq = ds_add(cr, DsFloat{-0.25F, 0.0F});
    const DsFloat q = ds_add(ds_mul(xq, xq), y2);
    const bool in_cardioid =
        ds_value(ds_mul(q, ds_add(q, xq))) <= ds_value(y2_over_4);
    const DsFloat xp1 = ds_add(cr, DsFloat{1.0F, 0.0F});
    const bool in_bulb =
        ds_value(ds_add(ds_mul(xp1, xp1), y2)) <= 0.0625F;
    int iter = 0;
    double escape_r2 = 0.0;
    if (in_cardioid || in_bulb) {
        iter = max_iterations;
    } else {
        DsFloat r{0.0F, 0.0F};
        DsFloat i{0.0F, 0.0F};
        DsFloat ri{0.0F, 0.0F};
        DsFloat r2{0.0F, 0.0F};
        DsFloat i2{0.0F, 0.0F};
        while (ds_value(ds_add(r2, i2)) < 4.0F && iter < max_iterations) {
            i = ds_add(ds_mul(DsFloat{2.0F, 0.0F}, ri), ci);
            r = ds_add(ds_sub(r2, i2), cr);
            i2 = ds_mul(i, i);
            r2 = ds_mul(r, r);
            ri = ds_mul(r, i);
            ++iter;
        }
        escape_r2 = static_cast<double>(ds_value(ds_add(r2, i2)));
    }
    const unsigned int index =
        static_cast<unsigned int>(y) * static_cast<unsigned int>(width) +
        static_cast<unsigned int>(x);
    if ((write_mask & 1) != 0) {
        iterations_out[index] = iter;
    }
    if ((write_mask & 2) != 0) {
        const unsigned int color = cuda_color_for_pixel(
            color_map, max_iterations, iter, escape_r2, (write_mask & 4) != 0);
        const unsigned int offset = index * 3U;
        colors[offset + 0] = static_cast<unsigned char>(color & 0xFFU);
        colors[offset + 1] = static_cast<unsigned char>((color >> 8U) & 0xFFU);
        colors[offset + 2] = static_cast<unsigned char>((color >> 16U) & 0xFFU);
    }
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
    double zr, double zi, double cr, double ci, int& iter, int max_iterations,
    double& escape_r2) {
    while (iter < max_iterations &&
           __dadd_rn(__dmul_rn(zr, zr), __dmul_rn(zi, zi)) < 4.0) {
        const double zr2 = __dmul_rn(zr, zr);
        const double zi2 = __dmul_rn(zi, zi);
        zi = __dadd_rn(__dmul_rn(__dmul_rn(2.0, zr), zi), ci);
        zr = __dadd_rn(__dsub_rn(zr2, zi2), cr);
        ++iter;
    }
    if (iter < max_iterations) {
        escape_r2 = __dadd_rn(__dmul_rn(zr, zr), __dmul_rn(zi, zi));
    }
}

__device__ __forceinline__ int run_secondary_reference(
    const mandelbrot::SecondaryReferencePointGpu* points,
    const mandelbrot::SecondaryReferenceInfoGpu* infos,
    int index,
    double dc_real,
    double dc_imag,
    int max_iterations,
    double glitch_g,
    double& escape_r2) {
    escape_r2 = 0.0;
    const mandelbrot::SecondaryReferenceInfoGpu info = infos[index];
    if (info.points <= max_iterations) {
        return -1;
    }
    double dzr = 0.0;
    double dzi = 0.0;
    int iter = 0;
    while (iter < max_iterations) {
        const mandelbrot::SecondaryReferencePointGpu point = points[info.base + iter];
        const double zr = point.real + dzr;
        const double zi = point.imag + dzi;
        const double magnitude =
            __dadd_rn(__dmul_rn(zr, zr), __dmul_rn(zi, zi));
        if (magnitude >= 4.0) {
            escape_r2 = magnitude;
            break;
        }
        if (iter > 0) {
            const double ref_magnitude =
                __dadd_rn(__dmul_rn(point.real, point.real),
                          __dmul_rn(point.imag, point.imag));
            if (magnitude < glitch_g * ref_magnitude) {
                return -1;
            }
        }
        if (iter + 1 >= info.points) {
            return -1;
        }
        const double two_zr = 2.0 * point.real;
        const double two_zi = 2.0 * point.imag;
        double next_r = __fma_rn(two_zr, dzr, dc_real);
        next_r = __fma_rn(-two_zi, dzi, next_r);
        next_r = __fma_rn(dzr, dzr, next_r);
        next_r = __fma_rn(-dzi, dzi, next_r);
        double next_i = __fma_rn(two_zr, dzi, dc_imag);
        next_i = __fma_rn(two_zi, dzr, next_i);
        next_i = __fma_rn(2.0 * dzr, dzi, next_i);
        dzr = next_r;
        dzi = next_i;
        ++iter;
    }
    return iter;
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
    const mandelbrot::SecondaryReferencePointGpu* secondary_points,
    const mandelbrot::SecondaryReferenceInfoGpu* secondary_infos,
    int secondary_count,
    double center_low_real,
    double center_low_imag,
    double delta,
    double glitch_g,
    const mandelbrot::SeriesApproximationGpu* sa,
    int write_mask) {
    const int x = static_cast<int>(blockIdx.x * blockDim.x + threadIdx.x);
    const int y = static_cast<int>(blockIdx.y * blockDim.y + threadIdx.y);
    if (x >= width || y >= height) {
        return;
    }
    const int row = first_row + y;
    const double dc_real =
        __dadd_rn(center_low_real,
                  __dmul_rn(static_cast<double>(x - width / 2), delta));
    const double dc_imag =
        __dadd_rn(center_low_imag,
                  __dmul_rn(static_cast<double>(row - frame_height / 2), delta));

    double dzr = 0.0;
    double dzi = 0.0;
    int iter = 0;
    double escape_r2 = 0.0;
    if (sa != nullptr && sa->skip_iterations >= 1 && sa->term_count > 0 &&
        sa->skip_iterations < max_iterations && sa->skip_iterations < reference_points) {
        const int skip = sa->skip_iterations;
        const int terms = sa->term_count < mandelbrot::gpu_series_max_terms
            ? sa->term_count : mandelbrot::gpu_series_max_terms;
        double wr = sa->coeff_real[terms - 1];
        double wi = sa->coeff_imag[terms - 1];
        for (int index = terms - 2; index >= 0; --index) {
            const double next_r = __dadd_rn(
                __dsub_rn(__dmul_rn(wr, dc_real), __dmul_rn(wi, dc_imag)),
                sa->coeff_real[index]);
            const double next_i = __dadd_rn(
                __dadd_rn(__dmul_rn(wr, dc_imag), __dmul_rn(wi, dc_real)),
                sa->coeff_imag[index]);
            wr = next_r;
            wi = next_i;
        }
        const double w_real =
            __dsub_rn(__dmul_rn(wr, dc_real), __dmul_rn(wi, dc_imag));
        const double w_imag =
            __dadd_rn(__dmul_rn(wr, dc_imag), __dmul_rn(wi, dc_real));
        const double zr = z_real[skip] + w_real;
        const double zi = z_imag[skip] + w_imag;
        if (__dadd_rn(__dmul_rn(zr, zr), __dmul_rn(zi, zi)) < 4.0) {
            dzr = w_real;
            dzi = w_imag;
            iter = skip;
        }
    }
    while (iter < max_iterations) {
        if (iter + 1 >= reference_points) {
            break;
        }
        if (iter > 0) {
            const double zr = z_real[iter] + dzr;
            const double zi = z_imag[iter] + dzi;
            const double magnitude =
                __dadd_rn(__dmul_rn(zr, zr), __dmul_rn(zi, zi));
            if (magnitude >= 4.0) {
                escape_r2 = magnitude;
                break;
            }
            const double ref_real = z_real[iter];
            const double ref_imag = z_imag[iter];
            const double ref_magnitude =
                __dadd_rn(__dmul_rn(ref_real, ref_real), __dmul_rn(ref_imag, ref_imag));
            if (magnitude < glitch_g * ref_magnitude) {
                int resolved = -1;
                for (int index = 0; index < secondary_count; ++index) {
                    const mandelbrot::SecondaryReferenceInfoGpu info = secondary_infos[index];
                    double secondary_r2 = 0.0;
                    resolved = run_secondary_reference(
                        secondary_points, secondary_infos, index,
                        dc_real - info.offset_real, dc_imag - info.offset_imag,
                        max_iterations, glitch_g, secondary_r2);
                    if (resolved >= 0) {
                        escape_r2 = secondary_r2;
                        break;
                    }
                }
                if (resolved >= 0) {
                    iter = resolved;
                    break;
                }
                const double cr = z_real[1] + dc_real;
                const double ci = z_imag[1] + dc_imag;
                bla_direct_finish(zr, zi, cr, ci, iter, max_iterations, escape_r2);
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
            if (__dadd_rn(__dmul_rn(dzr, dzr), __dmul_rn(dzi, dzi)) >=
                entry.radius * entry.radius) {
                continue;
            }
            const double new_r = __dadd_rn(
                __dsub_rn(__dmul_rn(entry.a_real, dzr), __dmul_rn(entry.a_imag, dzi)),
                __dsub_rn(__dmul_rn(entry.b_real, dc_real), __dmul_rn(entry.b_imag, dc_imag)));
            const double new_i = __dadd_rn(
                __dadd_rn(__dmul_rn(entry.a_real, dzi), __dmul_rn(entry.a_imag, dzr)),
                __dadd_rn(__dmul_rn(entry.b_real, dc_imag), __dmul_rn(entry.b_imag, dc_real)));
            const int next_iter = iter + entry.length;
            const double escaped_r = z_real[next_iter] + new_r;
            const double escaped_i = z_imag[next_iter] + new_i;
            if (__dadd_rn(__dmul_rn(escaped_r, escaped_r),
                           __dmul_rn(escaped_i, escaped_i)) >= 4.0) {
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
        const unsigned int color = cuda_color_for_pixel(
            color_map, max_iterations, iter, escape_r2, (write_mask & 4) != 0);
        const unsigned int offset = index * 3U;
        colors[offset + 0U] = static_cast<unsigned char>(color & 0xFFU);
        colors[offset + 1U] = static_cast<unsigned char>((color >> 8U) & 0xFFU);
        colors[offset + 2U] = static_cast<unsigned char>((color >> 16U) & 0xFFU);
    }
}
