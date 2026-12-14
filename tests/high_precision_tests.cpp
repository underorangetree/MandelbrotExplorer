#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include "HighPrecision.h"
#include "Mandelbrot.h"
#include "ReferenceOrbit.h"

#define CHECK(condition)                                                                        \
    do {                                                                                        \
        if (!(condition)) {                                                                     \
            std::fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__); \
            std::abort();                                                                       \
        }                                                                                       \
    } while (false)

namespace {

auto close(double actual, double expected, double tolerance = 1e-14) -> bool {
    return std::fabs(actual - expected) <= tolerance * std::max(1.0, std::fabs(expected));
}

void test_high_precision_bits() {
    CHECK(mandelbrot::high_precision_bits(1e6, 1.0) >= 80);
    CHECK(mandelbrot::high_precision_bits(1e6, 1.0) <= 100);
    CHECK(mandelbrot::high_precision_bits(1e300, 1.0) >= 1000);
    CHECK(mandelbrot::high_precision_bits(1e300, 1.0) <= 4096);
    CHECK(mandelbrot::high_precision_bits(1.0, 10.0) >= 64);

    bool threw = false;
    try {
        (void)mandelbrot::high_precision_bits(0.0, 0.0);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

void test_reference_orbit_inside() {
    const mandelbrot::HighPrecisionCenter zero{"0", "0"};
    const auto zero_orbit = mandelbrot::compute_reference_orbit(zero, 8, 128);
    CHECK(!zero_orbit.escaped);
    CHECK(zero_orbit.size() == 9);
    CHECK(zero_orbit.bits == 128);
    for (double value : zero_orbit.real) {
        CHECK(value == 0.0);
    }
    for (double value : zero_orbit.imag) {
        CHECK(value == 0.0);
    }

    const mandelbrot::HighPrecisionCenter minus_one{"-1", "0"};
    const auto minus_one_orbit = mandelbrot::compute_reference_orbit(minus_one, 8, 128);
    CHECK(!minus_one_orbit.escaped);
    CHECK(minus_one_orbit.size() == 9);
    CHECK(minus_one_orbit.real[0] == 0.0);
    CHECK(minus_one_orbit.real[1] == -1.0);
    CHECK(minus_one_orbit.real[2] == 0.0);
    CHECK(minus_one_orbit.real[3] == -1.0);
}

void test_reference_orbit_escapes() {
    const mandelbrot::HighPrecisionCenter half{"0.5", "0"};
    const auto orbit = mandelbrot::compute_reference_orbit(half, 64, 128);
    CHECK(orbit.escaped);
    CHECK(orbit.size() >= 4);
    CHECK(orbit.size() < 10);
    CHECK(close(orbit.real[1], 0.5));
    CHECK(close(orbit.real[2], 0.75));
    CHECK(close(orbit.real[3], 1.0625));
    CHECK(close(orbit.real[4], 1.62890625));
    CHECK(orbit.real.back() * orbit.real.back() + orbit.imag.back() * orbit.imag.back() > 4.0);
}

void test_reference_orbit_high_precision_center() {
    const std::string x = "-0.743643887037158704752191506114774";
    const std::string y = "0.131825904205311970493132056385139";
    const auto orbit = mandelbrot::compute_reference_orbit({x, y}, 16, 256);
    CHECK(!orbit.empty());
    CHECK(orbit.bits == 256);
    CHECK(orbit.real[0] == 0.0);
    CHECK(orbit.imag[0] == 0.0);
    CHECK(orbit.center_high_real == std::stod(x));
    CHECK(orbit.center_high_imag == std::stod(y));
    CHECK(std::fabs(orbit.center_low_real) > 0.0);
    CHECK(std::fabs(orbit.center_low_imag) > 0.0);
    CHECK(orbit.real[1] == orbit.center_high_real);
    CHECK(orbit.imag[1] == orbit.center_high_imag);
    CHECK(close(orbit.real[1], std::stod(x)));
    CHECK(close(orbit.imag[1], std::stod(y)));

    bool threw = false;
    try {
        (void)mandelbrot::compute_reference_orbit({"not-a-number", "0"}, 4, 128);
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK(threw);

    // The high part is the same double for both strings; the extra decimal
    // digit must survive in center_low.
    const auto rounded = mandelbrot::compute_reference_orbit(
        {"-0.7436438870371587", "0.13182590420531197"}, 4, 128);
    const auto extended = mandelbrot::compute_reference_orbit(
        {"-0.74364388703715871", "0.13182590420531197"}, 4, 128);
    CHECK(rounded.center_high_real == extended.center_high_real);
    CHECK(rounded.center_low_real != extended.center_low_real);
}

auto render_iterations(Mandelbrot& mandelbrot, int height) -> std::vector<std::int32_t> {
    const int storage_width = mandelbrot.storage_width();
    std::vector<std::int32_t> iterations(static_cast<std::size_t>(storage_width) * height, 0);
    mandelbrot.generate_frame({
        .bgr = nullptr,
        .bgr_stride = 0,
        .iterations = iterations.data(),
        .iterations_stride = static_cast<std::size_t>(storage_width) * sizeof(std::int32_t),
    });
    return iterations;
}

void test_perturbation_matches_direct_f64() {
    constexpr int width = 32;
    constexpr int height = 32;
    constexpr int max_iterations = 64;
    const double center_x = -0.7436438870371587;
    const double center_y = 0.13182590420531197;
    const double zoom = 1e3;

    Mandelbrot direct(width, height, max_iterations, 1);
    direct.setView(zoom, center_x, center_y);
    const auto expected = render_iterations(direct, height);

    const auto bits = mandelbrot::high_precision_bits(zoom, std::max(std::fabs(center_x), std::fabs(center_y)));
    auto orbit = std::make_shared<mandelbrot::ReferenceOrbit>(
        mandelbrot::compute_reference_orbit(
            {"-0.743643887037158704752191506114774", "0.131825904205311970493132056385139"},
            max_iterations, bits));
    CHECK(!orbit->escaped);

    Mandelbrot perturbed(width, height, max_iterations, 1);
    perturbed.set_reference_orbit(orbit);
    perturbed.set_perturbation_enabled(true);
    perturbed.setView(zoom, center_x, center_y);
    const auto actual = render_iterations(perturbed, height);

    CHECK(actual.size() == expected.size());
    int differences = 0;
    int serious = 0;
    int escaped_pixels = 0;
    const int storage_width = perturbed.storage_width();
    for (int row = 0; row < height; ++row) {
        for (int col = 0; col < width; ++col) {
            const std::size_t index = static_cast<std::size_t>(row) * storage_width + col;
            const int direct_iter = expected[index];
            const int perturbed_iter = actual[index];
            if (direct_iter != perturbed_iter) {
                ++differences;
            }
            if ((direct_iter == max_iterations) != (perturbed_iter == max_iterations)) {
                ++serious;
            }
            if (perturbed_iter < max_iterations) {
                ++escaped_pixels;
            }
        }
    }
    const int pixels = width * height;
    CHECK(escaped_pixels > 0);
    CHECK(differences <= pixels / 10);
    CHECK(serious <= pixels / 100);
}

void test_float64_ulp_diagnostic() {
    Mandelbrot mandelbrot(64, 64, 16, 1);
    mandelbrot.setView(1e6, -0.7436438870371587, 0.13182590420531197);
    CHECK(mandelbrot.float64_min_step_ulps() > 4.0);
    mandelbrot.setView(1e15, -0.7436438870371587, 0.13182590420531197);
    CHECK(mandelbrot.float64_min_step_ulps() < 4.0);
}

} // namespace

auto main() -> int {
    test_high_precision_bits();
    test_reference_orbit_inside();
    test_reference_orbit_escapes();
    test_reference_orbit_high_precision_center();
    test_perturbation_matches_direct_f64();
    test_float64_ulp_diagnostic();
    std::puts("high precision tests passed");
    return 0;
}
