#include "MandelbrotKernel.h"
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace {

constexpr double glitch_g = 1e-8;

#if defined(MANDELBROT_EXPLORER_WASM_NO_FMA)
// Emscripten's std::fma is a slow software implementation; WASM has no
// hardware fma. Use a plain multiply-add in the WASM build (the browser path
// is not required to be bit-identical to the native scalar reference).
inline double perturbation_fma(double a, double b, double c) {
    return (a * b) + c;
}
#else
inline double perturbation_fma(double a, double b, double c) {
    return std::fma(a, b, c);
}
#endif

void write_pixel(const PerturbationRowContext& context, int col, int iteration,
                 double escape_r2 = 0.0) {
    if (context.iterations != nullptr) {
        context.iterations[col] = iteration;
    }
    if (context.row_ptr != nullptr) {
        uint8_t* const pixel_ptr = context.row_ptr + (col * 3);
        mandelbrot::write_pixel_color(pixel_ptr, context.color_map, context.max_iterations,
                                      iteration, escape_r2,
                                      context.smooth_color && iteration < context.max_iterations);
    }
}

// Retries one glitched pixel with a secondary reference orbit from iteration 0.
// Returns -1 when that reference also glitches or does not cover max_iterations.
auto render_with_secondary_reference(const mandelbrot::SecondaryReferenceOrbit& reference,
                                     double dc_real, double dc_imag,
                                     int max_iterations, double& escape_r2) -> int {
    escape_r2 = 0.0;
    const int orbit_points = static_cast<int>(reference.size());
    if (orbit_points <= max_iterations) {
        return -1;
    }
    double dzr = 0.0;
    double dzi = 0.0;
    int iter = 0;
    while (iter < max_iterations) {
        const double zr = reference.real[static_cast<std::size_t>(iter)] + dzr;
        const double zi = reference.imag[static_cast<std::size_t>(iter)] + dzi;
        const double magnitude = (zr * zr) + (zi * zi);
        if (magnitude >= 4.0) {
            escape_r2 = magnitude;
            break;
        }
        if (iter > 0) {
            const double ref_real = reference.real[static_cast<std::size_t>(iter)];
            const double ref_imag = reference.imag[static_cast<std::size_t>(iter)];
            const double ref_magnitude = (ref_real * ref_real) + (ref_imag * ref_imag);
            if (magnitude < glitch_g * ref_magnitude) {
                return -1;
            }
        }
        if (iter + 1 >= orbit_points) {
            return -1;
        }
        const double two_zr = 2.0 * reference.real[static_cast<std::size_t>(iter)];
        const double two_zi = 2.0 * reference.imag[static_cast<std::size_t>(iter)];
        double next_r = perturbation_fma(two_zr, dzr, dc_real);
        next_r = perturbation_fma(-two_zi, dzi, next_r);
        next_r = perturbation_fma(dzr, dzr, next_r);
        next_r = perturbation_fma(-dzi, dzi, next_r);
        double next_i = perturbation_fma(two_zr, dzi, dc_imag);
        next_i = perturbation_fma(two_zi, dzr, next_i);
        next_i = perturbation_fma(2.0 * dzr, dzi, next_i);
        dzr = next_r;
        dzi = next_i;
        ++iter;
    }
    return iter;
}

auto resolve_glitch_with_secondary_orbits(const PerturbationRowContext& context,
                                          double c_real, double c_imag,
                                          double& escape_r2) -> int {
    escape_r2 = 0.0;
    if (context.secondary_orbits == nullptr || context.secondary_orbit_count <= 0) {
        return -1;
    }
    for (int index = 0; index < context.secondary_orbit_count; ++index) {
        const mandelbrot::SecondaryReferenceOrbit& reference =
            context.secondary_orbits[index];
        if (reference.empty()) {
            continue;
        }
        const double dc_real = c_real - reference.offset_real;
        const double dc_imag = c_imag - reference.offset_imag;
        double secondary_r2 = 0.0;
        const int result = render_with_secondary_reference(
            reference, dc_real, dc_imag, context.max_iterations, secondary_r2);
        if (result >= 0) {
            escape_r2 = secondary_r2;
            return result;
        }
    }
    return -1;
}

} // namespace

// Scalar fallback and reference implementation for the perturbation row. The
// AVX2 kernel mirrors this operation order; keep them in sync.
void render_row_perturbation_scalar(const PerturbationRowContext& context) {
    const int orbit_points = context.reference_points;
    if (orbit_points <= 0) {
        return;
    }
    const double row_offset =
        context.center_low_imag + ((context.row - (context.height / 2)) * context.delta);
    const double center_real = orbit_points >= 2 ? context.reference_real[1] : 0.0;
    const double center_imag = orbit_points >= 2 ? context.reference_imag[1] : 0.0;

    for (int col = context.x_begin; col < context.x_end; ++col) {
        const double delta_real =
            context.center_low_real + ((col - (context.width / 2)) * context.delta);
        const double delta_imag = row_offset;
        double escape_r2 = 0.0;
        if (orbit_points <= context.max_iterations) {
            const int rebased = resolve_glitch_with_secondary_orbits(
                context, delta_real, delta_imag, escape_r2);
            if (rebased >= 0) {
                write_pixel(context, col, rebased, escape_r2);
                continue;
            }
        }
        double dzr = 0.0;
        double dzi = 0.0;
        int iter = 0;

        while (iter < context.max_iterations) {
            const double zr = context.reference_real[iter] + dzr;
            const double zi = context.reference_imag[iter] + dzi;
            const double magnitude = (zr * zr) + (zi * zi);
            if (magnitude >= 4.0) {
                escape_r2 = magnitude;
                break;
            }

            if (iter + 1 >= orbit_points) {
                // The reference orbit ended before max_iterations; finish with
                // ordinary double iteration from the current absolute position.
                const double cr = center_real + delta_real;
                const double ci = center_imag + delta_imag;
                double next_zr = zr;
                double next_zi = zi;
                while (iter < context.max_iterations &&
                       (next_zr * next_zr) + (next_zi * next_zi) < 4.0) {
                    const double zr2 = next_zr * next_zr;
                    const double zi2 = next_zi * next_zi;
                    next_zi = (2.0 * next_zr * next_zi) + ci;
                    next_zr = zr2 - zi2 + cr;
                    ++iter;
                }
                if (iter < context.max_iterations) {
                    escape_r2 =
                        (next_zr * next_zr) + (next_zi * next_zi);
                }
                break;
            }

            const double two_zr = 2.0 * context.reference_real[iter];
            const double two_zi = 2.0 * context.reference_imag[iter];
            double next_dzr = perturbation_fma(two_zr, dzr, delta_real);
            next_dzr = perturbation_fma(-two_zi, dzi, next_dzr);
            next_dzr = perturbation_fma(dzr, dzr, next_dzr);
            next_dzr = perturbation_fma(-dzi, dzi, next_dzr);
            double next_dzi = perturbation_fma(two_zr, dzi, delta_imag);
            next_dzi = perturbation_fma(two_zi, dzr, next_dzi);
            next_dzi = perturbation_fma(2.0 * dzr, dzi, next_dzi);
            dzr = next_dzr;
            dzi = next_dzi;
            ++iter;
        }

        write_pixel(context, col, iter, escape_r2);
    }
}

// Bivariate-linear approximation path. Falls back to scalar perturbation when
// no table is supplied or the reference orbit ends; glitched pixels fall back
// to direct double iteration (a conservative rebase until a true secondary
// reference orbit is available).
void render_row_perturbation_bla(const PerturbationRowContext& context) {
    if (context.bla == nullptr || context.reference_points <= context.max_iterations ||
        context.reference_points <= 1) {
        render_row_perturbation_scalar(context);
        return;
    }
    const int orbit_points = context.reference_points;
    const double row_offset =
        context.center_low_imag + ((context.row - (context.height / 2)) * context.delta);
    const double center_real = context.reference_real[1];
    const double center_imag = context.reference_imag[1];

    const auto direct_finish = [&](double zr, double zi, double cr, double ci, int& iter,
                                   double& escape_r2) {
        while (iter < context.max_iterations && (zr * zr) + (zi * zi) < 4.0) {
            const double zr2 = zr * zr;
            const double zi2 = zi * zi;
            zi = (2.0 * zr * zi) + ci;
            zr = zr2 - zi2 + cr;
            ++iter;
        }
        if (iter < context.max_iterations) {
            escape_r2 = (zr * zr) + (zi * zi);
        }
    };

    for (int col = context.x_begin; col < context.x_end; ++col) {
        const double c_real =
            context.center_low_real + ((col - (context.width / 2)) * context.delta);
        const double c_imag = row_offset;
        double dzr = 0.0;
        double dzi = 0.0;
        int iter = 0;
        double escape_r2 = 0.0;
        if (context.sa != nullptr && context.sa->term_count > 0) {
            const int skip = context.sa->skip_iterations;
            if (skip >= 1 && skip < orbit_points && skip < context.max_iterations) {
                const std::complex<double> w =
                    mandelbrot::evaluate_series_approximation(*context.sa, c_real, c_imag);
                if (std::isfinite(w.real()) && std::isfinite(w.imag())) {
                    const double zr = context.reference_real[skip] + w.real();
                    const double zi = context.reference_imag[skip] + w.imag();
                    if ((zr * zr) + (zi * zi) < 4.0) {
                        dzr = w.real();
                        dzi = w.imag();
                        iter = skip;
                    }
                }
            }
        }

        while (iter < context.max_iterations) {
            if (iter + 1 >= orbit_points) {
                const double zr = context.reference_real[iter] + dzr;
                const double zi = context.reference_imag[iter] + dzi;
                direct_finish(zr, zi, center_real + c_real, center_imag + c_imag, iter,
                              escape_r2);
                break;
            }
            const double zr = context.reference_real[iter] + dzr;
            const double zi = context.reference_imag[iter] + dzi;
            const double magnitude = (zr * zr) + (zi * zi);
            if (magnitude >= 4.0) {
                escape_r2 = magnitude;
                break;
            }
            const double ref_magnitude =
                (context.reference_real[iter] * context.reference_real[iter]) +
                (context.reference_imag[iter] * context.reference_imag[iter]);
            if (iter > 0 && magnitude < glitch_g * ref_magnitude) {
                const int rebased = resolve_glitch_with_secondary_orbits(
                    context, c_real, c_imag, escape_r2);
                if (rebased >= 0) {
                    iter = rebased;
                } else {
                    direct_finish(zr, zi, center_real + c_real, center_imag + c_imag, iter,
                                  escape_r2);
                }
                break;
            }

            bool skipped = false;
            for (const mandelbrot::BlaEntry& entry :
                 context.bla->by_start[static_cast<std::size_t>(iter)]) {
                if (iter + entry.length > context.max_iterations) {
                    continue;
                }
                if ((dzr * dzr) + (dzi * dzi) >= entry.radius * entry.radius) {
                    continue;
                }
                const double old_r = dzr;
                const double old_i = dzi;
                const int old_iter = iter;
                const double new_r =
                    (entry.a_real * dzr - entry.a_imag * dzi) +
                    (entry.b_real * c_real - entry.b_imag * c_imag);
                const double new_i =
                    (entry.a_real * dzi + entry.a_imag * dzr) +
                    (entry.b_real * c_imag + entry.b_imag * c_real);
                dzr = new_r;
                dzi = new_i;
                iter += entry.length;
                const double escaped_r = context.reference_real[iter] + dzr;
                const double escaped_i = context.reference_imag[iter] + dzi;
                if ((escaped_r * escaped_r) + (escaped_i * escaped_i) >= 4.0) {
                    // The block contains the escape; find the exact count.
                    dzr = old_r;
                    dzi = old_i;
                    iter = old_iter;
                    for (int step = 0; step < entry.length && iter < context.max_iterations;
                         ++step) {
                        const double step_zr = context.reference_real[iter] + dzr;
                        const double step_zi = context.reference_imag[iter] + dzi;
                        if ((step_zr * step_zr) + (step_zi * step_zi) >= 4.0) {
                            break;
                        }
                        const double two_zr = 2.0 * context.reference_real[iter];
                        const double two_zi = 2.0 * context.reference_imag[iter];
                        double next_r = perturbation_fma(two_zr, dzr, c_real);
                        next_r = perturbation_fma(-two_zi, dzi, next_r);
                        next_r = perturbation_fma(dzr, dzr, next_r);
                        next_r = perturbation_fma(-dzi, dzi, next_r);
                        double next_i = perturbation_fma(two_zr, dzi, c_imag);
                        next_i = perturbation_fma(two_zi, dzr, next_i);
                        next_i = perturbation_fma(2.0 * dzr, dzi, next_i);
                        dzr = next_r;
                        dzi = next_i;
                        ++iter;
                    }
                }
                skipped = true;
                break;
            }
            if (skipped) {
                continue;
            }

            const double two_zr = 2.0 * context.reference_real[iter];
            const double two_zi = 2.0 * context.reference_imag[iter];
            double next_r = perturbation_fma(two_zr, dzr, c_real);
            next_r = perturbation_fma(-two_zi, dzi, next_r);
            next_r = perturbation_fma(dzr, dzr, next_r);
            next_r = perturbation_fma(-dzi, dzi, next_r);
            double next_i = perturbation_fma(two_zr, dzi, c_imag);
            next_i = perturbation_fma(two_zi, dzr, next_i);
            next_i = perturbation_fma(2.0 * dzr, dzi, next_i);
            dzr = next_r;
            dzi = next_i;
            ++iter;
        }

        write_pixel(context, col, iter, escape_r2);
    }
}
