#include "MandelbrotKernel.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <arm_neon.h>

namespace {

inline auto any_lane(uint64x2_t mask) -> bool {
    return vgetq_lane_u64(mask, 0) != 0 || vgetq_lane_u64(mask, 1) != 0;
}

} // namespace

// NEON BLA row: two double lanes sharing one reference-orbit index. Same
// block-commit rule as the AVX2/AVX-512 kernels: only use a block when both
// active lanes are inside its radius and the block result does not escape.
void render_row_perturbation_bla_neon(const PerturbationRowContext& context) {
    if (context.smooth_color || context.bla == nullptr ||
        context.reference_points <= context.max_iterations ||
        context.reference_points <= 1 || context.x_end - context.x_begin < 2) {
        render_row_perturbation_bla(context);
        return;
    }

    constexpr double glitch_g = 1e-8;
    const float64x2_t zero = vdupq_n_f64(0.0);
    const float64x2_t four = vdupq_n_f64(4.0);
    const float64x2_t glitch_scale = vdupq_n_f64(glitch_g);
    const uint64x2_t all_active = vdupq_n_u64(~0ULL);
    const double row_imag =
        context.center_low_imag + ((context.row - (context.height / 2)) * context.delta);
    const float64x2_t dci = vdupq_n_f64(row_imag);
    const bool use_sa = context.sa != nullptr && context.sa->term_count > 0 &&
                        context.sa->skip_iterations >= 1 &&
                        context.sa->skip_iterations < context.reference_points &&
                        context.sa->skip_iterations < context.max_iterations;

    int col = context.x_begin;
    for (; col + 1 < context.x_end; col += 2) {
        const double base = static_cast<double>(col - (context.width / 2)) * context.delta;
        const double dcr_values[2] = {
            context.center_low_real + base,
            context.center_low_real + base + context.delta,
        };
        const float64x2_t dcr = vld1q_f64(dcr_values);

        float64x2_t dzr = zero;
        float64x2_t dzi = zero;
        std::int32_t iterations[2] = {0, 0};
        uint64x2_t active = all_active;
        int iter = 0;
        bool restart_scalar = false;

        if (use_sa) {
            const mandelbrot::SeriesApproximation& sa = *context.sa;
            const int terms = std::min(sa.term_count, mandelbrot::max_series_terms);
            const auto& last = sa.coefficients[static_cast<std::size_t>(terms - 1)];
            float64x2_t wr = vdupq_n_f64(last.real());
            float64x2_t wi = vdupq_n_f64(last.imag());
            for (int index = terms - 2; index >= 0; --index) {
                const auto& coefficient = sa.coefficients[static_cast<std::size_t>(index)];
                const float64x2_t cr = vdupq_n_f64(coefficient.real());
                const float64x2_t ci = vdupq_n_f64(coefficient.imag());
                // Same complex multiply/add order as the scalar Horner loop.
                const float64x2_t next_r = vaddq_f64(
                    vsubq_f64(vmulq_f64(wr, dcr), vmulq_f64(wi, dci)), cr);
                const float64x2_t next_i = vaddq_f64(
                    vaddq_f64(vmulq_f64(wr, dci), vmulq_f64(wi, dcr)), ci);
                wr = next_r;
                wi = next_i;
            }
            const float64x2_t w_real =
                vsubq_f64(vmulq_f64(wr, dcr), vmulq_f64(wi, dci));
            const float64x2_t w_imag =
                vaddq_f64(vmulq_f64(wr, dci), vmulq_f64(wi, dcr));
            const int skip = sa.skip_iterations;
            const float64x2_t zr = vaddq_f64(
                vdupq_n_f64(context.reference_real[skip]), w_real);
            const float64x2_t zi = vaddq_f64(
                vdupq_n_f64(context.reference_imag[skip]), w_imag);
            const float64x2_t magnitude =
                vfmaq_f64(vmulq_f64(zi, zi), zr, zr);
            const uint64x2_t inside = vcltq_f64(magnitude, four);
            if (any_lane(vbicq_u64(all_active, inside))) {
                // At least one lane is outside the approximation's valid
                // region (or non-finite); let the scalar BLA kernel decide
                // per pixel and restart from iter 0 if needed.
                PerturbationRowContext group = context;
                group.x_begin = col;
                group.x_end = col + 2;
                render_row_perturbation_bla(group);
                continue;
            }
            dzr = w_real;
            dzi = w_imag;
            iter = skip;
            iterations[0] = iter;
            iterations[1] = iter;
        }

        while (iter < context.max_iterations) {
            if (!any_lane(active)) {
                break;
            }

            float64x2_t magnitude = zero;
            if (iter > 0) {
                const float64x2_t zr =
                    vaddq_f64(vdupq_n_f64(context.reference_real[iter]), dzr);
                const float64x2_t zi =
                    vaddq_f64(vdupq_n_f64(context.reference_imag[iter]), dzi);
                magnitude = vfmaq_f64(vmulq_f64(zi, zi), zr, zr);

                const uint64x2_t escaped =
                    vandq_u64(active, vcgeq_f64(magnitude, four));
                if (any_lane(escaped)) {
                    active = vbicq_u64(active, escaped);
                    if (!any_lane(active)) {
                        break;
                    }
                }

                const double reference_real = context.reference_real[iter];
                const double reference_imag = context.reference_imag[iter];
                const double reference_magnitude =
                    (reference_real * reference_real) + (reference_imag * reference_imag);
                const uint64x2_t glitched = vandq_u64(
                    active,
                    vcltq_f64(magnitude,
                              vmulq_f64(glitch_scale, vdupq_n_f64(reference_magnitude))));
                if (any_lane(glitched)) {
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
                const float64x2_t radius = vdupq_n_f64(entry.radius);
                const float64x2_t dz_magnitude =
                    vfmaq_f64(vmulq_f64(dzi, dzi), dzr, dzr);
                const uint64x2_t inside =
                    vcltq_f64(dz_magnitude, vmulq_f64(radius, radius));
                const uint64x2_t missing = vbicq_u64(active, inside);
                if (any_lane(missing)) {
                    continue;
                }

                const float64x2_t a_real = vdupq_n_f64(entry.a_real);
                const float64x2_t a_imag = vdupq_n_f64(entry.a_imag);
                const float64x2_t b_real = vdupq_n_f64(entry.b_real);
                const float64x2_t b_imag = vdupq_n_f64(entry.b_imag);
                const float64x2_t new_r = vaddq_f64(
                    vsubq_f64(vmulq_f64(a_real, dzr), vmulq_f64(a_imag, dzi)),
                    vsubq_f64(vmulq_f64(b_real, dcr), vmulq_f64(b_imag, dci)));
                const float64x2_t new_i = vaddq_f64(
                    vaddq_f64(vmulq_f64(a_real, dzi), vmulq_f64(a_imag, dzr)),
                    vaddq_f64(vmulq_f64(b_real, dci), vmulq_f64(b_imag, dcr)));

                const float64x2_t escaped_r =
                    vaddq_f64(vdupq_n_f64(context.reference_real[iter + entry.length]), new_r);
                const float64x2_t escaped_i =
                    vaddq_f64(vdupq_n_f64(context.reference_imag[iter + entry.length]), new_i);
                const float64x2_t block_magnitude =
                    vfmaq_f64(vmulq_f64(escaped_i, escaped_i), escaped_r, escaped_r);
                const uint64x2_t block_escaped =
                    vandq_u64(active, vcgeq_f64(block_magnitude, four));
                if (any_lane(block_escaped)) {
                    break;
                }

                dzr = new_r;
                dzi = new_i;
                iter += entry.length;
                iterations[0] +=
                    (vgetq_lane_u64(active, 0) != 0) ? entry.length : 0;
                iterations[1] +=
                    (vgetq_lane_u64(active, 1) != 0) ? entry.length : 0;
                skipped = true;
                break;
            }
            if (skipped) {
                continue;
            }

            const float64x2_t zr0 = vdupq_n_f64(context.reference_real[iter]);
            const float64x2_t zi0 = vdupq_n_f64(context.reference_imag[iter]);
            const float64x2_t two_zr = vaddq_f64(zr0, zr0);
            const float64x2_t two_zi = vaddq_f64(zi0, zi0);

            float64x2_t next_dzr = vfmaq_f64(dcr, two_zr, dzr);
            next_dzr = vfmaq_f64(next_dzr, vnegq_f64(two_zi), dzi);
            next_dzr = vfmaq_f64(next_dzr, dzr, dzr);
            next_dzr = vfmaq_f64(next_dzr, vnegq_f64(dzi), dzi);

            float64x2_t next_dzi = vfmaq_f64(dci, two_zr, dzi);
            next_dzi = vfmaq_f64(next_dzi, two_zi, dzr);
            next_dzi = vfmaq_f64(next_dzi, vaddq_f64(dzr, dzr), dzi);

            dzr = vbslq_f64(active, next_dzr, dzr);
            dzi = vbslq_f64(active, next_dzi, dzi);
            iterations[0] += (vgetq_lane_u64(active, 0) != 0) ? 1 : 0;
            iterations[1] += (vgetq_lane_u64(active, 1) != 0) ? 1 : 0;
            ++iter;
        }

        if (restart_scalar) {
            PerturbationRowContext group = context;
            group.x_begin = col;
            group.x_end = col + 2;
            render_row_perturbation_bla(group);
            continue;
        }

        for (int lane = 0; lane < 2; ++lane) {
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
