#pragma once
#include <cstdint>
#include <string>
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

// Number of MPFR bits needed to resolve a view at `zoom` around a center of
// magnitude `center_magnitude`; includes 64 guard bits and is clamped to
// [64, 4096].
auto high_precision_bits(double zoom, double center_magnitude) -> std::uint32_t;

// Computes Z_0..Z_N (Z_0 = 0) around the double-rounded center at `bits`
// bits, stopping early when the reference orbit escapes. The residual center
// (parsed - double-rounded) is stored in ReferenceOrbit so the perturbation
// loop can add it to every pixel offset. Throws std::invalid_argument for
// invalid input and std::runtime_error when an MPFR value cannot be parsed.
auto compute_reference_orbit(const HighPrecisionCenter& center,
                             int max_iterations,
                             std::uint32_t bits) -> ReferenceOrbit;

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
