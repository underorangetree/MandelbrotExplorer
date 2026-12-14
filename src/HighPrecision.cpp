#include "HighPrecision.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <boost/multiprecision/mpfr.hpp>

namespace mandelbrot {
namespace {

using mpfr_float = boost::multiprecision::mpfr_float;

constexpr std::uint32_t min_bits = 64;
constexpr std::uint32_t max_bits = 4096;

auto bits_to_digits10(std::uint32_t bits) -> unsigned {
    // MPFR's Boost wrapper takes decimal digits. One extra digit keeps the
    // requested binary precision from being rounded down.
    constexpr double log10_of_2 = 0.30102999566398119521;
    const auto digits = static_cast<unsigned>(std::ceil(static_cast<double>(bits) * log10_of_2)) + 1;
    return std::max(digits, 1U);
}

} // namespace

auto high_precision_bits(double zoom, double center_magnitude) -> std::uint32_t {
    if (!std::isfinite(zoom) || zoom <= 0.0) {
        throw std::invalid_argument("high-precision zoom must be finite and positive");
    }
    if (!std::isfinite(center_magnitude)) {
        throw std::invalid_argument("high-precision center magnitude must be finite");
    }
    const double magnitude = std::max(1.0, std::fabs(center_magnitude));
    const double required = 64.0 + std::ceil(std::log2(zoom)) + std::ceil(std::log2(magnitude));
    if (!std::isfinite(required) || required >= static_cast<double>(max_bits)) {
        return max_bits;
    }
    return static_cast<std::uint32_t>(std::max(static_cast<double>(min_bits), required));
}

auto compute_reference_orbit(const HighPrecisionCenter& center,
                             int max_iterations,
                             std::uint32_t bits) -> ReferenceOrbit {
    if (center.x.empty() || center.y.empty()) {
        throw std::invalid_argument("high-precision center coordinates must not be empty");
    }
    if (max_iterations < 0) {
        throw std::invalid_argument("max_iterations must not be negative");
    }
    if (bits < min_bits || bits > max_bits) {
        throw std::invalid_argument("high-precision bits must be in [64, 4096]");
    }

    const unsigned digits = bits_to_digits10(bits);
    mpfr_float::default_precision(digits);
    mpfr_float parsed_real(center.x.c_str(), digits);
    mpfr_float parsed_imag(center.y.c_str(), digits);

    // Use the double-rounded center as the reference point so the orbit can be
    // stored as plain doubles. The residual (parsed - rounded) is added to
    // every pixel offset, preserving the center down to the precision of that
    // double residual (about double-double precision).
    const double high_real = parsed_real.convert_to<double>();
    const double high_imag = parsed_imag.convert_to<double>();
    mpfr_float cr(high_real, digits);
    mpfr_float ci(high_imag, digits);
    mpfr_float low_real(0, digits);
    mpfr_float low_imag(0, digits);
    low_real = parsed_real - cr;
    low_imag = parsed_imag - ci;

    mpfr_float zr(0, digits);
    mpfr_float zi(0, digits);

    ReferenceOrbit orbit;
    orbit.bits = bits;
    orbit.center_high_real = high_real;
    orbit.center_high_imag = high_imag;
    orbit.center_low_real = low_real.convert_to<double>();
    orbit.center_low_imag = low_imag.convert_to<double>();
    orbit.real.reserve(static_cast<std::size_t>(max_iterations) + 1);
    orbit.imag.reserve(static_cast<std::size_t>(max_iterations) + 1);

    for (int iteration = 0; iteration <= max_iterations; ++iteration) {
        orbit.real.push_back(zr.convert_to<double>());
        orbit.imag.push_back(zi.convert_to<double>());

        mpfr_float magnitude_squared(0, digits);
        magnitude_squared = zr * zr + zi * zi;
        if (magnitude_squared > 4) {
            orbit.escaped = true;
            break;
        }
        if (iteration == max_iterations) {
            break;
        }

        mpfr_float next_real(0, digits);
        mpfr_float next_imag(0, digits);
        next_real = zr * zr - zi * zi + cr;
        next_imag = 2 * zr * zi + ci;
        zr = std::move(next_real);
        zi = std::move(next_imag);
    }

    return orbit;
}

auto compute_pixel_iterations(const HighPrecisionCenter& center,
                              double offset_real,
                              double offset_imag,
                              int max_iterations,
                              std::uint32_t bits) -> int {
    if (center.x.empty() || center.y.empty()) {
        throw std::invalid_argument("high-precision center coordinates must not be empty");
    }
    if (max_iterations < 0) {
        throw std::invalid_argument("max_iterations must not be negative");
    }
    if (bits < min_bits || bits > max_bits) {
        throw std::invalid_argument("high-precision bits must be in [64, 4096]");
    }
    if (!std::isfinite(offset_real) || !std::isfinite(offset_imag)) {
        throw std::invalid_argument("pixel offset must be finite");
    }

    const unsigned digits = bits_to_digits10(bits);
    mpfr_float::default_precision(digits);
    mpfr_float parsed_real(center.x.c_str(), digits);
    mpfr_float parsed_imag(center.y.c_str(), digits);
    mpfr_float cr(0, digits);
    mpfr_float ci(0, digits);
    cr = parsed_real + offset_real;
    ci = parsed_imag + offset_imag;

    mpfr_float zr(0, digits);
    mpfr_float zi(0, digits);
    int iteration = 0;
    while (iteration < max_iterations) {
        mpfr_float magnitude_squared(0, digits);
        magnitude_squared = zr * zr + zi * zi;
        if (magnitude_squared >= 4) {
            break;
        }
        mpfr_float next_real(0, digits);
        mpfr_float next_imag(0, digits);
        next_real = zr * zr - zi * zi + cr;
        next_imag = 2 * zr * zi + ci;
        zr = std::move(next_real);
        zi = std::move(next_imag);
        ++iteration;
    }
    return iteration;
}

} // namespace mandelbrot
