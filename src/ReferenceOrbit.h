#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mandelbrot {

// Reference orbit for perturbation rendering: Z_0 = 0, Z_{n+1} = Z_n^2 + C.
// The values are computed at high precision and stored as double for the
// per-pixel perturbation loop. `real` and `imag` always have the same length.
struct ReferenceOrbit {
    std::vector<double> real;
    std::vector<double> imag;
    // The reference orbit is computed around the double-rounded center
    // (center_high); center_low = parsed_center - center_high is added to
    // every per-pixel offset. This preserves the center down to the precision
    // of a double residual without storing the orbit itself at high precision.
    double center_high_real = 0.0;
    double center_high_imag = 0.0;
    double center_low_real = 0.0;
    double center_low_imag = 0.0;
    std::uint32_t bits = 0;
    bool escaped = false;

    [[nodiscard]] auto empty() const noexcept -> bool { return real.empty(); }
    [[nodiscard]] auto size() const noexcept -> std::size_t { return real.size(); }
};

} // namespace mandelbrot
