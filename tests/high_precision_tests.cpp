#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include "BlaTable.h"
#include "HighPrecision.h"
#include "Mandelbrot.h"
#include "SeriesApproximation.h"
#include "MandelbrotKernel.h"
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
    CHECK(std::fabs(orbit.center_residual_real) > 0.0);
    CHECK(std::fabs(orbit.center_residual_imag) > 0.0);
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
    // digit must survive in the diagnostic residual.
    const auto rounded = mandelbrot::compute_reference_orbit(
        {"-0.7436438870371587", "0.13182590420531197"}, 4, 128);
    const auto extended = mandelbrot::compute_reference_orbit(
        {"-0.74364388703715871", "0.13182590420531197"}, 4, 128);
    CHECK(rounded.center_high_real == extended.center_high_real);
    CHECK(rounded.center_residual_real != extended.center_residual_real);
}

auto render_iterations(Mandelbrot& mandelbrot, int height) -> std::vector<std::int32_t>;

void test_reference_orbit_set() {
    const auto set = mandelbrot::compute_reference_orbit_set(
        {"0", "0"}, 8, 128, {{0.25, 0.0}, {-0.25, 0.0}});
    CHECK(set.primary.size() == 9);
    CHECK(!set.primary.escaped);
    CHECK(set.secondary.size() == 2);
    for (const auto& secondary : set.secondary) {
        CHECK(!secondary.empty());
        CHECK(secondary.real[0] == 0.0);
        CHECK(secondary.imag[0] == 0.0);
    }
    CHECK(set.secondary[0].offset_real == 0.25);
    CHECK(set.secondary[1].offset_real == -0.25);
    CHECK(close(set.secondary[0].real[1], 0.25));
    CHECK(close(set.secondary[1].real[1], -0.25));

    bool threw = false;
    try {
        (void)mandelbrot::compute_reference_orbit_set(
            {"0", "0"}, 4, 128, {{std::numeric_limits<double>::infinity(), 0.0}});
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

void test_deep_zoom_center_precision() {
    // Misiurewicz parameter c^3 + 2c^2 + 2c + 2 = 0 with 100 decimal digits.
    // The double-rounded center is only good to ~16 digits, so this view
    // exercises the full-center reference orbit at 1e35.
    const std::string center_x_text =
        "-1.543689012692076361570855971801747986525203297650983935240804037831168673927973866485157914576059125";
    const std::string center_y_text = "0";
    constexpr int width = 32;
    constexpr int height = 8;
    constexpr int max_iterations = 128;
    constexpr double zoom = 1e35;
    constexpr std::uint32_t bits = 512;
    const double center_x = std::stod(center_x_text);
    const double center_y = std::stod(center_y_text);

    const auto orbit = mandelbrot::compute_reference_orbit(
        {center_x_text, center_y_text}, max_iterations, bits);
    CHECK(!orbit.escaped);
    CHECK(orbit.size() > static_cast<std::size_t>(max_iterations));

    Mandelbrot perturbed(width, height, max_iterations, 1);
    perturbed.set_reference_orbit(std::make_shared<mandelbrot::ReferenceOrbit>(orbit));
    perturbed.set_perturbation_enabled(true);
    CHECK(perturbed.set_perturbation_kernel("scalar"));
    perturbed.setView(zoom, center_x, center_y);
    const auto actual = render_iterations(perturbed, height);

    const double delta = 4.0 / static_cast<double>(std::max(width, height)) / zoom;
    int differences = 0;
    for (int row = 0; row < height; ++row) {
        for (int col = 0; col < width; ++col) {
            const double offset_real = (col - (width / 2)) * delta;
            const double offset_imag = (row - (height / 2)) * delta;
            const int expected = mandelbrot::compute_pixel_iterations(
                {center_x_text, center_y_text}, offset_real, offset_imag, max_iterations,
                bits);
            const int value = actual[static_cast<std::size_t>(row) * width + col];
            differences += expected != value ? 1 : 0;
        }
    }
    if (differences != 0) {
        std::fprintf(stderr, "deep zoom/scalar MPFR differences: %d\n", differences);
    }
    CHECK(differences == 0);

    const double offset_x = 0.5 * width * delta;
    const double offset_y = 0.5 * height * delta;
    auto orbit_set = std::make_shared<mandelbrot::ReferenceOrbitSet>(
        mandelbrot::compute_reference_orbit_set(
            {center_x_text, center_y_text}, max_iterations, bits,
            {{-offset_x, -offset_y},
             {offset_x, -offset_y},
             {-offset_x, offset_y},
             {offset_x, offset_y}}));
    auto table = mandelbrot::build_bla_table(orbit_set->primary, 3.0 / zoom, 1e-4);
    CHECK(table != nullptr);
    Mandelbrot rebased(width, height, max_iterations, 1);
    rebased.set_reference_orbits(std::move(orbit_set));
    rebased.set_bla_table(table);
    rebased.set_perturbation_enabled(true);
    CHECK(rebased.set_perturbation_kernel("bla"));
    rebased.setView(zoom, center_x, center_y);
    const auto bla_actual = render_iterations(rebased, height);
    int bla_differences = 0;
    for (std::size_t index = 0; index < actual.size(); ++index) {
        bla_differences += actual[index] != bla_actual[index] ? 1 : 0;
    }
    if (bla_differences != 0) {
        std::fprintf(stderr, "deep zoom/BLA multi-reference differences: %d\n",
                     bla_differences);
    }
    CHECK(bla_differences == 0);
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

void test_perturbation_avx2_matches_scalar() {
    constexpr int width = 64;
    constexpr int height = 64;
    constexpr int max_iterations = 64;
    const double center_x = -0.743643887037158704752191506114774;
    const double center_y = 0.131825904205311970493132056385139;
    const double zoom = 1e3;

    const auto bits = mandelbrot::high_precision_bits(
        zoom, std::max(std::fabs(center_x), std::fabs(center_y)));
    auto orbit = std::make_shared<mandelbrot::ReferenceOrbit>(
        mandelbrot::compute_reference_orbit(
            {"-0.743643887037158704752191506114774",
             "0.131825904205311970493132056385139"},
            max_iterations, bits));
    CHECK(orbit->size() > static_cast<std::size_t>(max_iterations));

    Mandelbrot scalar(width, height, max_iterations, 1);
    scalar.set_reference_orbit(orbit);
    scalar.set_perturbation_enabled(true);
    CHECK(scalar.set_perturbation_kernel("scalar"));
    scalar.setView(zoom, center_x, center_y);
    const auto scalar_iterations = render_iterations(scalar, height);

    Mandelbrot vectorized(width, height, max_iterations, 1);
    vectorized.set_reference_orbit(orbit);
    vectorized.set_perturbation_enabled(true);
    if (!vectorized.set_perturbation_kernel("avx2")) {
        return; // CPU/build has no AVX2 perturbation kernel.
    }
    vectorized.setView(zoom, center_x, center_y);
    const auto avx2_iterations = render_iterations(vectorized, height);

    CHECK(scalar_iterations.size() == avx2_iterations.size());
    int differences = 0;
    for (std::size_t index = 0; index < scalar_iterations.size(); ++index) {
        if (scalar_iterations[index] != avx2_iterations[index]) {
            ++differences;
        }
    }
    if (differences != 0) {
        std::fprintf(stderr, "perturbation AVX2/scalar differences: %d\n", differences);
    }
    CHECK(differences == 0);
}

void test_perturbation_bla_matches_scalar() {
    constexpr int width = 64;
    constexpr int height = 64;
    constexpr int max_iterations = 64;
    const double center_x = -0.743643887037158704752191506114774;
    const double center_y = 0.131825904205311970493132056385139;
    const double zoom = 1e3;

    const auto bits = mandelbrot::high_precision_bits(
        zoom, std::max(std::fabs(center_x), std::fabs(center_y)));
    auto orbit = std::make_shared<mandelbrot::ReferenceOrbit>(
        mandelbrot::compute_reference_orbit(
            {"-0.743643887037158704752191506114774",
             "0.131825904205311970493132056385139"},
            max_iterations, bits));
    CHECK(orbit->size() > static_cast<std::size_t>(max_iterations));

    Mandelbrot scalar(width, height, max_iterations, 1);
    scalar.set_reference_orbit(orbit);
    scalar.set_perturbation_enabled(true);
    CHECK(scalar.set_perturbation_kernel("scalar"));
    scalar.setView(zoom, center_x, center_y);
    const auto expected = render_iterations(scalar, height);

    Mandelbrot bla(width, height, max_iterations, 1);
    bla.set_reference_orbit(orbit);
    bla.set_bla_table(mandelbrot::build_bla_table(*orbit, 3.0 / zoom, 1e-4));
    bla.set_perturbation_enabled(true);
    CHECK(bla.set_perturbation_kernel("bla-scalar"));
    bla.setView(zoom, center_x, center_y);
    const auto actual = render_iterations(bla, height);

    CHECK(expected.size() == actual.size());
    int differences = 0;
    for (std::size_t index = 0; index < expected.size(); ++index) {
        if (expected[index] != actual[index]) {
            ++differences;
        }
    }
    if (differences != 0) {
        std::fprintf(stderr, "perturbation BLA/scalar differences: %d\n", differences);
    }
    CHECK(differences == 0);
}

void check_bla_kernel_matches_scalar(const char* kernel,
                                     const char* center_x_text,
                                     const char* center_y_text,
                                     double zoom,
                                     int max_iterations) {
    if (find_perturbation_kernel(kernel).function == nullptr) {
        return; // CPU/build has no such BLA kernel.
    }
    constexpr int width = 64;
    constexpr int height = 64;
    const double center_x = std::stod(center_x_text);
    const double center_y = std::stod(center_y_text);

    const auto bits = mandelbrot::high_precision_bits(
        zoom, std::max(std::fabs(center_x), std::fabs(center_y)));
    auto orbit = std::make_shared<mandelbrot::ReferenceOrbit>(
        mandelbrot::compute_reference_orbit(
            {center_x_text, center_y_text}, max_iterations, bits));
    CHECK(orbit->size() > static_cast<std::size_t>(max_iterations));

    auto table = mandelbrot::build_bla_table(*orbit, 3.0 / zoom, 1e-4);
    CHECK(table != nullptr);
    CHECK(table->max_length > 1);

    Mandelbrot scalar(width, height, max_iterations, 1);
    scalar.set_reference_orbit(orbit);
    scalar.set_bla_table(table);
    scalar.set_perturbation_enabled(true);
    CHECK(scalar.set_perturbation_kernel("bla-scalar"));
    scalar.setView(zoom, center_x, center_y);
    const auto expected = render_iterations(scalar, height);

    Mandelbrot vectorized(width, height, max_iterations, 1);
    vectorized.set_reference_orbit(orbit);
    vectorized.set_bla_table(table);
    vectorized.set_perturbation_enabled(true);
    CHECK(vectorized.set_perturbation_kernel(kernel));
    vectorized.setView(zoom, center_x, center_y);
    const auto actual = render_iterations(vectorized, height);

    CHECK(expected.size() == actual.size());
    int differences = 0;
    for (std::size_t index = 0; index < expected.size(); ++index) {
        if (expected[index] != actual[index]) {
            ++differences;
        }
    }
    if (differences != 0) {
        std::fprintf(stderr, "perturbation BLA AVX2/scalar differences: %d\n", differences);
    }
    CHECK(differences == 0);
}

void test_perturbation_bla_avx2_matches_scalar() {
    // Interior view: all lanes commit the same blocks.
    check_bla_kernel_matches_scalar("bla-avx2",
                                    "-0.743643887037158704752191506114774",
                                    "0.131825904205311970493132056385139", 1e16, 256);
    // Boundary view: lanes escape at different iterations and blocks are
    // frequently rejected, which exercises the conservative step fallback.
    check_bla_kernel_matches_scalar(
        "bla-avx2", "-0.10109636384562", "0.95628651080914", 1e16, 128);
}

void test_perturbation_bla_avx512_matches_scalar() {
    check_bla_kernel_matches_scalar("bla-avx512",
                                    "-0.743643887037158704752191506114774",
                                    "0.131825904205311970493132056385139", 1e16, 256);
    check_bla_kernel_matches_scalar(
        "bla-avx512", "-0.10109636384562", "0.95628651080914", 1e16, 128);
}

void test_perturbation_bla_neon_matches_scalar() {
    check_bla_kernel_matches_scalar("bla-neon",
                                    "-0.743643887037158704752191506114774",
                                    "0.131825904205311970493132056385139", 1e16, 256);
    check_bla_kernel_matches_scalar(
        "bla-neon", "-0.10109636384562", "0.95628651080914", 1e16, 128);
}

void check_series_approximation_matches_reference(const char* kernel,
                                                  const char* center_x_text,
                                                  const char* center_y_text,
                                                  double zoom, int max_iterations) {
    if (find_perturbation_kernel(kernel).function == nullptr) {
        return; // CPU/build has no such BLA kernel.
    }
    constexpr int width = 64;
    constexpr int height = 64;
    const double center_x = std::stod(center_x_text);
    const double center_y = std::stod(center_y_text);
    const auto bits = mandelbrot::high_precision_bits(
        zoom, std::max(std::fabs(center_x), std::fabs(center_y)));
    auto orbit = std::make_shared<mandelbrot::ReferenceOrbit>(
        mandelbrot::compute_reference_orbit({center_x_text, center_y_text}, max_iterations, bits));
    CHECK(!orbit->escaped);
    CHECK(orbit->size() > static_cast<std::size_t>(max_iterations));
    auto table = mandelbrot::build_bla_table(*orbit, 3.0 / zoom, 1e-4);
    CHECK(table != nullptr);
    CHECK(table->max_length > 1);
    auto approximation = mandelbrot::build_series_approximation(*orbit, 3.0 / zoom, 6, 1e-8);
    CHECK(approximation != nullptr);
    CHECK(approximation->skip_iterations >= 32);
    CHECK(approximation->skip_iterations < max_iterations);
    const auto auto_approximation = mandelbrot::build_auto_series_approximation(
        *orbit, 3.0 / zoom, 4, mandelbrot::max_series_terms, 1e-8);
    CHECK(auto_approximation != nullptr);
    CHECK(auto_approximation->skip_iterations >= approximation->skip_iterations);
    CHECK(auto_approximation->term_count >= 4);
    CHECK(auto_approximation->term_count <= mandelbrot::max_series_terms);

    Mandelbrot reference(width, height, max_iterations, 1);
    reference.set_reference_orbit(orbit);
    reference.set_perturbation_enabled(true);
    CHECK(reference.set_perturbation_kernel("scalar"));
    reference.setView(zoom, center_x, center_y);
    const auto expected = render_iterations(reference, height);

    Mandelbrot approximated(width, height, max_iterations, 1);
    approximated.set_reference_orbit(orbit);
    approximated.set_bla_table(table);
    approximated.set_series_approximation(approximation);
    approximated.set_perturbation_enabled(true);
    CHECK(approximated.set_perturbation_kernel(kernel));
    approximated.setView(zoom, center_x, center_y);
    const auto actual = render_iterations(approximated, height);

    CHECK(expected.size() == actual.size());
    int differences = 0;
    for (std::size_t index = 0; index < expected.size(); ++index) {
        differences += expected[index] != actual[index] ? 1 : 0;
    }
    if (differences != 0) {
        std::fprintf(stderr, "series approximation %s/scalar differences: %d\n", kernel,
                     differences);
    }
    CHECK(differences == 0);
}

void test_series_approximation_matches_scalar() {
    for (const char* kernel : {"bla", "bla-scalar", "bla-avx2", "bla-avx512", "bla-neon"}) {
        // Boundary view: exercises both accepted skips and from-zero restarts.
        check_series_approximation_matches_reference(kernel, "0", "1", 1e16, 256);
        // Interior view: large skip, almost every pixel uses the full polynomial.
        check_series_approximation_matches_reference(
            kernel, "-0.743643887037158704752191506114774",
            "0.131825904205311970493132056385139", 1e16, 256);
    }
}

void test_auto_series_approximation() {
    constexpr int width = 64;
    constexpr int height = 64;
    constexpr int max_iterations = 256;
    constexpr double zoom = 1e16;
    auto orbit = std::make_shared<mandelbrot::ReferenceOrbit>(
        mandelbrot::compute_reference_orbit({"0", "1"}, max_iterations, 118));
    auto table = mandelbrot::build_bla_table(*orbit, 3.0 / zoom, 1e-4);
    CHECK(table != nullptr);

    Mandelbrot reference(width, height, max_iterations, 1);
    reference.set_reference_orbit(orbit);
    reference.set_perturbation_enabled(true);
    CHECK(reference.set_perturbation_kernel("scalar"));
    reference.setView(zoom, 0.0, 1.0);
    const auto expected = render_iterations(reference, height);

    Mandelbrot approximated(width, height, max_iterations, 1);
    approximated.set_auto_series_approximation(true);
    approximated.set_reference_orbit(orbit);
    approximated.set_bla_table(table);
    approximated.set_perturbation_enabled(true);
    CHECK(approximated.set_perturbation_kernel("bla"));
    approximated.setView(zoom, 0.0, 1.0);
    const auto actual = render_iterations(approximated, height);
    const auto* const first = approximated.series_approximation();
    CHECK(first != nullptr);
    CHECK(first->skip_iterations >= 32);
    CHECK(first->skip_iterations < max_iterations);
    CHECK(first->radius == 3.0 / zoom);

    int differences = 0;
    for (std::size_t index = 0; index < expected.size(); ++index) {
        differences += expected[index] != actual[index] ? 1 : 0;
    }
    if (differences != 0) {
        std::fprintf(stderr, "auto series approximation/scalar differences: %d\n", differences);
    }
    CHECK(differences == 0);

    // Repeated renders of the same view reuse the cached approximation.
    (void)render_iterations(approximated, height);
    CHECK(approximated.series_approximation() == first);

    // Zooming out enlarges c_max past the stored radius, forcing a rebuild.
    approximated.setView(1e15, 0.0, 1.0);
    (void)render_iterations(approximated, height);
    const auto* const rebuilt = approximated.series_approximation();
    CHECK(rebuilt != nullptr);
    CHECK(rebuilt != first);
    CHECK(rebuilt->radius == 3.0 / 1e15);
}

void test_early_escape_secondary_reference() {
    // c = 0.26 escapes around iteration 30, while a nearby corner reference
    // inside the cardioid covers the full 64-iteration budget. The primary
    // reference therefore ends early and the scalar perturbation fallback must
    // rebase on the secondary reference instead of trusting the short primary
    // orbit (or falling back to double coordinates at deep views).
    constexpr int width = 32;
    constexpr int height = 32;
    constexpr int max_iterations = 64;
    constexpr double zoom = 100.0;
    const mandelbrot::HighPrecisionCenter center{"0.26", "0"};
    constexpr std::uint32_t bits = 128;
    const double delta = 4.0 / static_cast<double>(width) / zoom;
    const double half = 0.5 * static_cast<double>(width) * delta;
    const auto set = mandelbrot::compute_reference_orbit_set(
        center, max_iterations, bits,
        {{-half, -half}, {half, -half}, {-half, half}, {half, half}});
    CHECK(set.primary.escaped);
    CHECK(set.primary.size() <= static_cast<std::size_t>(max_iterations));
    bool has_covering_secondary = false;
    for (const auto& secondary : set.secondary) {
        has_covering_secondary =
            has_covering_secondary ||
            secondary.size() > static_cast<std::size_t>(max_iterations);
    }
    CHECK(has_covering_secondary);

    auto orbit_set = std::make_shared<mandelbrot::ReferenceOrbitSet>(set);
    Mandelbrot perturbed(width, height, max_iterations, 1);
    perturbed.set_reference_orbits(orbit_set);
    perturbed.set_perturbation_enabled(true);
    CHECK(perturbed.set_perturbation_kernel("scalar"));
    perturbed.setView(zoom, std::stod(center.x), std::stod(center.y));
    const auto actual = render_iterations(perturbed, height);

    int differences = 0;
    for (int row = 0; row < height; ++row) {
        for (int col = 0; col < width; ++col) {
            const double offset_real = (col - (width / 2)) * delta;
            const double offset_imag = (row - (height / 2)) * delta;
            const int expected = mandelbrot::compute_pixel_iterations(
                center, offset_real, offset_imag, max_iterations, bits);
            const int value = actual[static_cast<std::size_t>(row) * width + col];
            differences += expected != value ? 1 : 0;
        }
    }
    if (differences != 0) {
        std::fprintf(stderr, "early-escape secondary reference differences: %d\n",
                     differences);
    }
    CHECK(differences == 0);
}

void test_bounded_secondary_search() {
    // Near c = 0.26 the primary orbit escapes early; the corner secondaries are
    // not supplied here, so the view-grid search must find a bounded reference
    // covering max_iterations and the scalar fallback must render exact counts.
    constexpr int width = 32;
    constexpr int height = 32;
    constexpr int max_iterations = 64;
    constexpr std::uint32_t bits = 128;
    constexpr double zoom = 100.0;
    const mandelbrot::HighPrecisionCenter center{"0.26", "0"};
    const auto set = mandelbrot::compute_reference_orbit_set_in_view(
        center, max_iterations, bits, {}, zoom, width, height);
    CHECK(set.primary.escaped);
    CHECK(!set.secondary.empty());
    CHECK(set.secondary.front().real.size() > static_cast<std::size_t>(max_iterations));

    auto orbit_set = std::make_shared<mandelbrot::ReferenceOrbitSet>(set);
    Mandelbrot perturbed(width, height, max_iterations, 1);
    perturbed.set_reference_orbits(orbit_set);
    perturbed.set_perturbation_enabled(true);
    CHECK(perturbed.set_perturbation_kernel("scalar"));
    perturbed.setView(zoom, std::stod(center.x), std::stod(center.y));
    const auto actual = render_iterations(perturbed, height);
    const double delta = 4.0 / static_cast<double>(std::max(width, height)) / zoom;
    int differences = 0;
    for (int row = 0; row < height; ++row) {
        for (int col = 0; col < width; ++col) {
            const double offset_real = (col - (width / 2)) * delta;
            const double offset_imag = (row - (height / 2)) * delta;
            const int expected = mandelbrot::compute_pixel_iterations(
                center, offset_real, offset_imag, max_iterations, bits);
            const int value = actual[static_cast<std::size_t>(row) * width + col];
            differences += expected != value ? 1 : 0;
        }
    }
    if (differences != 0) {
        std::fprintf(stderr, "bounded secondary search differences: %d\n", differences);
    }
    CHECK(differences == 0);

    bool threw = false;
    try {
        (void)mandelbrot::compute_reference_orbit_set_in_view(
            center, max_iterations, bits, {}, 0.0, width, height);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

void test_series_approximation_rejects_repelling() {
    // Near this mini-Mandelbrot the bounded reference orbit is repelling and
    // the low-order series tail grows faster than it shrinks; the builder must
    // reject the unsafe approximation instead of skipping to max_iterations.
    const std::string x =
        "-0.1010963638456203519695216404479978670537525976266505257";
    const std::string y =
        "0.9562865108091391905156731636715731347436237474242878617";
    constexpr double zoom = 2.95455315769e28;
    constexpr int max_iterations = 2000;
    constexpr std::uint32_t bits = 160;
    const auto orbit = mandelbrot::compute_reference_orbit(
        {x, y}, max_iterations, bits);
    CHECK(!orbit.escaped);
    CHECK(orbit.size() > static_cast<std::size_t>(max_iterations));
    const auto approximation = mandelbrot::build_auto_series_approximation(
        orbit, 3.0 / zoom, 4, mandelbrot::max_series_terms, 1e-8);
    CHECK(approximation == nullptr);
}

void test_shift_center_precision() {
    const mandelbrot::HighPrecisionCenter base{"0", "0"};
    const auto simple = mandelbrot::shift_center(base, 1e-17, -2e-17, 256);
    CHECK(std::fabs(simple.x_double - 1e-17) < 1e-30);
    CHECK(std::fabs(simple.y_double + 2e-17) < 1e-30);
    CHECK(simple.x.find("e-18") != std::string::npos ||
          simple.x.find("e-17") != std::string::npos);

    const std::string center_x = "-0.743643887037158704752191506114774";
    const std::string center_y = "0.131825904205311970493132056385139";
    const double zoom = 1e16;
    const std::uint32_t bits = mandelbrot::high_precision_bits(zoom, 0.75);
    const double delta = 4.0 / 64.0 / zoom;
    const double offset_x = 8.0 * delta;
    const double offset_y = -3.0 * delta;
    const auto shifted = mandelbrot::shift_center(
        {center_x, center_y}, offset_x, offset_y, bits);
    CHECK(shifted.x != center_x);
    CHECK(shifted.y != center_y);
    const auto back = mandelbrot::center_shift_pixels(
        {shifted.x, shifted.y}, {center_x, center_y}, delta, bits);
    CHECK(std::fabs(back.first - 8.0) < 1e-9);
    CHECK(std::fabs(back.second + 3.0) < 1e-9);
    const auto forward = mandelbrot::center_shift_pixels(
        {center_x, center_y}, {shifted.x, shifted.y}, delta, bits);
    CHECK(std::fabs(forward.first + 8.0) < 1e-9);
    CHECK(std::fabs(forward.second - 3.0) < 1e-9);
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
    test_reference_orbit_set();
    test_deep_zoom_center_precision();
    test_perturbation_matches_direct_f64();
    test_perturbation_avx2_matches_scalar();
    test_perturbation_bla_matches_scalar();
    test_perturbation_bla_avx2_matches_scalar();
    test_perturbation_bla_avx512_matches_scalar();
    test_perturbation_bla_neon_matches_scalar();
    test_series_approximation_matches_scalar();
    test_auto_series_approximation();
    test_early_escape_secondary_reference();
    test_bounded_secondary_search();
    test_series_approximation_rejects_repelling();
    test_shift_center_precision();
    test_float64_ulp_diagnostic();
    std::puts("high precision tests passed");
    return 0;
}
