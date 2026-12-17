#include "MandelbrotKernel.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <immintrin.h>

// AVX-512 BLA row: eight double lanes sharing one reference-orbit index. The
// block-commit rule mirrors the AVX2 kernel: a block is used only when every
// still-active lane is inside its radius and the block result does not escape.
// Wider groups are more conservative than AVX2, so the default "bla" kernel
// stays on AVX2 and this one is available as "bla-avx512" for benchmarking.
void render_row_perturbation_bla_avx512(const PerturbationRowContext& context) {
    if (context.smooth_color || context.bla == nullptr ||
        context.reference_points <= context.max_iterations ||
        context.reference_points <= 1 || context.x_end - context.x_begin < 8) {
        render_row_perturbation_bla(context);
        return;
    }

    constexpr double glitch_g = 1e-8;
    const __m512d zero = _mm512_setzero_pd();
    const __m512d four = _mm512_set1_pd(4.0);
    const __m512d glitch_scale = _mm512_set1_pd(glitch_g);
    const __mmask8 all_active = static_cast<__mmask8>(0xFF);
    const double row_imag =
        context.center_low_imag + ((context.row - (context.height / 2)) * context.delta);
    const __m512d dci = _mm512_set1_pd(row_imag);
    const bool use_sa = context.sa != nullptr && context.sa->term_count > 0 &&
                        context.sa->skip_iterations >= 1 &&
                        context.sa->skip_iterations < context.reference_points &&
                        context.sa->skip_iterations < context.max_iterations;

    int col = context.x_begin;
    for (; col + 7 < context.x_end; col += 8) {
        const double base = static_cast<double>(col - (context.width / 2)) * context.delta;
        const __m512d dcr = _mm512_set_pd(
            context.center_low_real + base + (7.0 * context.delta),
            context.center_low_real + base + (6.0 * context.delta),
            context.center_low_real + base + (5.0 * context.delta),
            context.center_low_real + base + (4.0 * context.delta),
            context.center_low_real + base + (3.0 * context.delta),
            context.center_low_real + base + (2.0 * context.delta),
            context.center_low_real + base + context.delta,
            context.center_low_real + base);

        __m512d dzr = zero;
        __m512d dzi = zero;
        std::int32_t iterations[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        __mmask8 active = all_active;
        int iter = 0;
        bool restart_scalar = false;

        if (use_sa) {
            const mandelbrot::SeriesApproximation& sa = *context.sa;
            const int terms = std::min(sa.term_count, mandelbrot::max_series_terms);
            const auto& last = sa.coefficients[static_cast<std::size_t>(terms - 1)];
            __m512d wr = _mm512_set1_pd(last.real());
            __m512d wi = _mm512_set1_pd(last.imag());
            for (int index = terms - 2; index >= 0; --index) {
                const auto& coefficient = sa.coefficients[static_cast<std::size_t>(index)];
                const __m512d cr = _mm512_set1_pd(coefficient.real());
                const __m512d ci = _mm512_set1_pd(coefficient.imag());
                // Same complex multiply/add order as the scalar Horner loop.
                const __m512d next_r = _mm512_add_pd(
                    _mm512_sub_pd(_mm512_mul_pd(wr, dcr), _mm512_mul_pd(wi, dci)), cr);
                const __m512d next_i = _mm512_add_pd(
                    _mm512_add_pd(_mm512_mul_pd(wr, dci), _mm512_mul_pd(wi, dcr)), ci);
                wr = next_r;
                wi = next_i;
            }
            const __m512d w_real = _mm512_sub_pd(
                _mm512_mul_pd(wr, dcr), _mm512_mul_pd(wi, dci));
            const __m512d w_imag = _mm512_add_pd(
                _mm512_mul_pd(wr, dci), _mm512_mul_pd(wi, dcr));
            const int skip = sa.skip_iterations;
            const __m512d zr = _mm512_add_pd(
                _mm512_set1_pd(context.reference_real[skip]), w_real);
            const __m512d zi = _mm512_add_pd(
                _mm512_set1_pd(context.reference_imag[skip]), w_imag);
            const __m512d magnitude = _mm512_fmadd_pd(zr, zr, _mm512_mul_pd(zi, zi));
            const __mmask8 inside = _mm512_cmp_pd_mask(magnitude, four, _CMP_LT_OQ);
            if (inside != all_active) {
                // At least one lane is outside the approximation's valid
                // region (or non-finite); let the scalar BLA kernel decide
                // per pixel and restart from iter 0 if needed.
                PerturbationRowContext group = context;
                group.x_begin = col;
                group.x_end = col + 8;
                render_row_perturbation_bla(group);
                continue;
            }
            dzr = w_real;
            dzi = w_imag;
            iter = skip;
            for (int lane = 0; lane < 8; ++lane) {
                iterations[lane] = iter;
            }
        }

        while (iter < context.max_iterations) {
            int active_bits = static_cast<int>(active);
            if (active_bits == 0) {
                break;
            }

            __m512d magnitude = zero;
            if (iter > 0) {
                const __m512d zr = _mm512_add_pd(
                    _mm512_set1_pd(context.reference_real[iter]), dzr);
                const __m512d zi = _mm512_add_pd(
                    _mm512_set1_pd(context.reference_imag[iter]), dzi);
                magnitude = _mm512_fmadd_pd(zr, zr, _mm512_mul_pd(zi, zi));

                const __mmask8 escaped = static_cast<__mmask8>(
                    _mm512_cmp_pd_mask(magnitude, four, _CMP_GE_OQ) & active);
                if (escaped != 0) {
                    active = static_cast<__mmask8>(active & ~escaped);
                    active_bits = static_cast<int>(active);
                    if (active_bits == 0) {
                        break;
                    }
                }

                const double reference_real = context.reference_real[iter];
                const double reference_imag = context.reference_imag[iter];
                const double reference_magnitude =
                    (reference_real * reference_real) + (reference_imag * reference_imag);
                const __mmask8 glitched = static_cast<__mmask8>(
                    _mm512_cmp_pd_mask(
                        magnitude,
                        _mm512_mul_pd(glitch_scale, _mm512_set1_pd(reference_magnitude)),
                        _CMP_LT_OQ) &
                    active);
                if (glitched != 0) {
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
                const __m512d radius = _mm512_set1_pd(entry.radius);
                const __m512d dz_magnitude =
                    _mm512_fmadd_pd(dzr, dzr, _mm512_mul_pd(dzi, dzi));
                const __mmask8 inside = _mm512_cmp_pd_mask(
                    dz_magnitude, _mm512_mul_pd(radius, radius), _CMP_LT_OQ);
                if ((inside & active) != active) {
                    continue;
                }

                const __m512d a_real = _mm512_set1_pd(entry.a_real);
                const __m512d a_imag = _mm512_set1_pd(entry.a_imag);
                const __m512d b_real = _mm512_set1_pd(entry.b_real);
                const __m512d b_imag = _mm512_set1_pd(entry.b_imag);
                const __m512d new_r = _mm512_add_pd(
                    _mm512_sub_pd(_mm512_mul_pd(a_real, dzr), _mm512_mul_pd(a_imag, dzi)),
                    _mm512_sub_pd(_mm512_mul_pd(b_real, dcr), _mm512_mul_pd(b_imag, dci)));
                const __m512d new_i = _mm512_add_pd(
                    _mm512_add_pd(_mm512_mul_pd(a_real, dzi), _mm512_mul_pd(a_imag, dzr)),
                    _mm512_add_pd(_mm512_mul_pd(b_real, dci), _mm512_mul_pd(b_imag, dcr)));

                const __m512d escaped_r = _mm512_add_pd(
                    _mm512_set1_pd(context.reference_real[iter + entry.length]), new_r);
                const __m512d escaped_i = _mm512_add_pd(
                    _mm512_set1_pd(context.reference_imag[iter + entry.length]), new_i);
                const __m512d block_magnitude = _mm512_fmadd_pd(
                    escaped_r, escaped_r, _mm512_mul_pd(escaped_i, escaped_i));
                const __mmask8 block_escaped = static_cast<__mmask8>(
                    _mm512_cmp_pd_mask(block_magnitude, four, _CMP_GE_OQ) & active);
                if (block_escaped != 0) {
                    break;
                }

                dzr = new_r;
                dzi = new_i;
                iter += entry.length;
                for (int lane = 0; lane < 8; ++lane) {
                    iterations[lane] += ((active_bits >> lane) & 1) * entry.length;
                }
                skipped = true;
                break;
            }
            if (skipped) {
                continue;
            }

            const __m512d zr0 = _mm512_set1_pd(context.reference_real[iter]);
            const __m512d zi0 = _mm512_set1_pd(context.reference_imag[iter]);
            const __m512d two_zr = _mm512_add_pd(zr0, zr0);
            const __m512d two_zi = _mm512_add_pd(zi0, zi0);

            __m512d next_dzr = _mm512_fmadd_pd(two_zr, dzr, dcr);
            next_dzr = _mm512_fmadd_pd(_mm512_sub_pd(zero, two_zi), dzi, next_dzr);
            next_dzr = _mm512_fmadd_pd(dzr, dzr, next_dzr);
            next_dzr = _mm512_fmadd_pd(_mm512_sub_pd(zero, dzi), dzi, next_dzr);

            __m512d next_dzi = _mm512_fmadd_pd(two_zr, dzi, dci);
            next_dzi = _mm512_fmadd_pd(two_zi, dzr, next_dzi);
            next_dzi = _mm512_fmadd_pd(_mm512_add_pd(dzr, dzr), dzi, next_dzi);

            dzr = _mm512_mask_blend_pd(active, dzr, next_dzr);
            dzi = _mm512_mask_blend_pd(active, dzi, next_dzi);
            for (int lane = 0; lane < 8; ++lane) {
                iterations[lane] += (active_bits >> lane) & 1;
            }
            ++iter;
        }

        if (restart_scalar) {
            PerturbationRowContext group = context;
            group.x_begin = col;
            group.x_end = col + 8;
            render_row_perturbation_bla(group);
            continue;
        }

        for (int lane = 0; lane < 8; ++lane) {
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
