#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include "ReferenceOrbit.h"

// Optional high-precision support used by the CLI. The core library stays
// independent of Boost/MPFR: this module only computes the reference orbit,
// which is handed to Mandelbrot as plain double arrays.
//
// Built only with MANDELBROT_EXPLORER_WITH_HP=ON (Boost.Multiprecision
// mpfr_float backend + MPFR/GMP).
namespace mandelbrot {

struct HighPrecisionCenter {
    std::string x;
    std::string y;
};

struct HighPrecisionCenterValue {
    std::string x;
    std::string y;
    double x_double = 0.0;
    double y_double = 0.0;
};

// Number of MPFR bits needed to resolve a view at `zoom` around a center of
// magnitude `center_magnitude`; includes 64 guard bits and is clamped to
// [64, 4096].
auto high_precision_bits(double zoom, double center_magnitude) -> std::uint32_t;

// Computes Z_0..Z_N (Z_0 = 0) around the full parsed center at `bits` bits,
// rounding each Z_n to double and stopping early when the reference orbit
// escapes. Pixel offsets are relative to that full center; the double-rounded
// center and residual are stored in ReferenceOrbit for diagnostics only.
// Throws std::invalid_argument for invalid input and std::runtime_error when
// an MPFR value cannot be parsed.
auto compute_reference_orbit(const HighPrecisionCenter& center,
                             int max_iterations,
                             std::uint32_t bits) -> ReferenceOrbit;

// Computes the primary orbit plus secondary reference orbits around
// C + (offset_real, offset_imag) for each requested offset. Offsets are in the
// c-plane and are added at full MPFR precision.
auto compute_reference_orbit_set(
    const HighPrecisionCenter& center,
    int max_iterations,
    std::uint32_t bits,
    const std::vector<std::pair<double, double>>& secondary_offsets)
    -> ReferenceOrbitSet;

// Like compute_reference_orbit_set(), and when the primary reference orbit
// escapes early, searches a coarse grid over the view (`zoom`, `width`,
// `height`, with the center at the view center) for a bounded secondary
// reference orbit covering max_iterations and inserts it first. This lets the
// scalar perturbation fallback render bounded pixels near a mini-Mandelbrot
// even when the view center itself lies outside that copy.
auto compute_reference_orbit_set_in_view(
    const HighPrecisionCenter& center,
    int max_iterations,
    std::uint32_t bits,
    const std::vector<std::pair<double, double>>& secondary_offsets,
    double zoom,
    int width,
    int height) -> ReferenceOrbitSet;

// Adds a double offset to a decimal center at `bits` precision and returns
// enough decimal digits to preserve that precision; used by the preview for
// deep pan/zoom where double coordinates cannot represent sub-ULP movement.
auto shift_center(const HighPrecisionCenter& center, double offset_real,
                  double offset_imag, std::uint32_t bits) -> HighPrecisionCenterValue;

// Returns (from - to) / delta in pixels at `bits` precision. Used to align a
// cached preview frame with a panned view without losing deep-zoom offsets.
auto center_shift_pixels(const HighPrecisionCenter& from,
                         const HighPrecisionCenter& to, double delta,
                         std::uint32_t bits) -> std::pair<double, double>;

// Direct high-precision escape-time iteration for one pixel. Used by the
// strategy benchmark to validate the perturbation/float64 paths at depths
// where float64 is no longer authoritative. `offset_*` is relative to the
// decimal center.
auto compute_pixel_iterations(const HighPrecisionCenter& center,
                              double offset_real,
                              double offset_imag,
                              int max_iterations,
                              std::uint32_t bits) -> int;

} // namespace mandelbrot
