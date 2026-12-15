#pragma once
#include <array>
#include <complex>
#include <memory>
#include "ReferenceOrbit.h"

namespace mandelbrot {

inline constexpr int max_series_terms = 8;

// Polynomial approximation of the perturbation at one reference-orbit index:
//   w(skip) ~= a1*dc + a2*dc^2 + ... + aK*dc^K
// It is evaluated once per pixel before the normal BLA/perturbation loop.
struct SeriesApproximation {
    int skip_iterations = 0;
    int term_count = 0;
    std::array<std::complex<double>, max_series_terms> coefficients{};
    double radius = 0.0;
    double error_bound = 0.0;
};

// Builds the largest valid series skip for |dc| <= c_max. Returns nullptr when
// no useful skip satisfies the error bound.
auto build_series_approximation(const ReferenceOrbit& orbit, double c_max,
                                int max_terms, double epsilon)
    -> std::shared_ptr<SeriesApproximation>;

// Automatic term/skip selection: tries every term count in [min_terms,
// max_terms], keeps the largest valid skip, and uses the fewest terms for that
// skip.
auto build_auto_series_approximation(const ReferenceOrbit& orbit, double c_max,
                                     int min_terms, int max_terms, double epsilon)
    -> std::shared_ptr<SeriesApproximation>;

// Evaluates the polynomial with Horner's method.
auto evaluate_series_approximation(const SeriesApproximation& approximation,
                                   double delta_real, double delta_imag)
    -> std::complex<double>;

} // namespace mandelbrot
