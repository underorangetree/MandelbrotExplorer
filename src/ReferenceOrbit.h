#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mandelbrot {

// Reference orbit for perturbation rendering: Z_0 = 0, Z_{n+1} = Z_n^2 + C.
// The orbit is computed at high precision around the full parsed center C and
// each Z_n is rounded to double for the per-pixel perturbation loop. Perturbed
// pixels only add their in-view offset to C, so the center's low bits never
// need to be added to a tiny pixel delta. `real` and `imag` always have the
// same length.
struct ReferenceOrbit {
    std::vector<double> real;
    std::vector<double> imag;
    // Double-rounded parsed center and its residual (parsed - rounded),
    // kept for diagnostics. Perturbation kernels use the full-center orbit and
    // leave their legacy center_low offset fields at zero.
    double center_high_real = 0.0;
    double center_high_imag = 0.0;
    double center_residual_real = 0.0;
    double center_residual_imag = 0.0;
    std::uint32_t bits = 0;
    bool escaped = false;

    [[nodiscard]] auto empty() const noexcept -> bool { return real.empty(); }
    [[nodiscard]] auto size() const noexcept -> std::size_t { return real.size(); }
};

// A secondary reference orbit computed around a high-precision center that is
// shifted from the primary center by (offset_real, offset_imag). Pixels that
// glitch against the primary orbit are retried with a secondary reference.
struct SecondaryReferenceOrbit {
    double offset_real = 0.0;
    double offset_imag = 0.0;
    std::vector<double> real;
    std::vector<double> imag;

    [[nodiscard]] auto empty() const noexcept -> bool { return real.empty(); }
    [[nodiscard]] auto size() const noexcept -> std::size_t { return real.size(); }
};

struct ReferenceOrbitSet {
    ReferenceOrbit primary;
    std::vector<SecondaryReferenceOrbit> secondary;

    [[nodiscard]] auto empty() const noexcept -> bool { return primary.empty(); }
};

} // namespace mandelbrot
