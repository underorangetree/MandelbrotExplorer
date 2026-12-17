#include <array>
#include <cstdint>
#include <immintrin.h>
#include "MandelbrotKernel.h"

namespace {
constexpr int simd_size = 4;
constexpr int simd_size_f32 = 8;
// Dead lanes cannot change again, so an exit check every other iteration is enough.
constexpr int iteration_check_period = 2;
}

template <bool Smooth>
void render_row_avx2_impl(const RowContext& context) {
    const int x_begin = context.x_begin;
    const int x_end = context.x_end;
    const int max_iterations = context.max_iterations;
    const std::array<uint8_t, 3>* const color_map = context.color_map;
    uint8_t* const row_ptr = context.row_ptr;
    std::int32_t* const iteration_out = context.iterations;
    const double* const r_data = context.r_data;
    alignas(32) int64_t iterations_a[simd_size];
    alignas(32) int64_t iterations_b[simd_size];
    alignas(32) double escape_a[simd_size];
    alignas(32) double escape_b[simd_size];
    const __m256d y_vec = _mm256_set1_pd(context.ci);
    const __m256d zeros = _mm256_setzero_pd();
    const __m256d sixteenth = _mm256_set1_pd(1.0 / 16.0);
    const __m256d quarter = _mm256_set1_pd(0.25);
    const __m256d ones = _mm256_set1_pd(1.0);
    const __m256d twos = _mm256_set1_pd(2.0);
    const __m256d fours = _mm256_set1_pd(4.0);
    const __m256d y2 = _mm256_mul_pd(y_vec, y_vec);
    const __m256d y2_over_4 = _mm256_mul_pd(y2, quarter);
    const __m256i max_iter_vec = _mm256_set1_epi64x(static_cast<int64_t>(max_iterations));
    for (int x = x_begin; x < x_end; x += 2 * simd_size) {
        const __m256d x_vec_a = _mm256_load_pd(r_data + x);
        const __m256d x_vec_b = _mm256_load_pd(r_data + x + simd_size);
        // Before iterating, skip points inside the main cardioid or the period-2
        // bulb, since they never escape.
        // Cardioid: with q = (x - 0.25)^2 + y^2, points satisfying
        // q * (q + (x - 0.25)) <= 0.25 * y^2 are inside.
        // Period-2 bulb: points satisfying (x + 1)^2 + y^2 <= 1/16 are inside.
        // vec a
        __m256d xq = _mm256_sub_pd(x_vec_a, quarter);
        __m256d q = _mm256_fmadd_pd(xq, xq, y2);
        __m256d in_cardioid_mask = _mm256_cmp_pd(_mm256_mul_pd(q, _mm256_add_pd(q, xq)), y2_over_4, _CMP_LE_OQ);
        __m256d xp1 = _mm256_add_pd(x_vec_a, ones);
        __m256d in_bulb_mask = _mm256_cmp_pd(_mm256_fmadd_pd(xp1, xp1, y2), sixteenth, _CMP_LE_OQ);
        const __m256d skip_a = _mm256_or_pd(in_cardioid_mask, in_bulb_mask);
        const __m256d continue_mask_a = _mm256_cmp_pd(skip_a, zeros, _CMP_EQ_OQ);
        // vec b
        xq = _mm256_sub_pd(x_vec_b, quarter);
        q = _mm256_fmadd_pd(xq, xq, y2);
        in_cardioid_mask = _mm256_cmp_pd(_mm256_mul_pd(q, _mm256_add_pd(q, xq)), y2_over_4, _CMP_LE_OQ);
        xp1 = _mm256_add_pd(x_vec_b, ones);
        in_bulb_mask = _mm256_cmp_pd(_mm256_fmadd_pd(xp1, xp1, y2), sixteenth, _CMP_LE_OQ);
        const __m256d skip_b = _mm256_or_pd(in_cardioid_mask, in_bulb_mask);
        const __m256d continue_mask_b = _mm256_cmp_pd(skip_b, zeros, _CMP_EQ_OQ);
        __m256i iteration_vec_a = _mm256_andnot_si256(_mm256_castpd_si256(continue_mask_a), max_iter_vec);
        __m256i iteration_vec_b = _mm256_andnot_si256(_mm256_castpd_si256(continue_mask_b), max_iter_vec);
        // Only the squares are carried between iterations; r and i are derived
        // from them, which keeps the loop out of registers spilling to the
        // stack. The escape test is recomputed every iteration instead of
        // accumulating a mask: for |c| <= 2 a lane that escaped (|z| >= 2) can
        // never fall back inside, so its counter stops on its own. Skipped
        // lanes start as all-ones bits (NaN) so they never pass the comparison
        // and keep the max_iterations value preloaded in their counter.
        __m256d r2_a = skip_a;
        __m256d i2_a = zeros;
        __m256d ri_a = zeros;
        __m256d r2_b = skip_b;
        __m256d i2_b = zeros;
        __m256d ri_b = zeros;
        [[maybe_unused]] __m256d escape_mag_a = zeros;
        [[maybe_unused]] __m256d escape_mag_b = zeros;
        for (int iter = 0; iter < max_iterations; ++iter) {
            const __m256d alive_a = _mm256_cmp_pd(_mm256_add_pd(r2_a, i2_a), fours, _CMP_LT_OQ);
            const __m256d alive_b = _mm256_cmp_pd(_mm256_add_pd(r2_b, i2_b), fours, _CMP_LT_OQ);
            if ((iter % iteration_check_period) == 0 &&
                _mm256_movemask_pd(alive_a) == 0 && _mm256_movemask_pd(alive_b) == 0)
                break;
            iteration_vec_a = _mm256_sub_epi64(iteration_vec_a, _mm256_castpd_si256(alive_a));
            iteration_vec_b = _mm256_sub_epi64(iteration_vec_b, _mm256_castpd_si256(alive_b));
            const __m256d i_a = _mm256_fmadd_pd(twos, ri_a, y_vec);
            const __m256d r_a = _mm256_add_pd(r2_a, _mm256_sub_pd(x_vec_a, i2_a));
            const __m256d i_b = _mm256_fmadd_pd(twos, ri_b, y_vec);
            const __m256d r_b = _mm256_add_pd(r2_b, _mm256_sub_pd(x_vec_b, i2_b));
            i2_a = _mm256_mul_pd(i_a, i_a);
            r2_a = _mm256_mul_pd(r_a, r_a);
            ri_a = _mm256_mul_pd(r_a, i_a);
            i2_b = _mm256_mul_pd(i_b, i_b);
            r2_b = _mm256_mul_pd(r_b, r_b);
            ri_b = _mm256_mul_pd(r_b, i_b);
            if constexpr (Smooth) {
                const __m256d mag_a = _mm256_add_pd(r2_a, i2_a);
                const __m256d mag_b = _mm256_add_pd(r2_b, i2_b);
                const __m256d escaped_a =
                    _mm256_and_pd(alive_a, _mm256_cmp_pd(mag_a, fours, _CMP_GE_OQ));
                const __m256d escaped_b =
                    _mm256_and_pd(alive_b, _mm256_cmp_pd(mag_b, fours, _CMP_GE_OQ));
                escape_mag_a = _mm256_blendv_pd(escape_mag_a, mag_a, escaped_a);
                escape_mag_b = _mm256_blendv_pd(escape_mag_b, mag_b, escaped_b);
            }
        }
        _mm256_store_si256(reinterpret_cast<__m256i*>(iterations_a), iteration_vec_a);
        _mm256_store_si256(reinterpret_cast<__m256i*>(iterations_b), iteration_vec_b);
        if constexpr (Smooth) {
            _mm256_store_pd(escape_a, escape_mag_a);
            _mm256_store_pd(escape_b, escape_mag_b);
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
                        uint64_t iter = iterations_a[dx];
                        pixel_ptr[0] = color_map[iter][0];
                        pixel_ptr[1] = color_map[iter][1];
                        pixel_ptr[2] = color_map[iter][2];
                    }
                    for (int dx = 0; dx < simd_size; ++dx) {
                        uint8_t* const pixel_ptr = row_ptr + (x + simd_size + dx) * 3;
                        uint64_t iter = iterations_b[dx];
                        pixel_ptr[0] = color_map[iter][0];
                        pixel_ptr[1] = color_map[iter][1];
                        pixel_ptr[2] = color_map[iter][2];
                    }
                } else {
                    for (int dx = 0; dx < simd_size; ++dx) {
                        const int output_a = context.output_columns[x + dx];
                        if (output_a >= 0) {
                            uint8_t* const pixel_ptr = row_ptr + output_a * 3;
                            uint64_t iter = iterations_a[dx];
                            pixel_ptr[0] = color_map[iter][0];
                            pixel_ptr[1] = color_map[iter][1];
                            pixel_ptr[2] = color_map[iter][2];
                        }
                        const int output_b = context.output_columns[x + simd_size + dx];
                        if (output_b >= 0) {
                            uint8_t* const pixel_ptr = row_ptr + output_b * 3;
                            uint64_t iter = iterations_b[dx];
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

void render_row_avx2(const RowContext& context) {
    if (context.smooth_color && context.row_ptr != nullptr) {
        render_row_avx2_impl<true>(context);
    } else {
        render_row_avx2_impl<false>(context);
    }
}

// Float32 variant: same structure as the float64 kernel, but with eight lanes
// per chain (two chains, 16 columns per iteration).
template <bool Smooth>
void render_row_avx2_f32_impl(const RowContextF& context) {
    const int x_begin = context.x_begin;
    const int x_end = context.x_end;
    const int max_iterations = context.max_iterations;
    const std::array<uint8_t, 3>* const color_map = context.color_map;
    uint8_t* const row_ptr = context.row_ptr;
    std::int32_t* const iteration_out = context.iterations;
    const float* const r_data = context.r_data;
    alignas(32) int32_t iterations_a[simd_size_f32];
    alignas(32) int32_t iterations_b[simd_size_f32];
    alignas(32) float escape_a[simd_size_f32];
    alignas(32) float escape_b[simd_size_f32];
    const __m256 y_vec = _mm256_set1_ps(context.ci);
    const __m256 zeros = _mm256_setzero_ps();
    const __m256 sixteenth = _mm256_set1_ps(1.0F / 16.0F);
    const __m256 quarter = _mm256_set1_ps(0.25F);
    const __m256 ones = _mm256_set1_ps(1.0F);
    const __m256 twos = _mm256_set1_ps(2.0F);
    const __m256 fours = _mm256_set1_ps(4.0F);
    const __m256 y2 = _mm256_mul_ps(y_vec, y_vec);
    const __m256 y2_over_4 = _mm256_mul_ps(y2, quarter);
    const __m256i max_iter_vec = _mm256_set1_epi32(max_iterations);
    for (int x = x_begin; x < x_end; x += 2 * simd_size_f32) {
        const __m256 x_vec_a = _mm256_load_ps(r_data + x);
        const __m256 x_vec_b = _mm256_load_ps(r_data + x + simd_size_f32);
        // Before iterating, skip points inside the main cardioid or the period-2
        // bulb, since they never escape (same tests as the float64 kernel).
        __m256 xq = _mm256_sub_ps(x_vec_a, quarter);
        __m256 q = _mm256_fmadd_ps(xq, xq, y2);
        __m256 in_cardioid_mask = _mm256_cmp_ps(_mm256_mul_ps(q, _mm256_add_ps(q, xq)), y2_over_4, _CMP_LE_OQ);
        __m256 xp1 = _mm256_add_ps(x_vec_a, ones);
        __m256 in_bulb_mask = _mm256_cmp_ps(_mm256_fmadd_ps(xp1, xp1, y2), sixteenth, _CMP_LE_OQ);
        const __m256 skip_a = _mm256_or_ps(in_cardioid_mask, in_bulb_mask);
        const __m256 continue_mask_a = _mm256_cmp_ps(skip_a, zeros, _CMP_EQ_OQ);
        xq = _mm256_sub_ps(x_vec_b, quarter);
        q = _mm256_fmadd_ps(xq, xq, y2);
        in_cardioid_mask = _mm256_cmp_ps(_mm256_mul_ps(q, _mm256_add_ps(q, xq)), y2_over_4, _CMP_LE_OQ);
        xp1 = _mm256_add_ps(x_vec_b, ones);
        in_bulb_mask = _mm256_cmp_ps(_mm256_fmadd_ps(xp1, xp1, y2), sixteenth, _CMP_LE_OQ);
        const __m256 skip_b = _mm256_or_ps(in_cardioid_mask, in_bulb_mask);
        const __m256 continue_mask_b = _mm256_cmp_ps(skip_b, zeros, _CMP_EQ_OQ);
        __m256i iteration_vec_a = _mm256_andnot_si256(_mm256_castps_si256(continue_mask_a), max_iter_vec);
        __m256i iteration_vec_b = _mm256_andnot_si256(_mm256_castps_si256(continue_mask_b), max_iter_vec);
        // Same squares-only recurrence and NaN sentinel trick as the float64
        // kernel; skipped lanes start with all-ones bits (NaN) and keep their
        // preloaded max_iterations counter.
        __m256 r2_a = skip_a;
        __m256 i2_a = zeros;
        __m256 ri_a = zeros;
        __m256 r2_b = skip_b;
        __m256 i2_b = zeros;
        __m256 ri_b = zeros;
        [[maybe_unused]] __m256 escape_mag_a = zeros;
        [[maybe_unused]] __m256 escape_mag_b = zeros;
        for (int iter = 0; iter < max_iterations; ++iter) {
            const __m256 alive_a = _mm256_cmp_ps(_mm256_add_ps(r2_a, i2_a), fours, _CMP_LT_OQ);
            const __m256 alive_b = _mm256_cmp_ps(_mm256_add_ps(r2_b, i2_b), fours, _CMP_LT_OQ);
            if ((iter % iteration_check_period) == 0 &&
                _mm256_movemask_ps(alive_a) == 0 && _mm256_movemask_ps(alive_b) == 0)
                break;
            iteration_vec_a = _mm256_sub_epi32(iteration_vec_a, _mm256_castps_si256(alive_a));
            iteration_vec_b = _mm256_sub_epi32(iteration_vec_b, _mm256_castps_si256(alive_b));
            const __m256 i_a = _mm256_fmadd_ps(twos, ri_a, y_vec);
            const __m256 r_a = _mm256_add_ps(r2_a, _mm256_sub_ps(x_vec_a, i2_a));
            const __m256 i_b = _mm256_fmadd_ps(twos, ri_b, y_vec);
            const __m256 r_b = _mm256_add_ps(r2_b, _mm256_sub_ps(x_vec_b, i2_b));
            i2_a = _mm256_mul_ps(i_a, i_a);
            r2_a = _mm256_mul_ps(r_a, r_a);
            ri_a = _mm256_mul_ps(r_a, i_a);
            i2_b = _mm256_mul_ps(i_b, i_b);
            r2_b = _mm256_mul_ps(r_b, r_b);
            ri_b = _mm256_mul_ps(r_b, i_b);
            if constexpr (Smooth) {
                const __m256 mag_a = _mm256_add_ps(r2_a, i2_a);
                const __m256 mag_b = _mm256_add_ps(r2_b, i2_b);
                const __m256 escaped_a =
                    _mm256_and_ps(alive_a, _mm256_cmp_ps(mag_a, fours, _CMP_GE_OQ));
                const __m256 escaped_b =
                    _mm256_and_ps(alive_b, _mm256_cmp_ps(mag_b, fours, _CMP_GE_OQ));
                escape_mag_a = _mm256_blendv_ps(escape_mag_a, mag_a, escaped_a);
                escape_mag_b = _mm256_blendv_ps(escape_mag_b, mag_b, escaped_b);
            }
        }
        _mm256_store_si256(reinterpret_cast<__m256i*>(iterations_a), iteration_vec_a);
        _mm256_store_si256(reinterpret_cast<__m256i*>(iterations_b), iteration_vec_b);
        if constexpr (Smooth) {
            _mm256_store_ps(escape_a, escape_mag_a);
            _mm256_store_ps(escape_b, escape_mag_b);
        }
        if (iteration_out != nullptr) {
            if (context.output_columns == nullptr) {
                for (int dx = 0; dx < simd_size_f32; ++dx) {
                    iteration_out[x + dx] = iterations_a[dx];
                    iteration_out[x + simd_size_f32 + dx] = iterations_b[dx];
                }
            } else {
                for (int dx = 0; dx < simd_size_f32; ++dx) {
                    const int output_a = context.output_columns[x + dx];
                    if (output_a >= 0) {
                        iteration_out[output_a] = iterations_a[dx];
                    }
                    const int output_b = context.output_columns[x + simd_size_f32 + dx];
                    if (output_b >= 0) {
                        iteration_out[output_b] = iterations_b[dx];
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
                            pixel_ptr, color_map, max_iterations, iterations_a[dx],
                            static_cast<double>(escape_a[dx]), true);
                    }
                    for (int dx = 0; dx < simd_size_f32; ++dx) {
                        uint8_t* const pixel_ptr = row_ptr + (x + simd_size_f32 + dx) * 3;
                        mandelbrot::write_pixel_color(
                            pixel_ptr, color_map, max_iterations, iterations_b[dx],
                            static_cast<double>(escape_b[dx]), true);
                    }
                } else {
                    for (int dx = 0; dx < simd_size_f32; ++dx) {
                        const int output_a = context.output_columns[x + dx];
                        if (output_a >= 0) {
                            uint8_t* const pixel_ptr = row_ptr + output_a * 3;
                            mandelbrot::write_pixel_color(
                                pixel_ptr, color_map, max_iterations, iterations_a[dx],
                                static_cast<double>(escape_a[dx]), true);
                        }
                        const int output_b = context.output_columns[x + simd_size_f32 + dx];
                        if (output_b >= 0) {
                            uint8_t* const pixel_ptr = row_ptr + output_b * 3;
                            mandelbrot::write_pixel_color(
                                pixel_ptr, color_map, max_iterations, iterations_b[dx],
                                static_cast<double>(escape_b[dx]), true);
                        }
                    }
                }
            } else {
                if (context.output_columns == nullptr) {
                    for (int dx = 0; dx < simd_size_f32; ++dx) {
                        uint8_t* const pixel_ptr = row_ptr + (x + dx) * 3;
                        const int32_t iter = iterations_a[dx];
                        pixel_ptr[0] = color_map[iter][0];
                        pixel_ptr[1] = color_map[iter][1];
                        pixel_ptr[2] = color_map[iter][2];
                    }
                    for (int dx = 0; dx < simd_size_f32; ++dx) {
                        uint8_t* const pixel_ptr = row_ptr + (x + simd_size_f32 + dx) * 3;
                        const int32_t iter = iterations_b[dx];
                        pixel_ptr[0] = color_map[iter][0];
                        pixel_ptr[1] = color_map[iter][1];
                        pixel_ptr[2] = color_map[iter][2];
                    }
                } else {
                    for (int dx = 0; dx < simd_size_f32; ++dx) {
                        const int output_a = context.output_columns[x + dx];
                        if (output_a >= 0) {
                            uint8_t* const pixel_ptr = row_ptr + output_a * 3;
                            const int32_t iter = iterations_a[dx];
                            pixel_ptr[0] = color_map[iter][0];
                            pixel_ptr[1] = color_map[iter][1];
                            pixel_ptr[2] = color_map[iter][2];
                        }
                        const int output_b = context.output_columns[x + simd_size_f32 + dx];
                        if (output_b >= 0) {
                            uint8_t* const pixel_ptr = row_ptr + output_b * 3;
                            const int32_t iter = iterations_b[dx];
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

void render_row_avx2_f32(const RowContextF& context) {
    if (context.smooth_color && context.row_ptr != nullptr) {
        render_row_avx2_f32_impl<true>(context);
    } else {
        render_row_avx2_f32_impl<false>(context);
    }
}
