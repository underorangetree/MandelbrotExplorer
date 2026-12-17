#include "SeriesApproximation.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <limits>
#include <memory>
#include <vector>

namespace mandelbrot {
namespace {

auto finite_complex(std::complex<double> value) -> bool {
    return std::isfinite(value.real()) && std::isfinite(value.imag());
}

// Simulates the scalar perturbation recurrence starting at `start_iteration`
// with initial perturbation (dzr, dzi) and returns the escape iteration
// (or max_iterations when the orbit stays bounded). Used to verify that
// starting from the series approximation gives the same escape count as the
// exact recurrence; this also catches error amplification along repelling
// reference orbits that a static tail bound misses.
auto simulate_escape_iteration(const ReferenceOrbit& orbit, double dc_real, double dc_imag,
                               int start_iteration, double dzr, double dzi,
                               int max_iterations) -> int {
    for (int iter = start_iteration; iter < max_iterations; ++iter) {
        const double zr = orbit.real[static_cast<std::size_t>(iter)] + dzr;
        const double zi = orbit.imag[static_cast<std::size_t>(iter)] + dzi;
        const double magnitude = (zr * zr) + (zi * zi);
        if (!std::isfinite(magnitude)) {
            return -1;
        }
        if (magnitude >= 4.0) {
            return iter;
        }
        const double two_zr = 2.0 * orbit.real[static_cast<std::size_t>(iter)];
        const double two_zi = 2.0 * orbit.imag[static_cast<std::size_t>(iter)];
        const double next_r =
            (two_zr * dzr) - (two_zi * dzi) + (dzr * dzr) - (dzi * dzi) + dc_real;
        const double next_i =
            (two_zr * dzi) + (two_zi * dzr) + (2.0 * dzr * dzi) + dc_imag;
        if (!std::isfinite(next_r) || !std::isfinite(next_i)) {
            return -1;
        }
        dzr = next_r;
        dzi = next_i;
    }
    return max_iterations;
}

// Verifies a candidate polynomial by comparing the escape iteration from the
// series skip against the exact recurrence at sample points covering the
// view's outer radius and half radius.
auto validate_series_approximation(const ReferenceOrbit& orbit,
                                   const SeriesApproximation& approximation,
                                   double c_max, double /*epsilon*/) -> bool {
    const int skip = approximation.skip_iterations;
    const int points = static_cast<int>(orbit.size());
    if (skip <= 0 || skip >= points) {
        return false;
    }
    const int max_iterations = points - 1;
    constexpr double diagonal = 0.70710678118654752440;
    constexpr double directions[8][2] = {
        {1.0, 0.0}, {-1.0, 0.0}, {0.0, 1.0}, {0.0, -1.0},
        {diagonal, diagonal}, {-diagonal, diagonal},
        {diagonal, -diagonal}, {-diagonal, -diagonal},
    };
    constexpr double radii[2] = {1.0, 0.5};
    for (const double radius_scale : radii) {
        for (const auto& direction : directions) {
            const double dc_real = c_max * radius_scale * direction[0];
            const double dc_imag = c_max * radius_scale * direction[1];
            const int exact = simulate_escape_iteration(
                orbit, dc_real, dc_imag, 0, 0.0, 0.0, max_iterations);
            if (exact < 0) {
                return false;
            }
            const std::complex<double> approximated =
                evaluate_series_approximation(approximation, dc_real, dc_imag);
            if (!finite_complex(approximated)) {
                return false;
            }
            int predicted = exact;
            const double zr = orbit.real[static_cast<std::size_t>(skip)] + approximated.real();
            const double zi = orbit.imag[static_cast<std::size_t>(skip)] + approximated.imag();
            if ((zr * zr) + (zi * zi) < 4.0) {
                predicted = simulate_escape_iteration(
                    orbit, dc_real, dc_imag, skip, approximated.real(), approximated.imag(),
                    max_iterations);
            }
            if (predicted < 0 || std::abs(predicted - exact) > 2) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

namespace {

auto build_series_impl(const ReferenceOrbit& orbit, double c_max, int min_terms,
                       int max_terms, double epsilon)
    -> std::shared_ptr<SeriesApproximation> {
    const int points = static_cast<int>(orbit.size());
    const int low_terms = std::clamp(min_terms, 1, max_series_terms);
    const int high_terms = std::clamp(max_terms, low_terms, max_series_terms);
    if (points < 6 || !(c_max > 0.0) || !(epsilon > 0.0)) {
        return nullptr;
    }
    // Compute two extra terms for a simple tail-error estimate.
    const int orders = high_terms + 2;
    std::vector<std::complex<double>> coefficients(static_cast<std::size_t>(orders),
                                                   std::complex<double>{});
    std::vector<std::complex<double>> next(static_cast<std::size_t>(orders),
                                          std::complex<double>{});
    std::vector<double> c_powers(static_cast<std::size_t>(orders) + 1, 1.0);
    for (int order = 1; order <= orders; ++order) {
        c_powers[static_cast<std::size_t>(order)] =
            c_powers[static_cast<std::size_t>(order - 1)] * c_max;
    }

    std::shared_ptr<SeriesApproximation> best;
    const int max_skip = points - 2;
    const int min_skip = std::max(32, points / 16);
    for (int n = 1; n <= max_skip; ++n) {
        const std::complex<double> z{orbit.real[static_cast<std::size_t>(n - 1)],
                                     orbit.imag[static_cast<std::size_t>(n - 1)]};
        next[0] = (2.0 * z * coefficients[0]) + 1.0;
        for (int k = 1; k < orders; ++k) {
            std::complex<double> sum{};
            for (int i = 0; i < k; ++i) {
                sum += coefficients[static_cast<std::size_t>(i)] *
                       coefficients[static_cast<std::size_t>(k - 1 - i)];
            }
            next[static_cast<std::size_t>(k)] =
                (2.0 * z * coefficients[static_cast<std::size_t>(k)]) + sum;
        }
        coefficients.swap(next);

        if (n < min_skip) {
            continue;
        }
        bool finite = true;
        for (int k = 0; k < orders; ++k) {
            finite = finite && finite_complex(coefficients[static_cast<std::size_t>(k)]);
        }
        if (!finite) {
            break;
        }

        // Pick the fewest terms whose tail is within tolerance at the largest
        // |delta c|. Only trust the truncation bound when the scaled tail
        // terms are decreasing: when the reference orbit is repelling (for
        // example near a Misiurewicz point) the series coefficients can grow
        // faster than c_max shrinks, making the first two tail terms a poor
        // (or even misleading) estimate of the full remainder.
        int chosen_terms = 0;
        double chosen_error = 0.0;
        for (int terms = low_terms; terms <= high_terms; ++terms) {
            const double first_tail =
                std::abs(coefficients[static_cast<std::size_t>(terms)]) *
                c_powers[static_cast<std::size_t>(terms + 1)];
            if (!(first_tail <= epsilon)) {
                continue;
            }
            double previous = first_tail;
            double max_ratio = 0.0;
            bool decreasing = true;
            for (int order = terms + 2; order <= orders; ++order) {
                const double current =
                    std::abs(coefficients[static_cast<std::size_t>(order - 1)]) *
                    c_powers[static_cast<std::size_t>(order)];
                const double ratio =
                    previous > 0.0 ? current / previous
                                   : (current == 0.0 ? 0.0 : std::numeric_limits<double>::infinity());
                if (!(ratio < 1.0)) {
                    decreasing = false;
                    break;
                }
                max_ratio = std::max(max_ratio, ratio);
                previous = current;
            }
            if (!decreasing || !(max_ratio < 1.0)) {
                continue;
            }
            const double error_bound = first_tail / (1.0 - max_ratio);
            if (error_bound <= epsilon) {
                chosen_terms = terms;
                chosen_error = error_bound;
                break;
            }
        }
        if (chosen_terms == 0) {
            // A later n can reduce the tail again, so keep scanning; the last
            // valid n wins.
            continue;
        }

        auto candidate = std::make_shared<SeriesApproximation>();
        candidate->skip_iterations = n;
        candidate->term_count = chosen_terms;
        candidate->radius = c_max;
        candidate->error_bound = chosen_error;
        for (int k = 0; k < chosen_terms; ++k) {
            candidate->coefficients[static_cast<std::size_t>(k)] =
                coefficients[static_cast<std::size_t>(k)];
        }
        best = std::move(candidate);
    }
    if (best != nullptr &&
        !validate_series_approximation(orbit, *best, c_max, epsilon)) {
        return nullptr;
    }
    return best;
}

} // namespace

auto build_series_approximation(const ReferenceOrbit& orbit, double c_max,
                                int max_terms, double epsilon)
    -> std::shared_ptr<SeriesApproximation> {
    const int terms = std::clamp(max_terms, 1, max_series_terms);
    return build_series_impl(orbit, c_max, terms, terms, epsilon);
}

auto build_auto_series_approximation(const ReferenceOrbit& orbit, double c_max,
                                     int min_terms, int max_terms, double epsilon)
    -> std::shared_ptr<SeriesApproximation> {
    return build_series_impl(orbit, c_max, min_terms, max_terms, epsilon);
}

auto evaluate_series_approximation(const SeriesApproximation& approximation,
                                   double delta_real, double delta_imag)
    -> std::complex<double> {
    const int terms = std::clamp(approximation.term_count, 0, max_series_terms);
    if (terms == 0) {
        return {};
    }
    const std::complex<double>& highest =
        approximation.coefficients[static_cast<std::size_t>(terms - 1)];
    double value_real = highest.real();
    double value_imag = highest.imag();
    for (int index = terms - 2; index >= 0; --index) {
        const std::complex<double>& coefficient =
            approximation.coefficients[static_cast<std::size_t>(index)];
        const double next_real =
            (value_real * delta_real - value_imag * delta_imag) + coefficient.real();
        const double next_imag =
            (value_real * delta_imag + value_imag * delta_real) + coefficient.imag();
        value_real = next_real;
        value_imag = next_imag;
    }
    return {(value_real * delta_real) - (value_imag * delta_imag),
            (value_real * delta_imag) + (value_imag * delta_real)};
}

} // namespace mandelbrot
