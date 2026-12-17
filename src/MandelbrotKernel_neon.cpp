#include <array>
#include <cstdint>
#include <arm_neon.h>
#include "MandelbrotKernel.h"

namespace {
constexpr int simd_size = 2;
constexpr int simd_size_f32 = 4;
constexpr int chain_count = 2;
constexpr int iteration_check_period = 2;
}

template <bool Smooth>
void render_row_neon_impl(const RowContext& context) {
    const int x_begin = context.x_begin;
    const int x_end = context.x_end;
    const int max_iterations = context.max_iterations;
    const std::array<uint8_t, 3>* const color_map = context.color_map;
    uint8_t* const row_ptr = context.row_ptr;
    std::int32_t* const iteration_out = context.iterations;
    const double* const r_data = context.r_data;
    alignas(16) int64_t iterations_a[simd_size];
    alignas(16) int64_t iterations_b[simd_size];
    alignas(16) double escape_a[simd_size];
    alignas(16) double escape_b[simd_size];
    const float64x2_t y_vec = vdupq_n_f64(context.ci);
    const float64x2_t zeros = vdupq_n_f64(0.0);
    const float64x2_t sixteenth = vdupq_n_f64(1.0 / 16.0);
    const float64x2_t quarter = vdupq_n_f64(0.25);
    const float64x2_t ones = vdupq_n_f64(1.0);
    const float64x2_t twos = vdupq_n_f64(2.0);
    const float64x2_t fours = vdupq_n_f64(4.0);
    const float64x2_t y2 = vmulq_f64(y_vec, y_vec);
    const float64x2_t y2_over_4 = vmulq_f64(y2, quarter);
    const uint64x2_t max_iter_vec = vdupq_n_u64(static_cast<uint64_t>(max_iterations));
    for (int x = x_begin; x < x_end; x += chain_count * simd_size) {
        const float64x2_t x_vec_a = vld1q_f64(r_data + x);
        const float64x2_t x_vec_b = vld1q_f64(r_data + x + simd_size);
        // Skip points inside the main cardioid or the period-2 bulb up front.
        uint64x2_t skip_a;
        uint64x2_t skip_b;
        uint64x2_t continue_a;
        uint64x2_t continue_b;
        {
            const float64x2_t xq = vsubq_f64(x_vec_a, quarter);
            const float64x2_t q = vmlaq_f64(y2, xq, xq);
            const uint64x2_t in_cardioid = vcleq_f64(vmulq_f64(q, vaddq_f64(q, xq)), y2_over_4);
            const float64x2_t xp1 = vaddq_f64(x_vec_a, ones);
            const uint64x2_t in_bulb = vcleq_f64(vmlaq_f64(y2, xp1, xp1), sixteenth);
            skip_a = vorrq_u64(in_cardioid, in_bulb);
            continue_a = vceqq_u64(skip_a, vdupq_n_u64(0));
        }
        {
            const float64x2_t xq = vsubq_f64(x_vec_b, quarter);
            const float64x2_t q = vmlaq_f64(y2, xq, xq);
            const uint64x2_t in_cardioid = vcleq_f64(vmulq_f64(q, vaddq_f64(q, xq)), y2_over_4);
            const float64x2_t xp1 = vaddq_f64(x_vec_b, ones);
            const uint64x2_t in_bulb = vcleq_f64(vmlaq_f64(y2, xp1, xp1), sixteenth);
            skip_b = vorrq_u64(in_cardioid, in_bulb);
            continue_b = vceqq_u64(skip_b, vdupq_n_u64(0));
        }
        uint64x2_t iteration_vec_a = vbicq_u64(max_iter_vec, continue_a);
        uint64x2_t iteration_vec_b = vbicq_u64(max_iter_vec, continue_b);
        // Only the squares are carried between iterations; r and i are derived
        // from them. The escape test is recomputed every iteration instead of
        // accumulating a mask: for |c| <= 2 a lane that escaped (|z| >= 2) can
        // never fall back inside, so its counter stops on its own. Skipped
        // lanes start with all-ones bits (NaN) in their real square so they
        // never pass the comparison and keep the max_iterations value
        // preloaded in their counter.
        float64x2_t r2_a = vreinterpretq_f64_u64(skip_a);
        float64x2_t i2_a = zeros;
        float64x2_t ri_a = zeros;
        float64x2_t r2_b = vreinterpretq_f64_u64(skip_b);
        float64x2_t i2_b = zeros;
        float64x2_t ri_b = zeros;
        [[maybe_unused]] float64x2_t escape_mag_a = zeros;
        [[maybe_unused]] float64x2_t escape_mag_b = zeros;
        for (int iter = 0; iter < max_iterations; ++iter) {
            const uint64x2_t alive_a = vcltq_f64(vaddq_f64(r2_a, i2_a), fours);
            const uint64x2_t alive_b = vcltq_f64(vaddq_f64(r2_b, i2_b), fours);
            if ((iter % iteration_check_period) == 0 &&
                vaddvq_u64(alive_a) == 0 && vaddvq_u64(alive_b) == 0)
                break;
            iteration_vec_a = vsubq_u64(iteration_vec_a, alive_a);
            iteration_vec_b = vsubq_u64(iteration_vec_b, alive_b);
            // vec a
            const float64x2_t i_a = vfmaq_f64(y_vec, ri_a, twos);
            const float64x2_t r_a = vaddq_f64(r2_a, vsubq_f64(x_vec_a, i2_a));
            i2_a = vmulq_f64(i_a, i_a);
            r2_a = vmulq_f64(r_a, r_a);
            ri_a = vmulq_f64(r_a, i_a);
            // vec b
            const float64x2_t i_b = vfmaq_f64(y_vec, ri_b, twos);
            const float64x2_t r_b = vaddq_f64(r2_b, vsubq_f64(x_vec_b, i2_b));
            i2_b = vmulq_f64(i_b, i_b);
            r2_b = vmulq_f64(r_b, r_b);
            ri_b = vmulq_f64(r_b, i_b);
            if constexpr (Smooth) {
                const float64x2_t mag_a = vaddq_f64(r2_a, i2_a);
                const float64x2_t mag_b = vaddq_f64(r2_b, i2_b);
                const uint64x2_t escaped_a = vandq_u64(alive_a, vcgeq_f64(mag_a, fours));
                const uint64x2_t escaped_b = vandq_u64(alive_b, vcgeq_f64(mag_b, fours));
                escape_mag_a = vbslq_f64(escaped_a, mag_a, escape_mag_a);
                escape_mag_b = vbslq_f64(escaped_b, mag_b, escape_mag_b);
            }
        }
        vst1q_s64(iterations_a, vreinterpretq_s64_u64(iteration_vec_a));
        vst1q_s64(iterations_b, vreinterpretq_s64_u64(iteration_vec_b));
        if constexpr (Smooth) {
            vst1q_f64(escape_a, escape_mag_a);
            vst1q_f64(escape_b, escape_mag_b);
        }
        if (iteration_out != nullptr) {
            if (context.output_columns == nullptr) {
                for (int dx = 0; dx < simd_size; ++dx) {
                    iteration_out[x + dx] = static_cast<std::int32_t>(iterations_a[dx]);
                    iteration_out[x + simd_size + dx] = static_cast<std::int32_t>(iterations_b[dx]);
                }
            } else {
                for (int dx = 0; dx < simd_size; ++dx) {
                    const int output_a = context.output_columns[x + dx];
                    if (output_a >= 0) {
                        iteration_out[output_a] = static_cast<std::int32_t>(iterations_a[dx]);
                    }
                    const int output_b = context.output_columns[x + simd_size + dx];
                    if (output_b >= 0) {
                        iteration_out[output_b] = static_cast<std::int32_t>(iterations_b[dx]);
                    }
                }
            }
        }
        if (row_ptr != nullptr) {
            if constexpr (Smooth) {
                if (context.output_columns == nullptr) {
                    for (int dx = 0; dx < simd_size; ++dx) {
                        uint8_t* const pixel_ptr = row_ptr + (x + dx) * 3;
                        mandelbrot::write_pixel_color(
                            pixel_ptr, color_map, max_iterations,
                            static_cast<int>(iterations_a[dx]), escape_a[dx], true);
                    }
                    for (int dx = 0; dx < simd_size; ++dx) {
                        uint8_t* const pixel_ptr = row_ptr + (x + simd_size + dx) * 3;
                        mandelbrot::write_pixel_color(
                            pixel_ptr, color_map, max_iterations,
                            static_cast<int>(iterations_b[dx]), escape_b[dx], true);
                    }
                } else {
                    for (int dx = 0; dx < simd_size; ++dx) {
                        const int output_a = context.output_columns[x + dx];
                        if (output_a >= 0) {
                            uint8_t* const pixel_ptr = row_ptr + output_a * 3;
                            mandelbrot::write_pixel_color(
                                pixel_ptr, color_map, max_iterations,
                                static_cast<int>(iterations_a[dx]), escape_a[dx], true);
                        }
                        const int output_b = context.output_columns[x + simd_size + dx];
                        if (output_b >= 0) {
                            uint8_t* const pixel_ptr = row_ptr + output_b * 3;
                            mandelbrot::write_pixel_color(
                                pixel_ptr, color_map, max_iterations,
                                static_cast<int>(iterations_b[dx]), escape_b[dx], true);
                        }
                    }
                }
            } else {
                if (context.output_columns == nullptr) {
                    for (int dx = 0; dx < simd_size; ++dx) {
                        uint8_t* const pixel_ptr = row_ptr + (x + dx) * 3;
                        int64_t iter = iterations_a[dx];
                        pixel_ptr[0] = color_map[iter][0];
                        pixel_ptr[1] = color_map[iter][1];
                        pixel_ptr[2] = color_map[iter][2];
                    }
                    for (int dx = 0; dx < simd_size; ++dx) {
                        uint8_t* const pixel_ptr = row_ptr + (x + simd_size + dx) * 3;
                        int64_t iter = iterations_b[dx];
                        pixel_ptr[0] = color_map[iter][0];
                        pixel_ptr[1] = color_map[iter][1];
                        pixel_ptr[2] = color_map[iter][2];
                    }
                } else {
                    for (int dx = 0; dx < simd_size; ++dx) {
                        const int output_a = context.output_columns[x + dx];
                        if (output_a >= 0) {
                            uint8_t* const pixel_ptr = row_ptr + output_a * 3;
                            int64_t iter = iterations_a[dx];
                            pixel_ptr[0] = color_map[iter][0];
                            pixel_ptr[1] = color_map[iter][1];
                            pixel_ptr[2] = color_map[iter][2];
                        }
                        const int output_b = context.output_columns[x + simd_size + dx];
                        if (output_b >= 0) {
                            uint8_t* const pixel_ptr = row_ptr + output_b * 3;
                            int64_t iter = iterations_b[dx];
                            pixel_ptr[0] = color_map[iter][0];
                            pixel_ptr[1] = color_map[iter][1];
                            pixel_ptr[2] = color_map[iter][2];
                        }
                    }
                }
            }
        }
    }
}

void render_row_neon(const RowContext& context) {
    if (context.smooth_color && context.row_ptr != nullptr) {
        render_row_neon_impl<true>(context);
    } else {
        render_row_neon_impl<false>(context);
    }
}

// Float32 variant: same structure as the float64 kernel, with four lanes per
// chain (two chains, eight columns per iteration).
template <bool Smooth>
void render_row_neon_f32_impl(const RowContextF& context) {
    const int x_begin = context.x_begin;
    const int x_end = context.x_end;
    const int max_iterations = context.max_iterations;
    const std::array<uint8_t, 3>* const color_map = context.color_map;
    uint8_t* const row_ptr = context.row_ptr;
    std::int32_t* const iteration_out = context.iterations;
    const float* const r_data = context.r_data;
    alignas(16) uint32_t iterations_a[simd_size_f32];
    alignas(16) uint32_t iterations_b[simd_size_f32];
    alignas(16) float escape_a[simd_size_f32];
    alignas(16) float escape_b[simd_size_f32];
    const float32x4_t y_vec = vdupq_n_f32(context.ci);
    const float32x4_t zeros = vdupq_n_f32(0.0F);
    const float32x4_t sixteenth = vdupq_n_f32(1.0F / 16.0F);
    const float32x4_t quarter = vdupq_n_f32(0.25F);
    const float32x4_t ones = vdupq_n_f32(1.0F);
    const float32x4_t twos = vdupq_n_f32(2.0F);
    const float32x4_t fours = vdupq_n_f32(4.0F);
    const float32x4_t y2 = vmulq_f32(y_vec, y_vec);
    const float32x4_t y2_over_4 = vmulq_f32(y2, quarter);
    const uint32x4_t max_iter_vec = vdupq_n_u32(static_cast<uint32_t>(max_iterations));
    for (int x = x_begin; x < x_end; x += chain_count * simd_size_f32) {
        const float32x4_t x_vec_a = vld1q_f32(r_data + x);
        const float32x4_t x_vec_b = vld1q_f32(r_data + x + simd_size_f32);
        // Skip points inside the main cardioid or the period-2 bulb up front.
        uint32x4_t skip_a;
        uint32x4_t skip_b;
        uint32x4_t continue_a;
        uint32x4_t continue_b;
        {
            const float32x4_t xq = vsubq_f32(x_vec_a, quarter);
            const float32x4_t q = vmlaq_f32(y2, xq, xq);
            const uint32x4_t in_cardioid = vcleq_f32(vmulq_f32(q, vaddq_f32(q, xq)), y2_over_4);
            const float32x4_t xp1 = vaddq_f32(x_vec_a, ones);
            const uint32x4_t in_bulb = vcleq_f32(vmlaq_f32(y2, xp1, xp1), sixteenth);
            skip_a = vorrq_u32(in_cardioid, in_bulb);
            continue_a = vceqq_u32(skip_a, vdupq_n_u32(0));
        }
        {
            const float32x4_t xq = vsubq_f32(x_vec_b, quarter);
            const float32x4_t q = vmlaq_f32(y2, xq, xq);
            const uint32x4_t in_cardioid = vcleq_f32(vmulq_f32(q, vaddq_f32(q, xq)), y2_over_4);
            const float32x4_t xp1 = vaddq_f32(x_vec_b, ones);
            const uint32x4_t in_bulb = vcleq_f32(vmlaq_f32(y2, xp1, xp1), sixteenth);
            skip_b = vorrq_u32(in_cardioid, in_bulb);
            continue_b = vceqq_u32(skip_b, vdupq_n_u32(0));
        }
        uint32x4_t iteration_vec_a = vbicq_u32(max_iter_vec, continue_a);
        uint32x4_t iteration_vec_b = vbicq_u32(max_iter_vec, continue_b);
        // Same squares-only recurrence and NaN sentinel trick as the float64
        // kernel; skipped lanes start with all-ones bits (NaN) and keep their
        // preloaded max_iterations counter.
        float32x4_t r2_a = vreinterpretq_f32_u32(skip_a);
        float32x4_t i2_a = zeros;
        float32x4_t ri_a = zeros;
        float32x4_t r2_b = vreinterpretq_f32_u32(skip_b);
        float32x4_t i2_b = zeros;
        float32x4_t ri_b = zeros;
        [[maybe_unused]] float32x4_t escape_mag_a = zeros;
        [[maybe_unused]] float32x4_t escape_mag_b = zeros;
        for (int iter = 0; iter < max_iterations; ++iter) {
            const uint32x4_t alive_a = vcltq_f32(vaddq_f32(r2_a, i2_a), fours);
            const uint32x4_t alive_b = vcltq_f32(vaddq_f32(r2_b, i2_b), fours);
            if ((iter % iteration_check_period) == 0 &&
                vaddvq_u32(alive_a) == 0 && vaddvq_u32(alive_b) == 0)
                break;
            iteration_vec_a = vsubq_u32(iteration_vec_a, alive_a);
            iteration_vec_b = vsubq_u32(iteration_vec_b, alive_b);
            // vec a
            const float32x4_t i_a = vfmaq_f32(y_vec, ri_a, twos);
            const float32x4_t r_a = vaddq_f32(r2_a, vsubq_f32(x_vec_a, i2_a));
            i2_a = vmulq_f32(i_a, i_a);
            r2_a = vmulq_f32(r_a, r_a);
            ri_a = vmulq_f32(r_a, i_a);
            // vec b
            const float32x4_t i_b = vfmaq_f32(y_vec, ri_b, twos);
            const float32x4_t r_b = vaddq_f32(r2_b, vsubq_f32(x_vec_b, i2_b));
            i2_b = vmulq_f32(i_b, i_b);
            r2_b = vmulq_f32(r_b, r_b);
            ri_b = vmulq_f32(r_b, i_b);
            if constexpr (Smooth) {
                const float32x4_t mag_a = vaddq_f32(r2_a, i2_a);
                const float32x4_t mag_b = vaddq_f32(r2_b, i2_b);
                const uint32x4_t escaped_a = vandq_u32(alive_a, vcgeq_f32(mag_a, fours));
                const uint32x4_t escaped_b = vandq_u32(alive_b, vcgeq_f32(mag_b, fours));
                escape_mag_a = vbslq_f32(escaped_a, mag_a, escape_mag_a);
                escape_mag_b = vbslq_f32(escaped_b, mag_b, escape_mag_b);
            }
        }
        vst1q_u32(iterations_a, iteration_vec_a);
        vst1q_u32(iterations_b, iteration_vec_b);
        if constexpr (Smooth) {
            vst1q_f32(escape_a, escape_mag_a);
            vst1q_f32(escape_b, escape_mag_b);
        }
        if (iteration_out != nullptr) {
            if (context.output_columns == nullptr) {
                for (int dx = 0; dx < simd_size_f32; ++dx) {
                    iteration_out[x + dx] = static_cast<std::int32_t>(iterations_a[dx]);
                    iteration_out[x + simd_size_f32 + dx] = static_cast<std::int32_t>(iterations_b[dx]);
                }
            } else {
                for (int dx = 0; dx < simd_size_f32; ++dx) {
                    const int output_a = context.output_columns[x + dx];
                    if (output_a >= 0) {
                        iteration_out[output_a] = static_cast<std::int32_t>(iterations_a[dx]);
                    }
                    const int output_b = context.output_columns[x + simd_size_f32 + dx];
                    if (output_b >= 0) {
                        iteration_out[output_b] = static_cast<std::int32_t>(iterations_b[dx]);
                    }
                }
            }
        }
        if (row_ptr != nullptr) {
            if constexpr (Smooth) {
                if (context.output_columns == nullptr) {
                    for (int dx = 0; dx < simd_size_f32; ++dx) {
                        uint8_t* const pixel_ptr = row_ptr + (x + dx) * 3;
                        mandelbrot::write_pixel_color(
                            pixel_ptr, color_map, max_iterations,
                            static_cast<int>(iterations_a[dx]),
                            static_cast<double>(escape_a[dx]), true);
                    }
                    for (int dx = 0; dx < simd_size_f32; ++dx) {
                        uint8_t* const pixel_ptr = row_ptr + (x + simd_size_f32 + dx) * 3;
                        mandelbrot::write_pixel_color(
                            pixel_ptr, color_map, max_iterations,
                            static_cast<int>(iterations_b[dx]),
                            static_cast<double>(escape_b[dx]), true);
                    }
                } else {
                    for (int dx = 0; dx < simd_size_f32; ++dx) {
                        const int output_a = context.output_columns[x + dx];
                        if (output_a >= 0) {
                            uint8_t* const pixel_ptr = row_ptr + output_a * 3;
                            mandelbrot::write_pixel_color(
                                pixel_ptr, color_map, max_iterations,
                                static_cast<int>(iterations_a[dx]),
                                static_cast<double>(escape_a[dx]), true);
                        }
                        const int output_b =
                            context.output_columns[x + simd_size_f32 + dx];
                        if (output_b >= 0) {
                            uint8_t* const pixel_ptr = row_ptr + output_b * 3;
                            mandelbrot::write_pixel_color(
                                pixel_ptr, color_map, max_iterations,
                                static_cast<int>(iterations_b[dx]),
                                static_cast<double>(escape_b[dx]), true);
                        }
                    }
                }
            } else {
                if (context.output_columns == nullptr) {
                    for (int dx = 0; dx < simd_size_f32; ++dx) {
                        uint8_t* const pixel_ptr = row_ptr + (x + dx) * 3;
                        const uint32_t iter = iterations_a[dx];
                        pixel_ptr[0] = color_map[iter][0];
                        pixel_ptr[1] = color_map[iter][1];
                        pixel_ptr[2] = color_map[iter][2];
                    }
                    for (int dx = 0; dx < simd_size_f32; ++dx) {
                        uint8_t* const pixel_ptr = row_ptr + (x + simd_size_f32 + dx) * 3;
                        const uint32_t iter = iterations_b[dx];
                        pixel_ptr[0] = color_map[iter][0];
                        pixel_ptr[1] = color_map[iter][1];
                        pixel_ptr[2] = color_map[iter][2];
                    }
                } else {
                    for (int dx = 0; dx < simd_size_f32; ++dx) {
                        const int output_a = context.output_columns[x + dx];
                        if (output_a >= 0) {
                            uint8_t* const pixel_ptr = row_ptr + output_a * 3;
                            const uint32_t iter = iterations_a[dx];
                            pixel_ptr[0] = color_map[iter][0];
                            pixel_ptr[1] = color_map[iter][1];
                            pixel_ptr[2] = color_map[iter][2];
                        }
                        const int output_b =
                            context.output_columns[x + simd_size_f32 + dx];
                        if (output_b >= 0) {
                            uint8_t* const pixel_ptr = row_ptr + output_b * 3;
                            const uint32_t iter = iterations_b[dx];
                            pixel_ptr[0] = color_map[iter][0];
                            pixel_ptr[1] = color_map[iter][1];
                            pixel_ptr[2] = color_map[iter][2];
                        }
                    }
                }
            }
        }
    }
}

void render_row_neon_f32(const RowContextF& context) {
    if (context.smooth_color && context.row_ptr != nullptr) {
        render_row_neon_f32_impl<true>(context);
    } else {
        render_row_neon_f32_impl<false>(context);
    }
}
