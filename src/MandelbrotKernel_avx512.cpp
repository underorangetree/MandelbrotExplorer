#include <array>
#include <cstdint>
#include <immintrin.h>
#include "MandelbrotKernel.h"

namespace {
constexpr int simd_size = 8;
constexpr int simd_size_f32 = 16;
constexpr int chain_count = 2; // 2 independent chains hide the z = z^2 + c latency
}

template <bool Smooth>
void render_row_avx512_impl(const RowContext& context) {
    const int x_begin = context.x_begin;
    const int x_end = context.x_end;
    const int max_iterations = context.max_iterations;
    const std::array<uint8_t, 3>* const color_map = context.color_map;
    uint8_t* const row_ptr = context.row_ptr;
    std::int32_t* const iteration_out = context.iterations;
    const double* const r_data = context.r_data;
    alignas(64) int64_t iterations[chain_count][simd_size];
    alignas(64) double escape[chain_count][simd_size];
    const __m512d y_vec = _mm512_set1_pd(context.ci);
    const __m512d zeros = _mm512_setzero_pd();
    const __m512d sixteenth = _mm512_set1_pd(1.0 / 16.0);
    const __m512d quarter = _mm512_set1_pd(0.25);
    const __m512d ones = _mm512_set1_pd(1.0);
    const __m512d twos = _mm512_set1_pd(2.0);
    const __m512d fours = _mm512_set1_pd(4.0);
    const __m512d y2 = _mm512_mul_pd(y_vec, y_vec);
    const __m512d y2_over_4 = _mm512_mul_pd(y2, quarter);
    const __m512i max_iter_vec = _mm512_set1_epi64(max_iterations);
    const __m512i minus_one = _mm512_set1_epi64(-1);
    for (int x = x_begin; x < x_end; x += chain_count * simd_size) {
        const __m512d x_vec_0 = _mm512_loadu_pd(r_data + x);
        const __m512d x_vec_1 = _mm512_loadu_pd(r_data + x + simd_size);
        __m512d r_0 = zeros;
        __m512d i_0 = zeros;
        __m512d r_1 = zeros;
        __m512d i_1 = zeros;
        __m512i iteration_vec_0;
        __m512i iteration_vec_1;
        __mmask8 continue_mask_0;
        __mmask8 continue_mask_1;
        // Before iterating, skip points inside the main cardioid or the
        // period-2 bulb, since they never escape.
        // Cardioid: with q = (x - 0.25)^2 + y^2, points satisfying
        // q * (q + (x - 0.25)) <= 0.25 * y^2 are inside.
        // Period-2 bulb: points satisfying (x + 1)^2 + y^2 <= 1/16 are inside.
        {
            const __m512d xq = _mm512_sub_pd(x_vec_0, quarter);
            const __m512d q = _mm512_fmadd_pd(xq, xq, y2);
            const __mmask8 in_cardioid = _mm512_cmp_pd_mask(_mm512_mul_pd(q, _mm512_add_pd(q, xq)), y2_over_4, _CMP_LE_OQ);
            const __m512d xp1 = _mm512_add_pd(x_vec_0, ones);
            const __mmask8 in_bulb = _mm512_cmp_pd_mask(_mm512_fmadd_pd(xp1, xp1, y2), sixteenth, _CMP_LE_OQ);
            continue_mask_0 = static_cast<__mmask8>(~(in_cardioid | in_bulb));
            iteration_vec_0 = _mm512_maskz_mov_epi64(static_cast<__mmask8>(~continue_mask_0), max_iter_vec);
        }
        {
            const __m512d xq = _mm512_sub_pd(x_vec_1, quarter);
            const __m512d q = _mm512_fmadd_pd(xq, xq, y2);
            const __mmask8 in_cardioid = _mm512_cmp_pd_mask(_mm512_mul_pd(q, _mm512_add_pd(q, xq)), y2_over_4, _CMP_LE_OQ);
            const __m512d xp1 = _mm512_add_pd(x_vec_1, ones);
            const __mmask8 in_bulb = _mm512_cmp_pd_mask(_mm512_fmadd_pd(xp1, xp1, y2), sixteenth, _CMP_LE_OQ);
            continue_mask_1 = static_cast<__mmask8>(~(in_cardioid | in_bulb));
            iteration_vec_1 = _mm512_maskz_mov_epi64(static_cast<__mmask8>(~continue_mask_1), max_iter_vec);
        }
        [[maybe_unused]] __m512d escape_0 = zeros;
        [[maybe_unused]] __m512d escape_1 = zeros;
        for (int iter = 0; iter < max_iterations; ++iter) {
            // One set of squares per chain, reused by the escape test and the
            // step, so only r and i are carried between iterations.
            {
                const __m512d r2 = _mm512_mul_pd(r_0, r_0);
                const __m512d i2 = _mm512_mul_pd(i_0, i_0);
                const __m512d ri = _mm512_mul_pd(r_0, i_0);
                const __m512d mag = _mm512_add_pd(r2, i2);
                const __mmask8 was_alive = continue_mask_0;
                continue_mask_0 = _mm512_mask_cmp_pd_mask(continue_mask_0, mag, fours, _CMP_LT_OQ);
                if constexpr (Smooth) {
                    const __mmask8 escaped = static_cast<__mmask8>(was_alive & ~continue_mask_0);
                    escape_0 = _mm512_mask_blend_pd(escaped, escape_0, mag);
                }
                iteration_vec_0 = _mm512_mask_sub_epi64(iteration_vec_0, continue_mask_0, iteration_vec_0, minus_one);
                i_0 = _mm512_fmadd_pd(twos, ri, y_vec);
                r_0 = _mm512_add_pd(r2, _mm512_sub_pd(x_vec_0, i2));
            }
            {
                const __m512d r2 = _mm512_mul_pd(r_1, r_1);
                const __m512d i2 = _mm512_mul_pd(i_1, i_1);
                const __m512d ri = _mm512_mul_pd(r_1, i_1);
                const __m512d mag = _mm512_add_pd(r2, i2);
                const __mmask8 was_alive = continue_mask_1;
                continue_mask_1 = _mm512_mask_cmp_pd_mask(continue_mask_1, mag, fours, _CMP_LT_OQ);
                if constexpr (Smooth) {
                    const __mmask8 escaped = static_cast<__mmask8>(was_alive & ~continue_mask_1);
                    escape_1 = _mm512_mask_blend_pd(escaped, escape_1, mag);
                }
                iteration_vec_1 = _mm512_mask_sub_epi64(iteration_vec_1, continue_mask_1, iteration_vec_1, minus_one);
                i_1 = _mm512_fmadd_pd(twos, ri, y_vec);
                r_1 = _mm512_add_pd(r2, _mm512_sub_pd(x_vec_1, i2));
            }
            if ((iter & 3) == 0 && !(continue_mask_0 | continue_mask_1)) {
                break;
            }
        }
        _mm512_store_si512(reinterpret_cast<__m512i*>(iterations[0]), iteration_vec_0);
        _mm512_store_si512(reinterpret_cast<__m512i*>(iterations[1]), iteration_vec_1);
        if constexpr (Smooth) {
            _mm512_store_pd(escape[0], escape_0);
            _mm512_store_pd(escape[1], escape_1);
        }
        if (iteration_out != nullptr) {
            if (context.output_columns == nullptr) {
                for (int c = 0; c < chain_count; ++c) {
                    for (int d = 0; d < simd_size; ++d) {
                        iteration_out[x + c * simd_size + d] = static_cast<std::int32_t>(iterations[c][d]);
                    }
                }
            } else {
                for (int c = 0; c < chain_count; ++c) {
                    for (int d = 0; d < simd_size; ++d) {
                        const int output = context.output_columns[x + c * simd_size + d];
                        if (output >= 0) {
                            iteration_out[output] = static_cast<std::int32_t>(iterations[c][d]);
                        }
                    }
                }
            }
        }
        if (row_ptr != nullptr) {
            if constexpr (Smooth) {
                if (context.output_columns == nullptr) {
                    for (int c = 0; c < chain_count; ++c) {
                        for (int d = 0; d < simd_size; ++d) {
                            uint8_t* const pixel_ptr =
                                row_ptr + (x + c * simd_size + d) * 3;
                            mandelbrot::write_pixel_color(
                                pixel_ptr, color_map, max_iterations,
                                static_cast<int>(iterations[c][d]), escape[c][d], true);
                        }
                    }
                } else {
                    for (int c = 0; c < chain_count; ++c) {
                        for (int d = 0; d < simd_size; ++d) {
                            const int output = context.output_columns[x + c * simd_size + d];
                            if (output >= 0) {
                                uint8_t* const pixel_ptr = row_ptr + output * 3;
                                mandelbrot::write_pixel_color(
                                    pixel_ptr, color_map, max_iterations,
                                    static_cast<int>(iterations[c][d]), escape[c][d], true);
                            }
                        }
                    }
                }
            } else {
                if (context.output_columns == nullptr) {
                    for (int c = 0; c < chain_count; ++c) {
                        for (int d = 0; d < simd_size; ++d) {
                            uint8_t* const pixel_ptr = row_ptr + (x + c * simd_size + d) * 3;
                            const uint64_t iter = static_cast<uint64_t>(iterations[c][d]);
                            pixel_ptr[0] = color_map[iter][0];
                            pixel_ptr[1] = color_map[iter][1];
                            pixel_ptr[2] = color_map[iter][2];
                        }
                    }
                } else {
                    for (int c = 0; c < chain_count; ++c) {
                        for (int d = 0; d < simd_size; ++d) {
                            const int output = context.output_columns[x + c * simd_size + d];
                            if (output >= 0) {
                                uint8_t* const pixel_ptr = row_ptr + output * 3;
                                const uint64_t iter = static_cast<uint64_t>(iterations[c][d]);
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
}

void render_row_avx512(const RowContext& context) {
    if (context.smooth_color && context.row_ptr != nullptr) {
        render_row_avx512_impl<true>(context);
    } else {
        render_row_avx512_impl<false>(context);
    }
}

// Float32 variant: same structure as the float64 kernel, with 16 lanes per
// chain (two chains, 32 columns per iteration).
template <bool Smooth>
void render_row_avx512_f32_impl(const RowContextF& context) {
    const int x_begin = context.x_begin;
    const int x_end = context.x_end;
    const int max_iterations = context.max_iterations;
    const std::array<uint8_t, 3>* const color_map = context.color_map;
    uint8_t* const row_ptr = context.row_ptr;
    std::int32_t* const iteration_out = context.iterations;
    const float* const r_data = context.r_data;
    alignas(64) int32_t iterations[chain_count][simd_size_f32];
    alignas(64) float escape[chain_count][simd_size_f32];
    const __m512 y_vec = _mm512_set1_ps(context.ci);
    const __m512 zeros = _mm512_setzero_ps();
    const __m512 sixteenth = _mm512_set1_ps(1.0F / 16.0F);
    const __m512 quarter = _mm512_set1_ps(0.25F);
    const __m512 ones = _mm512_set1_ps(1.0F);
    const __m512 twos = _mm512_set1_ps(2.0F);
    const __m512 fours = _mm512_set1_ps(4.0F);
    const __m512 y2 = _mm512_mul_ps(y_vec, y_vec);
    const __m512 y2_over_4 = _mm512_mul_ps(y2, quarter);
    const __m512i max_iter_vec = _mm512_set1_epi32(max_iterations);
    const __m512i minus_one = _mm512_set1_epi32(-1);
    for (int x = x_begin; x < x_end; x += chain_count * simd_size_f32) {
        const __m512 x_vec_0 = _mm512_loadu_ps(r_data + x);
        const __m512 x_vec_1 = _mm512_loadu_ps(r_data + x + simd_size_f32);
        __m512 r_0 = zeros;
        __m512 i_0 = zeros;
        __m512 r_1 = zeros;
        __m512 i_1 = zeros;
        __m512i iteration_vec_0;
        __m512i iteration_vec_1;
        __mmask16 continue_mask_0;
        __mmask16 continue_mask_1;
        // Same cardioid / period-2 bulb skip tests as the float64 kernel.
        {
            const __m512 xq = _mm512_sub_ps(x_vec_0, quarter);
            const __m512 q = _mm512_fmadd_ps(xq, xq, y2);
            const __mmask16 in_cardioid = _mm512_cmp_ps_mask(_mm512_mul_ps(q, _mm512_add_ps(q, xq)), y2_over_4, _CMP_LE_OQ);
            const __m512 xp1 = _mm512_add_ps(x_vec_0, ones);
            const __mmask16 in_bulb = _mm512_cmp_ps_mask(_mm512_fmadd_ps(xp1, xp1, y2), sixteenth, _CMP_LE_OQ);
            continue_mask_0 = static_cast<__mmask16>(~(in_cardioid | in_bulb));
            iteration_vec_0 = _mm512_maskz_mov_epi32(static_cast<__mmask16>(~continue_mask_0), max_iter_vec);
        }
        {
            const __m512 xq = _mm512_sub_ps(x_vec_1, quarter);
            const __m512 q = _mm512_fmadd_ps(xq, xq, y2);
            const __mmask16 in_cardioid = _mm512_cmp_ps_mask(_mm512_mul_ps(q, _mm512_add_ps(q, xq)), y2_over_4, _CMP_LE_OQ);
            const __m512 xp1 = _mm512_add_ps(x_vec_1, ones);
            const __mmask16 in_bulb = _mm512_cmp_ps_mask(_mm512_fmadd_ps(xp1, xp1, y2), sixteenth, _CMP_LE_OQ);
            continue_mask_1 = static_cast<__mmask16>(~(in_cardioid | in_bulb));
            iteration_vec_1 = _mm512_maskz_mov_epi32(static_cast<__mmask16>(~continue_mask_1), max_iter_vec);
        }
        [[maybe_unused]] __m512 escape_0 = zeros;
        [[maybe_unused]] __m512 escape_1 = zeros;
        for (int iter = 0; iter < max_iterations; ++iter) {
            // One set of squares per chain, reused by the escape test and the
            // step, so only r and i are carried between iterations.
            {
                const __m512 r2 = _mm512_mul_ps(r_0, r_0);
                const __m512 i2 = _mm512_mul_ps(i_0, i_0);
                const __m512 ri = _mm512_mul_ps(r_0, i_0);
                const __m512 mag = _mm512_add_ps(r2, i2);
                const __mmask16 was_alive = continue_mask_0;
                continue_mask_0 = _mm512_mask_cmp_ps_mask(continue_mask_0, mag, fours, _CMP_LT_OQ);
                if constexpr (Smooth) {
                    const __mmask16 escaped =
                        static_cast<__mmask16>(was_alive & static_cast<__mmask16>(~continue_mask_0));
                    escape_0 = _mm512_mask_blend_ps(escaped, escape_0, mag);
                }
                iteration_vec_0 = _mm512_mask_sub_epi32(iteration_vec_0, continue_mask_0, iteration_vec_0, minus_one);
                i_0 = _mm512_fmadd_ps(twos, ri, y_vec);
                r_0 = _mm512_add_ps(r2, _mm512_sub_ps(x_vec_0, i2));
            }
            {
                const __m512 r2 = _mm512_mul_ps(r_1, r_1);
                const __m512 i2 = _mm512_mul_ps(i_1, i_1);
                const __m512 ri = _mm512_mul_ps(r_1, i_1);
                const __m512 mag = _mm512_add_ps(r2, i2);
                const __mmask16 was_alive = continue_mask_1;
                continue_mask_1 = _mm512_mask_cmp_ps_mask(continue_mask_1, mag, fours, _CMP_LT_OQ);
                if constexpr (Smooth) {
                    const __mmask16 escaped =
                        static_cast<__mmask16>(was_alive & static_cast<__mmask16>(~continue_mask_1));
                    escape_1 = _mm512_mask_blend_ps(escaped, escape_1, mag);
                }
                iteration_vec_1 = _mm512_mask_sub_epi32(iteration_vec_1, continue_mask_1, iteration_vec_1, minus_one);
                i_1 = _mm512_fmadd_ps(twos, ri, y_vec);
                r_1 = _mm512_add_ps(r2, _mm512_sub_ps(x_vec_1, i2));
            }
            if ((iter & 3) == 0 && !(continue_mask_0 | continue_mask_1)) {
                break;
            }
        }
        _mm512_store_si512(reinterpret_cast<__m512i*>(iterations[0]), iteration_vec_0);
        _mm512_store_si512(reinterpret_cast<__m512i*>(iterations[1]), iteration_vec_1);
        if constexpr (Smooth) {
            _mm512_store_ps(escape[0], escape_0);
            _mm512_store_ps(escape[1], escape_1);
        }
        if (iteration_out != nullptr) {
            if (context.output_columns == nullptr) {
                for (int c = 0; c < chain_count; ++c) {
                    for (int d = 0; d < simd_size_f32; ++d) {
                        iteration_out[x + c * simd_size_f32 + d] = iterations[c][d];
                    }
                }
            } else {
                for (int c = 0; c < chain_count; ++c) {
                    for (int d = 0; d < simd_size_f32; ++d) {
                        const int output = context.output_columns[x + c * simd_size_f32 + d];
                        if (output >= 0) {
                            iteration_out[output] = iterations[c][d];
                        }
                    }
                }
            }
        }
        if (row_ptr != nullptr) {
            if constexpr (Smooth) {
                if (context.output_columns == nullptr) {
                    for (int c = 0; c < chain_count; ++c) {
                        for (int d = 0; d < simd_size_f32; ++d) {
                            uint8_t* const pixel_ptr =
                                row_ptr + (x + c * simd_size_f32 + d) * 3;
                            mandelbrot::write_pixel_color(
                                pixel_ptr, color_map, max_iterations, iterations[c][d],
                                static_cast<double>(escape[c][d]), true);
                        }
                    }
                } else {
                    for (int c = 0; c < chain_count; ++c) {
                        for (int d = 0; d < simd_size_f32; ++d) {
                            const int output =
                                context.output_columns[x + c * simd_size_f32 + d];
                            if (output >= 0) {
                                uint8_t* const pixel_ptr = row_ptr + output * 3;
                                mandelbrot::write_pixel_color(
                                    pixel_ptr, color_map, max_iterations, iterations[c][d],
                                    static_cast<double>(escape[c][d]), true);
                            }
                        }
                    }
                }
            } else {
                if (context.output_columns == nullptr) {
                    for (int c = 0; c < chain_count; ++c) {
                        for (int d = 0; d < simd_size_f32; ++d) {
                            uint8_t* const pixel_ptr =
                                row_ptr + (x + c * simd_size_f32 + d) * 3;
                            const int32_t iter = iterations[c][d];
                            pixel_ptr[0] = color_map[iter][0];
                            pixel_ptr[1] = color_map[iter][1];
                            pixel_ptr[2] = color_map[iter][2];
                        }
                    }
                } else {
                    for (int c = 0; c < chain_count; ++c) {
                        for (int d = 0; d < simd_size_f32; ++d) {
                            const int output =
                                context.output_columns[x + c * simd_size_f32 + d];
                            if (output >= 0) {
                                uint8_t* const pixel_ptr = row_ptr + output * 3;
                                const int32_t iter = iterations[c][d];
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
}

void render_row_avx512_f32(const RowContextF& context) {
    if (context.smooth_color && context.row_ptr != nullptr) {
        render_row_avx512_f32_impl<true>(context);
    } else {
        render_row_avx512_f32_impl<false>(context);
    }
}
