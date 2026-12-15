#include "SeriesApproximation.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <memory>
#include <vector>

namespace mandelbrot {
namespace {

auto finite_complex(std::complex<double> value) -> bool {
    return std::isfinite(value.real()) && std::isfinite(value.imag());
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

        // Pick the fewest terms whose tail K+1/K+2 is within tolerance at the
        // largest |delta c|.
        int chosen_terms = 0;
        double chosen_error = 0.0;
        for (int terms = low_terms; terms <= high_terms; ++terms) {
            const std::complex<double> tail =
                coefficients[static_cast<std::size_t>(terms)] *
                    c_powers[static_cast<std::size_t>(terms + 1)] +
                coefficients[static_cast<std::size_t>(terms + 1)] *
                    c_powers[static_cast<std::size_t>(terms + 2)];
            const double error_bound = std::abs(tail);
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
