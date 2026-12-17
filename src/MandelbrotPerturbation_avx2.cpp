#include "MandelbrotKernel.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <immintrin.h>

// AVX2 perturbation row: four double lanes, same operation order as
// render_row_perturbation_scalar. The reference orbit index is shared by all
// lanes, so Z_n is broadcast while the per-pixel delta stays vectorized.
void render_row_perturbation_avx2(const PerturbationRowContext& context) {
    if (context.smooth_color || context.reference_points <= context.max_iterations ||
        context.x_end - context.x_begin < 4) {
        render_row_perturbation_scalar(context);
        return;
    }

    const __m256d zero = _mm256_setzero_pd();
    const __m256d four = _mm256_set1_pd(4.0);
    const __m256d all_active = _mm256_castsi256_pd(_mm256_set1_epi64x(-1));
    const double row_imag =
        context.center_low_imag + ((context.row - (context.height / 2)) * context.delta);
    const __m256d dci = _mm256_set1_pd(row_imag);

    int col = context.x_begin;
    for (; col + 3 < context.x_end; col += 4) {
        const double base = static_cast<double>(col - (context.width / 2)) * context.delta;
        const __m256d dcr = _mm256_set_pd(
            context.center_low_real + base + (3.0 * context.delta),
            context.center_low_real + base + (2.0 * context.delta),
            context.center_low_real + base + context.delta,
            context.center_low_real + base);

        __m256d dzr = zero;
        __m256d dzi = zero;
        std::int32_t iterations[4] = {0, 0, 0, 0};
        __m256d active = all_active;

        for (int n = 0; n < context.max_iterations; ++n) {
            if (n > 0) {
                const __m256d zr = _mm256_add_pd(
                    _mm256_set1_pd(context.reference_real[n]), dzr);
                const __m256d zi = _mm256_add_pd(
                    _mm256_set1_pd(context.reference_imag[n]), dzi);
                const __m256d magnitude = _mm256_fmadd_pd(zr, zr, _mm256_mul_pd(zi, zi));
                __m256d escaped = _mm256_cmp_pd(magnitude, four, _CMP_GE_OQ);
                escaped = _mm256_and_pd(escaped, active);
                if (_mm256_movemask_pd(escaped) != 0) {
                    active = _mm256_andnot_pd(escaped, active);
                    if (_mm256_movemask_pd(active) == 0) {
                        break;
                    }
                }
            }

            const __m256d zr0 = _mm256_set1_pd(context.reference_real[n]);
            const __m256d zi0 = _mm256_set1_pd(context.reference_imag[n]);
            const __m256d two_zr = _mm256_add_pd(zr0, zr0);
            const __m256d two_zi = _mm256_add_pd(zi0, zi0);

            __m256d next_dzr = _mm256_fmadd_pd(two_zr, dzr, dcr);
            next_dzr = _mm256_fmadd_pd(_mm256_sub_pd(zero, two_zi), dzi, next_dzr);
            next_dzr = _mm256_fmadd_pd(dzr, dzr, next_dzr);
            next_dzr = _mm256_fmadd_pd(_mm256_sub_pd(zero, dzi), dzi, next_dzr);

            __m256d next_dzi = _mm256_fmadd_pd(two_zr, dzi, dci);
            next_dzi = _mm256_fmadd_pd(two_zi, dzr, next_dzi);
            next_dzi = _mm256_fmadd_pd(_mm256_add_pd(dzr, dzr), dzi, next_dzi);

            dzr = _mm256_blendv_pd(dzr, next_dzr, active);
            dzi = _mm256_blendv_pd(dzi, next_dzi, active);
            const int active_bits = _mm256_movemask_pd(active);
            for (int lane = 0; lane < 4; ++lane) {
                iterations[lane] += (active_bits >> lane) & 1;
            }
        }

        for (int lane = 0; lane < 4; ++lane) {
            const int target = col + lane;
            if (target >= context.x_end) {
                break;
            }
            const int iteration = iterations[lane];
            if (context.iterations != nullptr) {
                context.iterations[target] = iteration;
            }
            if (context.row_ptr != nullptr) {
                uint8_t* const pixel_ptr = context.row_ptr + (target * 3);
                pixel_ptr[0] = context.color_map[iteration][0];
                pixel_ptr[1] = context.color_map[iteration][1];
                pixel_ptr[2] = context.color_map[iteration][2];
            }
        }
    }

    if (col < context.x_end) {
        PerturbationRowContext tail = context;
        tail.x_begin = col;
        render_row_perturbation_scalar(tail);
    }
}

// AVX2 BLA row: four double lanes that share one reference-orbit index. A
// block is committed only when every still-active lane is inside its radius
// and the block result does not escape; otherwise the lanes take a regular
// perturbation step. Glitched groups are re-rendered by the scalar BLA kernel,
// so the result never depends on how pixels are packed into lanes.
void render_row_perturbation_bla_avx2(const PerturbationRowContext& context) {
    if (context.smooth_color || context.bla == nullptr ||
        context.reference_points <= context.max_iterations ||
        context.reference_points <= 1 || context.x_end - context.x_begin < 4) {
        render_row_perturbation_bla(context);
        return;
    }

    constexpr double glitch_g = 1e-8;
    const __m256d zero = _mm256_setzero_pd();
    const __m256d four = _mm256_set1_pd(4.0);
    const __m256d all_active = _mm256_castsi256_pd(_mm256_set1_epi64x(-1));
    const __m256d glitch_scale = _mm256_set1_pd(glitch_g);
    const double row_imag =
        context.center_low_imag + ((context.row - (context.height / 2)) * context.delta);
    const __m256d dci = _mm256_set1_pd(row_imag);
    const bool use_sa = context.sa != nullptr && context.sa->term_count > 0 &&
                        context.sa->skip_iterations >= 1 &&
                        context.sa->skip_iterations < context.reference_points &&
                        context.sa->skip_iterations < context.max_iterations;

    int col = context.x_begin;
    for (; col + 3 < context.x_end; col += 4) {
        const double base = static_cast<double>(col - (context.width / 2)) * context.delta;
        const __m256d dcr = _mm256_set_pd(
            context.center_low_real + base + (3.0 * context.delta),
            context.center_low_real + base + (2.0 * context.delta),
            context.center_low_real + base + context.delta,
            context.center_low_real + base);

        __m256d dzr = zero;
        __m256d dzi = zero;
        std::int32_t iterations[4] = {0, 0, 0, 0};
        __m256d active = all_active;
        int iter = 0;
        bool restart_scalar = false;

        if (use_sa) {
            const mandelbrot::SeriesApproximation& sa = *context.sa;
            const int terms = std::min(sa.term_count, mandelbrot::max_series_terms);
            const auto& last = sa.coefficients[static_cast<std::size_t>(terms - 1)];
            __m256d wr = _mm256_set1_pd(last.real());
            __m256d wi = _mm256_set1_pd(last.imag());
            for (int index = terms - 2; index >= 0; --index) {
                const auto& coefficient = sa.coefficients[static_cast<std::size_t>(index)];
                const __m256d cr = _mm256_set1_pd(coefficient.real());
                const __m256d ci = _mm256_set1_pd(coefficient.imag());
                // Same complex multiply/add order as the scalar Horner loop.
                const __m256d next_r = _mm256_add_pd(
                    _mm256_sub_pd(_mm256_mul_pd(wr, dcr), _mm256_mul_pd(wi, dci)), cr);
                const __m256d next_i = _mm256_add_pd(
                    _mm256_add_pd(_mm256_mul_pd(wr, dci), _mm256_mul_pd(wi, dcr)), ci);
                wr = next_r;
                wi = next_i;
            }
            const __m256d w_real = _mm256_sub_pd(
                _mm256_mul_pd(wr, dcr), _mm256_mul_pd(wi, dci));
            const __m256d w_imag = _mm256_add_pd(
                _mm256_mul_pd(wr, dci), _mm256_mul_pd(wi, dcr));
            const int skip = sa.skip_iterations;
            const __m256d zr = _mm256_add_pd(
                _mm256_set1_pd(context.reference_real[skip]), w_real);
            const __m256d zi = _mm256_add_pd(
                _mm256_set1_pd(context.reference_imag[skip]), w_imag);
            const __m256d magnitude = _mm256_fmadd_pd(zr, zr, _mm256_mul_pd(zi, zi));
            const __m256d inside = _mm256_cmp_pd(magnitude, four, _CMP_LT_OQ);
            if (_mm256_movemask_pd(inside) != 0xF) {
                // At least one lane is outside the approximation's valid
                // region (or non-finite); let the scalar BLA kernel decide
                // per pixel and restart from iter 0 if needed.
                PerturbationRowContext group = context;
                group.x_begin = col;
                group.x_end = col + 4;
                render_row_perturbation_bla(group);
                continue;
            }
            dzr = w_real;
            dzi = w_imag;
            iter = skip;
            for (int lane = 0; lane < 4; ++lane) {
                iterations[lane] = iter;
            }
        }

        while (iter < context.max_iterations) {
            int active_bits = _mm256_movemask_pd(active);
            if (active_bits == 0) {
                break;
            }

            // Same top-of-loop order as the scalar BLA kernel; iter 0 has
            // z = 0 and skips both tests.
            __m256d magnitude = zero;
            if (iter > 0) {
                const __m256d zr = _mm256_add_pd(
                    _mm256_set1_pd(context.reference_real[iter]), dzr);
                const __m256d zi = _mm256_add_pd(
                    _mm256_set1_pd(context.reference_imag[iter]), dzi);
                magnitude = _mm256_fmadd_pd(zr, zr, _mm256_mul_pd(zi, zi));

                const __m256d escaped = _mm256_and_pd(
                    _mm256_cmp_pd(magnitude, four, _CMP_GE_OQ), active);
                if (_mm256_movemask_pd(escaped) != 0) {
                    active = _mm256_andnot_pd(escaped, active);
                    active_bits = _mm256_movemask_pd(active);
                    if (active_bits == 0) {
                        break;
                    }
                }

                const double reference_real = context.reference_real[iter];
                const double reference_imag = context.reference_imag[iter];
                const double reference_magnitude =
                    (reference_real * reference_real) + (reference_imag * reference_imag);
                const __m256d glitched = _mm256_and_pd(
                    _mm256_cmp_pd(magnitude,
                                  _mm256_mul_pd(glitch_scale,
                                                _mm256_set1_pd(reference_magnitude)),
                                  _CMP_LT_OQ),
                    active);
                if (_mm256_movemask_pd(glitched) != 0) {
                    // The scalar kernel finishes glitched pixels with direct
                    // double iteration; redo the group there for exactness.
                    restart_scalar = true;
                    break;
                }
            }

            bool skipped = false;
            for (const mandelbrot::BlaEntry& entry :
                 context.bla->by_start[static_cast<std::size_t>(iter)]) {
                if (iter + entry.length > context.max_iterations) {
                    continue;
                }
                const __m256d radius = _mm256_set1_pd(entry.radius);
                const __m256d dz_magnitude =
                    _mm256_fmadd_pd(dzr, dzr, _mm256_mul_pd(dzi, dzi));
                const __m256d inside = _mm256_cmp_pd(
                    dz_magnitude, _mm256_mul_pd(radius, radius), _CMP_LT_OQ);
                if ((_mm256_movemask_pd(inside) & active_bits) != active_bits) {
                    continue;
                }

                const __m256d a_real = _mm256_set1_pd(entry.a_real);
                const __m256d a_imag = _mm256_set1_pd(entry.a_imag);
                const __m256d b_real = _mm256_set1_pd(entry.b_real);
                const __m256d b_imag = _mm256_set1_pd(entry.b_imag);
                const __m256d new_r = _mm256_add_pd(
                    _mm256_sub_pd(_mm256_mul_pd(a_real, dzr), _mm256_mul_pd(a_imag, dzi)),
                    _mm256_sub_pd(_mm256_mul_pd(b_real, dcr), _mm256_mul_pd(b_imag, dci)));
                const __m256d new_i = _mm256_add_pd(
                    _mm256_add_pd(_mm256_mul_pd(a_real, dzi), _mm256_mul_pd(a_imag, dzr)),
                    _mm256_add_pd(_mm256_mul_pd(b_real, dci), _mm256_mul_pd(b_imag, dcr)));

                const __m256d escaped_r = _mm256_add_pd(
                    _mm256_set1_pd(context.reference_real[iter + entry.length]), new_r);
                const __m256d escaped_i = _mm256_add_pd(
                    _mm256_set1_pd(context.reference_imag[iter + entry.length]), new_i);
                const __m256d block_magnitude = _mm256_fmadd_pd(
                    escaped_r, escaped_r, _mm256_mul_pd(escaped_i, escaped_i));
                const __m256d block_escaped = _mm256_and_pd(
                    _mm256_cmp_pd(block_magnitude, four, _CMP_GE_OQ), active);
                if (_mm256_movemask_pd(block_escaped) != 0) {
                    // The scalar kernel would refine this block for the
                    // escaping lane; single-stepping the group is the
                    // conservative equivalent.
                    break;
                }

                dzr = new_r;
                dzi = new_i;
                iter += entry.length;
                for (int lane = 0; lane < 4; ++lane) {
                    iterations[lane] += ((active_bits >> lane) & 1) * entry.length;
                }
                skipped = true;
                break;
            }
            if (skipped) {
                continue;
            }

            const __m256d zr0 = _mm256_set1_pd(context.reference_real[iter]);
            const __m256d zi0 = _mm256_set1_pd(context.reference_imag[iter]);
            const __m256d two_zr = _mm256_add_pd(zr0, zr0);
            const __m256d two_zi = _mm256_add_pd(zi0, zi0);

            __m256d next_dzr = _mm256_fmadd_pd(two_zr, dzr, dcr);
            next_dzr = _mm256_fmadd_pd(_mm256_sub_pd(zero, two_zi), dzi, next_dzr);
            next_dzr = _mm256_fmadd_pd(dzr, dzr, next_dzr);
            next_dzr = _mm256_fmadd_pd(_mm256_sub_pd(zero, dzi), dzi, next_dzr);

            __m256d next_dzi = _mm256_fmadd_pd(two_zr, dzi, dci);
            next_dzi = _mm256_fmadd_pd(two_zi, dzr, next_dzi);
            next_dzi = _mm256_fmadd_pd(_mm256_add_pd(dzr, dzr), dzi, next_dzi);

            dzr = _mm256_blendv_pd(dzr, next_dzr, active);
            dzi = _mm256_blendv_pd(dzi, next_dzi, active);
            for (int lane = 0; lane < 4; ++lane) {
                iterations[lane] += (active_bits >> lane) & 1;
            }
            ++iter;
        }

        if (restart_scalar) {
            PerturbationRowContext group = context;
            group.x_begin = col;
            group.x_end = col + 4;
            render_row_perturbation_bla(group);
            continue;
        }

        for (int lane = 0; lane < 4; ++lane) {
            const int target = col + lane;
            if (target >= context.x_end) {
                break;
            }
            const int iteration = iterations[lane];
            if (context.iterations != nullptr) {
                context.iterations[target] = iteration;
            }
            if (context.row_ptr != nullptr) {
                uint8_t* const pixel_ptr = context.row_ptr + (target * 3);
                pixel_ptr[0] = context.color_map[iteration][0];
                pixel_ptr[1] = context.color_map[iteration][1];
                pixel_ptr[2] = context.color_map[iteration][2];
            }
        }
    }

    if (col < context.x_end) {
        PerturbationRowContext tail = context;
        tail.x_begin = col;
        render_row_perturbation_bla(tail);
    }
}
