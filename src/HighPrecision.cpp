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

namespace {

// Checks whether a pixel perturbation stays below the escape radius until an
// early-escaping primary reference orbit ends. Candidates that pass this cheap
// screen are then evaluated with a full MPFR orbit.
auto survives_primary_reference(const ReferenceOrbit& primary, int max_iterations,
                                double dc_real, double dc_imag) -> bool {
    const int points = static_cast<int>(primary.size());
    const int limit = std::min(points, max_iterations);
    double dzr = 0.0;
    double dzi = 0.0;
    for (int iter = 0; iter < limit; ++iter) {
        const double zr = primary.real[static_cast<std::size_t>(iter)] + dzr;
        const double zi = primary.imag[static_cast<std::size_t>(iter)] + dzi;
        const double magnitude = (zr * zr) + (zi * zi);
        if (!std::isfinite(magnitude) || magnitude >= 4.0) {
            return false;
        }
        if (iter + 1 >= points) {
            return true;
        }
        const double two_zr = 2.0 * primary.real[static_cast<std::size_t>(iter)];
        const double two_zi = 2.0 * primary.imag[static_cast<std::size_t>(iter)];
        const double next_r =
            (two_zr * dzr) - (two_zi * dzi) + (dzr * dzr) - (dzi * dzi) + dc_real;
        const double next_i =
            (two_zr * dzi) + (two_zi * dzr) + (2.0 * dzr * dzi) + dc_imag;
        if (!std::isfinite(next_r) || !std::isfinite(next_i)) {
            return false;
        }
        dzr = next_r;
        dzi = next_i;
    }
    return true;
}

auto compute_reference_orbit_set_impl(
    const HighPrecisionCenter& center,
    int max_iterations,
    std::uint32_t bits,
    const std::vector<std::pair<double, double>>& secondary_offsets,
    double zoom,
    int width,
    int height,
    bool search_bounded) -> ReferenceOrbitSet {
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

    const auto make_secondary = [&](double offset_real, double offset_imag,
                                    bool& escaped) -> SecondaryReferenceOrbit {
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
        compute_orbit(cr, ci, max_iterations, digits, secondary.real, secondary.imag,
                      escaped);
        return secondary;
    };

    set.secondary.reserve(secondary_offsets.size());
    for (const auto& [offset_real, offset_imag] : secondary_offsets) {
        bool escaped = false;
        set.secondary.push_back(make_secondary(offset_real, offset_imag, escaped));
    }

    bool has_covering_secondary = false;
    for (const auto& secondary : set.secondary) {
        if (!secondary.empty() &&
            secondary.real.size() > static_cast<std::size_t>(max_iterations)) {
            has_covering_secondary = true;
            break;
        }
    }
    if (search_bounded && primary.escaped && !has_covering_secondary &&
        std::isfinite(zoom) && zoom > 0.0 && width > 0 && height > 0) {
        const double delta =
            4.0 / static_cast<double>(std::max(width, height)) / zoom;
        const double half_w = 0.5 * static_cast<double>(width) * delta;
        const double half_h = 0.5 * static_cast<double>(height) * delta;
        constexpr int grid_steps = 15; // 31x31 coarse grid over the view
        struct Candidate {
            double fx;
            double fy;
        };
        std::vector<Candidate> candidates;
        candidates.reserve(static_cast<std::size_t>((2 * grid_steps + 1) *
                                                    (2 * grid_steps + 1)));
        for (int ix = -grid_steps; ix <= grid_steps; ++ix) {
            for (int iy = -grid_steps; iy <= grid_steps; ++iy) {
                if (ix == 0 && iy == 0) {
                    continue;
                }
                candidates.push_back({
                    static_cast<double>(ix) / static_cast<double>(grid_steps),
                    static_cast<double>(iy) / static_cast<double>(grid_steps),
                });
            }
        }
        std::sort(candidates.begin(), candidates.end(),
                  [](const Candidate& a, const Candidate& b) {
                      const double da = (a.fx * a.fx) + (a.fy * a.fy);
                      const double db = (b.fx * b.fx) + (b.fy * b.fy);
                      if (da != db) {
                          return da < db;
                      }
                      if (a.fx != b.fx) {
                          return a.fx < b.fx;
                      }
                      return a.fy < b.fy;
                  });
        int attempts = 0;
        for (const Candidate& candidate : candidates) {
            if (attempts >= 8) {
                break;
            }
            const double dc_real = candidate.fx * half_w;
            const double dc_imag = candidate.fy * half_h;
            bool duplicate = false;
            for (const auto& offset : secondary_offsets) {
                if (offset.first == dc_real && offset.second == dc_imag) {
                    duplicate = true;
                    break;
                }
            }
            if (duplicate) {
                continue;
            }
            if (!survives_primary_reference(primary, max_iterations, dc_real, dc_imag)) {
                continue;
            }
            ++attempts;
            bool escaped = false;
            auto secondary = make_secondary(dc_real, dc_imag, escaped);
            if (!escaped &&
                secondary.real.size() > static_cast<std::size_t>(max_iterations)) {
                set.secondary.insert(set.secondary.begin(), std::move(secondary));
                break;
            }
        }
    }
    return set;
}

} // namespace

auto compute_reference_orbit_set(
    const HighPrecisionCenter& center,
    int max_iterations,
    std::uint32_t bits,
    const std::vector<std::pair<double, double>>& secondary_offsets)
    -> ReferenceOrbitSet {
    return compute_reference_orbit_set_impl(center, max_iterations, bits,
                                            secondary_offsets, 0.0, 0, 0, false);
}

auto compute_reference_orbit_set_in_view(
    const HighPrecisionCenter& center,
    int max_iterations,
    std::uint32_t bits,
    const std::vector<std::pair<double, double>>& secondary_offsets,
    double zoom,
    int width,
    int height) -> ReferenceOrbitSet {
    validate_center(center, max_iterations, bits);
    if (!std::isfinite(zoom) || zoom <= 0.0) {
        throw std::invalid_argument("high-precision view zoom must be finite and positive");
    }
    if (width <= 0 || height <= 0) {
        throw std::invalid_argument("high-precision view dimensions must be positive");
    }
    return compute_reference_orbit_set_impl(center, max_iterations, bits,
                                            secondary_offsets, zoom, width, height, true);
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
