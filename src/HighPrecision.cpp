#include "HighPrecision.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>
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

namespace {

auto validate_center(const HighPrecisionCenter& center, int max_iterations,
                     std::uint32_t bits) -> void {
    if (center.x.empty() || center.y.empty()) {
        throw std::invalid_argument("high-precision center coordinates must not be empty");
    }
    if (max_iterations < 0) {
        throw std::invalid_argument("max_iterations must not be negative");
    }
    if (bits < min_bits || bits > max_bits) {
        throw std::invalid_argument("high-precision bits must be in [64, 4096]");
    }
}

auto compute_orbit(const mpfr_float& cr, const mpfr_float& ci, int max_iterations,
                   unsigned digits, std::vector<double>& real, std::vector<double>& imag,
                   bool& escaped) -> void {
    mpfr_float zr(0, digits);
    mpfr_float zi(0, digits);
    real.reserve(static_cast<std::size_t>(max_iterations) + 1);
    imag.reserve(static_cast<std::size_t>(max_iterations) + 1);
    escaped = false;
    for (int iteration = 0; iteration <= max_iterations; ++iteration) {
        real.push_back(zr.convert_to<double>());
        imag.push_back(zi.convert_to<double>());

        mpfr_float magnitude_squared(0, digits);
        magnitude_squared = zr * zr + zi * zi;
        if (magnitude_squared > 4) {
            escaped = true;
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
}

auto parse_center(const HighPrecisionCenter& center, unsigned digits,
                  mpfr_float& parsed_real, mpfr_float& parsed_imag) -> void {
    mpfr_float::default_precision(digits);
    parsed_real = mpfr_float(center.x.c_str(), digits);
    parsed_imag = mpfr_float(center.y.c_str(), digits);
}

auto format_center_value(const mpfr_float& value, unsigned digits) -> std::string {
    std::ostringstream stream;
    stream << std::scientific << std::setprecision(static_cast<int>(digits) + 2) << value;
    return stream.str();
}

} // namespace

auto shift_center(const HighPrecisionCenter& center, double offset_real,
                  double offset_imag, std::uint32_t bits)
    -> HighPrecisionCenterValue {
    validate_center(center, 0, bits);
    if (!std::isfinite(offset_real) || !std::isfinite(offset_imag)) {
        throw std::invalid_argument("high-precision center offset must be finite");
    }
    const unsigned digits = bits_to_digits10(bits);
    mpfr_float x(center.x.c_str(), digits);
    mpfr_float y(center.y.c_str(), digits);
    x += mpfr_float(offset_real, digits);
    y += mpfr_float(offset_imag, digits);
    HighPrecisionCenterValue result;
    result.x = format_center_value(x, digits);
    result.y = format_center_value(y, digits);
    result.x_double = x.convert_to<double>();
    result.y_double = y.convert_to<double>();
    return result;
}

auto center_shift_pixels(const HighPrecisionCenter& from,
                         const HighPrecisionCenter& to, double delta,
                         std::uint32_t bits) -> std::pair<double, double> {
    validate_center(from, 0, bits);
    validate_center(to, 0, bits);
    if (!(delta > 0.0) || !std::isfinite(delta)) {
        throw std::invalid_argument("high-precision pixel delta must be finite and positive");
    }
    const unsigned digits = bits_to_digits10(bits);
    mpfr_float from_x(from.x.c_str(), digits);
    mpfr_float from_y(from.y.c_str(), digits);
    mpfr_float to_x(to.x.c_str(), digits);
    mpfr_float to_y(to.y.c_str(), digits);
    const mpfr_float delta_mpfr(delta, digits);
    const mpfr_float dx = (from_x - to_x) / delta_mpfr;
    const mpfr_float dy = (from_y - to_y) / delta_mpfr;
    return {dx.convert_to<double>(), dy.convert_to<double>()};
}

auto compute_reference_orbit(const HighPrecisionCenter& center,
                             int max_iterations,
                             std::uint32_t bits) -> ReferenceOrbit {
    validate_center(center, max_iterations, bits);
    const unsigned digits = bits_to_digits10(bits);
    mpfr_float parsed_real(0, digits);
    mpfr_float parsed_imag(0, digits);
    parse_center(center, digits, parsed_real, parsed_imag);

    // Compute the orbit around the full parsed center at `bits` precision and
    // round each Z_n to double. Adding the parsed center as a double residual
    // to tiny pixel offsets would lose the offset once zoom exceeds ~1e30;
    // keeping the center inside the reference orbit lets pixels use only
    // their in-view offset DC, which remains representable at any depth.
    const double high_real = parsed_real.convert_to<double>();
    const double high_imag = parsed_imag.convert_to<double>();
    mpfr_float residual_real(0, digits);
    mpfr_float residual_imag(0, digits);
    residual_real = parsed_real - high_real;
    residual_imag = parsed_imag - high_imag;

    ReferenceOrbit orbit;
    orbit.bits = bits;
    orbit.center_high_real = high_real;
    orbit.center_high_imag = high_imag;
    orbit.center_residual_real = residual_real.convert_to<double>();
    orbit.center_residual_imag = residual_imag.convert_to<double>();
    compute_orbit(parsed_real, parsed_imag, max_iterations, digits, orbit.real, orbit.imag,
                  orbit.escaped);
    return orbit;
}

auto compute_reference_orbit_set(
    const HighPrecisionCenter& center,
    int max_iterations,
    std::uint32_t bits,
    const std::vector<std::pair<double, double>>& secondary_offsets)
    -> ReferenceOrbitSet {
    validate_center(center, max_iterations, bits);
    for (const auto& offset : secondary_offsets) {
        if (!std::isfinite(offset.first) || !std::isfinite(offset.second)) {
            throw std::invalid_argument("secondary reference offset must be finite");
        }
    }
    const unsigned digits = bits_to_digits10(bits);
    mpfr_float parsed_real(0, digits);
    mpfr_float parsed_imag(0, digits);
    parse_center(center, digits, parsed_real, parsed_imag);

    ReferenceOrbitSet set;
    ReferenceOrbit& primary = set.primary;
    primary.bits = bits;
    primary.center_high_real = parsed_real.convert_to<double>();
    primary.center_high_imag = parsed_imag.convert_to<double>();
    mpfr_float residual_real(0, digits);
    mpfr_float residual_imag(0, digits);
    residual_real = parsed_real - primary.center_high_real;
    residual_imag = parsed_imag - primary.center_high_imag;
    primary.center_residual_real = residual_real.convert_to<double>();
    primary.center_residual_imag = residual_imag.convert_to<double>();
    compute_orbit(parsed_real, parsed_imag, max_iterations, digits, primary.real,
                  primary.imag, primary.escaped);

    set.secondary.reserve(secondary_offsets.size());
    for (const auto& [offset_real, offset_imag] : secondary_offsets) {
        mpfr_float cr(0, digits);
        mpfr_float ci(0, digits);
        mpfr_float dr(0, digits);
        mpfr_float di(0, digits);
        dr = mpfr_float(offset_real, digits);
        di = mpfr_float(offset_imag, digits);
        cr = parsed_real + dr;
        ci = parsed_imag + di;
        SecondaryReferenceOrbit secondary;
        secondary.offset_real = offset_real;
        secondary.offset_imag = offset_imag;
        bool escaped = false;
        compute_orbit(cr, ci, max_iterations, digits, secondary.real, secondary.imag,
                      escaped);
        set.secondary.push_back(std::move(secondary));
    }
    return set;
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
