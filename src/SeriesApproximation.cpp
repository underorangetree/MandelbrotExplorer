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

auto build_series_approximation(const ReferenceOrbit& orbit, double c_max,
                                int max_terms, double epsilon)
    -> std::shared_ptr<SeriesApproximation> {
    const int points = static_cast<int>(orbit.size());
    const int terms = std::clamp(max_terms, 1, max_series_terms);
    if (points < 6 || !(c_max > 0.0) || !(epsilon > 0.0)) {
        return nullptr;
    }
    // Compute two extra terms for a simple tail-error estimate.
    const int orders = terms + 2;
    std::vector<std::complex<double>> coefficients(static_cast<std::size_t>(orders),
                                                   std::complex<double>{});
    std::vector<std::complex<double>> next(static_cast<std::size_t>(orders),
                                          std::complex<double>{});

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
        for (int k = 0; k < terms; ++k) {
            finite = finite && finite_complex(coefficients[static_cast<std::size_t>(k)]);
        }
        if (!finite) {
            break;
        }

        // Tail terms K+1 and K+2 at the largest |dc|.
        std::complex<double> tail{};
        double radius_power = c_max;
        for (int order = 1; order <= orders; ++order) {
            if (order > terms) {
                tail += coefficients[static_cast<std::size_t>(order - 1)] * radius_power;
            }
            radius_power *= c_max;
        }
        const double error_bound = std::abs(tail);
        if (!(error_bound <= epsilon)) {
            // Once the tail exceeds the tolerance it can still come back, so
            // keep scanning; the last valid n wins.
            continue;
        }

        auto candidate = std::make_shared<SeriesApproximation>();
        candidate->skip_iterations = n;
        candidate->term_count = terms;
        candidate->radius = c_max;
        candidate->error_bound = error_bound;
        for (int k = 0; k < terms; ++k) {
            candidate->coefficients[static_cast<std::size_t>(k)] =
                coefficients[static_cast<std::size_t>(k)];
        }
        best = std::move(candidate);
    }
    return best;
}

auto evaluate_series_approximation(const SeriesApproximation& approximation,
                                   double delta_real, double delta_imag)
    -> std::complex<double> {
    const int terms = std::clamp(approximation.term_count, 0, max_series_terms);
    if (terms == 0) {
        return {};
    }
    const std::complex<double> delta{delta_real, delta_imag};
    std::complex<double> value = approximation.coefficients[static_cast<std::size_t>(terms - 1)];
    for (int index = terms - 2; index >= 0; --index) {
        value = (value * delta) +
                approximation.coefficients[static_cast<std::size_t>(index)];
    }
    return value * delta;
}

} // namespace mandelbrot
