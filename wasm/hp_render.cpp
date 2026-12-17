#include "BlaTable.h"
#include "ColorPalette.h"
#include "Mandelbrot.h"
#include "ReferenceOrbit.h"
#include "SeriesApproximation.h"
#include <emscripten/emscripten.h>
#include <mpfr.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// Experimental MPFR/HP rendering module for the static web page. It computes
// the high-precision reference orbit with the MPFR C API directly (no Boost
// dependency) and renders with the scalar BLA/SA perturbation path.

namespace {

using Clock = std::chrono::steady_clock;

constexpr std::uint32_t kMinBits = 64;
constexpr std::uint32_t kMaxBits = 4096;

struct HpModuleState {
    mandelbrot::ColorSettings pending_color;
    mandelbrot::ColorSettings color;
    std::string error;
    std::string orbit_key;
    std::shared_ptr<mandelbrot::ReferenceOrbitSet> orbit_set;
    std::string bla_key;
    std::shared_ptr<const mandelbrot::BlaTable> bla;
    std::shared_ptr<const mandelbrot::SeriesApproximation> sa;
    std::unique_ptr<Mandelbrot> mandelbrot;
    int mandelbrot_width = 0;
    int mandelbrot_height = 0;
    int mandelbrot_max_iterations = 0;
    std::vector<std::uint8_t> rgb;
    std::vector<std::uint8_t> rgba;
    double last_ms = 0.0;
    std::uint32_t last_bits = 0;
};

HpModuleState g;

auto get_bla_and_sa(const mandelbrot::ReferenceOrbit& primary, double zoom,
                    const std::string& key) -> bool;

auto get_mandelbrot(int width, int height, int max_iterations) -> Mandelbrot& {
    if (g.mandelbrot == nullptr || g.mandelbrot_width != width ||
        g.mandelbrot_height != height || g.mandelbrot_max_iterations != max_iterations) {
        g.mandelbrot = std::make_unique<Mandelbrot>(width, height, max_iterations, 1);
        g.mandelbrot->set_pixel_order(Mandelbrot::PixelOrder::Rgb);
        g.mandelbrot_width = width;
        g.mandelbrot_height = height;
        g.mandelbrot_max_iterations = max_iterations;
    }
    return *g.mandelbrot;
}

auto configure_mandelbrot(Mandelbrot& mandelbrot,
                          const std::shared_ptr<mandelbrot::ReferenceOrbitSet>& orbit_set,
                          double zoom, double cx_double, double cy_double, int max_iterations,
                          int multi) -> void {
    mandelbrot.set_color_settings(g.color);
    const mandelbrot::ReferenceOrbit& primary = orbit_set->primary;
    bool bla_active = false;
    if (!primary.escaped && primary.size() > static_cast<std::size_t>(max_iterations)) {
        if (get_bla_and_sa(primary, zoom, g.orbit_key)) {
            mandelbrot.set_bla_table(g.bla);
            bla_active = mandelbrot.set_perturbation_kernel("bla-scalar");
            mandelbrot.set_series_approximation(g.sa);
        }
    }
    if (!bla_active) {
        mandelbrot.set_perturbation_kernel("scalar");
        mandelbrot.set_series_approximation(nullptr);
    }
    if (multi != 0 && !orbit_set->secondary.empty()) {
        mandelbrot.set_reference_orbits(orbit_set);
    } else {
        mandelbrot.set_reference_orbit(
            std::shared_ptr<const mandelbrot::ReferenceOrbit>(orbit_set, &orbit_set->primary));
    }
    mandelbrot.set_perturbation_enabled(true);
    mandelbrot.setView(zoom, cx_double, cy_double);
}

auto elapsed_ms(Clock::time_point start) -> double {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

auto palette_name(int palette) -> const char* {
    switch (palette) {
        case 1: return "grayscale";
        case 2: return "classic";
        case 3: return "custom";
        default: return "blackbody";
    }
}

auto parse_double_full(const char* text, double& value) -> bool {
    if (text == nullptr || *text == '\0') {
        return false;
    }
    char* end = nullptr;
    value = std::strtod(text, &end);
    return end != text && *end == '\0' && std::isfinite(value);
}

auto choose_bits(double zoom, const char* cx_text, const char* cy_text) -> std::uint32_t {
    mpfr_t x, y;
    mpfr_init2(x, kMinBits);
    mpfr_init2(y, kMinBits);
    const int rx = mpfr_set_str(x, cx_text, 10, MPFR_RNDN);
    const int ry = mpfr_set_str(y, cy_text, 10, MPFR_RNDN);
    const double magnitude = std::max(
        std::fabs(mpfr_get_d(x, MPFR_RNDN)), std::fabs(mpfr_get_d(y, MPFR_RNDN)));
    mpfr_clear(x);
    mpfr_clear(y);
    if (rx != 0 || ry != 0) {
        throw std::invalid_argument("invalid high-precision center");
    }
    const double mag = std::max(1.0, magnitude);
    const double required = 64.0 + std::ceil(std::log2(zoom)) + std::ceil(std::log2(mag));
    if (!std::isfinite(required) || required >= static_cast<double>(kMaxBits)) {
        return kMaxBits;
    }
    return static_cast<std::uint32_t>(std::max(static_cast<double>(kMinBits), required));
}

auto compute_mpfr_orbit(const mpfr_t cr, const mpfr_t ci, int max_iterations, mpfr_prec_t bits,
                        std::vector<double>& real, std::vector<double>& imag, bool& escaped) -> void {
    mpfr_t zr, zi, mag, next_r, next_i, tmp;
    mpfr_inits2(bits, zr, zi, mag, next_r, next_i, tmp, (mpfr_ptr)0);
    mpfr_set_zero(zr, 1);
    mpfr_set_zero(zi, 1);
    real.clear();
    imag.clear();
    real.reserve(static_cast<std::size_t>(max_iterations) + 1);
    imag.reserve(static_cast<std::size_t>(max_iterations) + 1);
    escaped = false;
    for (int iteration = 0; iteration <= max_iterations; ++iteration) {
        real.push_back(mpfr_get_d(zr, MPFR_RNDN));
        imag.push_back(mpfr_get_d(zi, MPFR_RNDN));
        mpfr_mul(mag, zr, zr, MPFR_RNDN);
        mpfr_mul(tmp, zi, zi, MPFR_RNDN);
        mpfr_add(mag, mag, tmp, MPFR_RNDN);
        if (mpfr_cmp_ui(mag, 4) > 0) {
            escaped = true;
            break;
        }
        if (iteration == max_iterations) {
            break;
        }
        mpfr_mul(next_r, zr, zr, MPFR_RNDN);
        mpfr_mul(tmp, zi, zi, MPFR_RNDN);
        mpfr_sub(next_r, next_r, tmp, MPFR_RNDN);
        mpfr_add(next_r, next_r, cr, MPFR_RNDN);
        mpfr_mul(next_i, zr, zi, MPFR_RNDN);
        mpfr_mul_ui(next_i, next_i, 2, MPFR_RNDN);
        mpfr_add(next_i, next_i, ci, MPFR_RNDN);
        mpfr_swap(zr, next_r);
        mpfr_swap(zi, next_i);
    }
    mpfr_clears(zr, zi, mag, next_r, next_i, tmp, (mpfr_ptr)0);
}

auto parse_center_mpfr(const char* text, mpfr_prec_t bits, mpfr_t out) -> bool {
    mpfr_init2(out, bits);
    return mpfr_set_str(out, text, 10, MPFR_RNDN) == 0;
}

// Checks whether a pixel perturbation stays below the escape radius until the
// (early-escaping) primary reference orbit ends. Used to cheaply filter
// candidate reference points before paying for a full MPFR orbit.
auto survives_primary_reference(const mandelbrot::ReferenceOrbit& primary, int max_iterations,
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

// When the view center lies outside a nearby mini-Mandelbrot, the primary
// reference orbit escapes early and perturbation cannot render the bounded
// interior pixels correctly. Search a coarse grid inside the view for a
// reference point whose high-precision orbit covers max_iterations and add
// it as a secondary reference (tried from iteration 0 for all pixels).
auto find_bounded_secondary(const mpfr_t base_r, const mpfr_t base_i,
                            const mandelbrot::ReferenceOrbit& primary, int max_iterations,
                            mpfr_prec_t bits, double zoom, int width, int height,
                            mandelbrot::SecondaryReferenceOrbit& result) -> bool {
    if (max_iterations <= 0 || width <= 0 || height <= 0) {
        return false;
    }
    const double delta = 4.0 / static_cast<double>(std::max(width, height)) / zoom;
    const double half_w = 0.5 * static_cast<double>(width) * delta;
    const double half_h = 0.5 * static_cast<double>(height) * delta;
    constexpr int grid_steps = 15; // 31x31 candidate grid across the view
    struct Candidate {
        double fx;
        double fy;
    };
    std::vector<Candidate> candidates;
    candidates.reserve(static_cast<std::size_t>((2 * grid_steps + 1) * (2 * grid_steps + 1)));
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
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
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
    mpfr_t cr, ci, offset;
    mpfr_init2(cr, bits);
    mpfr_init2(ci, bits);
    mpfr_init2(offset, bits);
    int attempts = 0;
    bool found = false;
    for (const Candidate& candidate : candidates) {
        if (attempts >= 8) {
            break;
        }
        const double dc_real = candidate.fx * half_w;
        const double dc_imag = candidate.fy * half_h;
        if (!survives_primary_reference(primary, max_iterations, dc_real, dc_imag)) {
            continue;
        }
        ++attempts;
        mpfr_set(cr, base_r, MPFR_RNDN);
        mpfr_set_d(offset, dc_real, MPFR_RNDN);
        mpfr_add(cr, cr, offset, MPFR_RNDN);
        mpfr_set(ci, base_i, MPFR_RNDN);
        mpfr_set_d(offset, dc_imag, MPFR_RNDN);
        mpfr_add(ci, ci, offset, MPFR_RNDN);
        mandelbrot::SecondaryReferenceOrbit secondary;
        secondary.offset_real = dc_real;
        secondary.offset_imag = dc_imag;
        bool escaped = false;
        compute_mpfr_orbit(cr, ci, max_iterations, bits, secondary.real, secondary.imag,
                           escaped);
        if (!escaped && secondary.real.size() > static_cast<std::size_t>(max_iterations)) {
            result = std::move(secondary);
            found = true;
            break;
        }
    }
    mpfr_clear(cr);
    mpfr_clear(ci);
    mpfr_clear(offset);
    return found;
}

auto compute_orbit_set(const char* cx_text, const char* cy_text, int max_iterations,
                       std::uint32_t bits, int multi, int width, int height, double zoom)
    -> std::shared_ptr<mandelbrot::ReferenceOrbitSet> {
    auto set = std::make_shared<mandelbrot::ReferenceOrbitSet>();
    mpfr_t base_r, base_i;
    if (!parse_center_mpfr(cx_text, bits, base_r) ||
        !parse_center_mpfr(cy_text, bits, base_i)) {
        throw std::invalid_argument("invalid high-precision center");
    }
    mandelbrot::ReferenceOrbit& primary = set->primary;
    primary.bits = bits;
    primary.center_high_real = mpfr_get_d(base_r, MPFR_RNDN);
    primary.center_high_imag = mpfr_get_d(base_i, MPFR_RNDN);
    mpfr_t residual, high;
    mpfr_init2(residual, bits);
    mpfr_init2(high, bits);
    mpfr_set_d(high, primary.center_high_real, MPFR_RNDN);
    mpfr_sub(residual, base_r, high, MPFR_RNDN);
    primary.center_residual_real = mpfr_get_d(residual, MPFR_RNDN);
    mpfr_set_d(high, primary.center_high_imag, MPFR_RNDN);
    mpfr_sub(residual, base_i, high, MPFR_RNDN);
    primary.center_residual_imag = mpfr_get_d(residual, MPFR_RNDN);
    mpfr_clear(residual);
    mpfr_clear(high);
    compute_mpfr_orbit(base_r, base_i, max_iterations, bits, primary.real, primary.imag,
                       primary.escaped);

    if (multi != 0) {
        const double delta = 4.0 / static_cast<double>(std::max(width, height)) / zoom;
        const double ox = 0.5 * width * delta;
        const double oy = 0.5 * height * delta;
        const std::pair<double, double> offsets[4] = {
            {-ox, -oy}, {ox, -oy}, {-ox, oy}, {ox, oy}};
        mpfr_t cr, ci, offset;
        mpfr_init2(cr, bits);
        mpfr_init2(ci, bits);
        mpfr_init2(offset, bits);
        set->secondary.reserve(4);
        for (const auto& [offset_r, offset_i] : offsets) {
            mpfr_set(cr, base_r, MPFR_RNDN);
            mpfr_set_d(offset, offset_r, MPFR_RNDN);
            mpfr_add(cr, cr, offset, MPFR_RNDN);
            mpfr_set(ci, base_i, MPFR_RNDN);
            mpfr_set_d(offset, offset_i, MPFR_RNDN);
            mpfr_add(ci, ci, offset, MPFR_RNDN);
            mandelbrot::SecondaryReferenceOrbit secondary;
            secondary.offset_real = offset_r;
            secondary.offset_imag = offset_i;
            bool escaped = false;
            compute_mpfr_orbit(cr, ci, max_iterations, bits, secondary.real, secondary.imag,
                               escaped);
            set->secondary.push_back(std::move(secondary));
        }
        mpfr_clear(cr);
        mpfr_clear(ci);
        mpfr_clear(offset);
        if (primary.escaped) {
            mandelbrot::SecondaryReferenceOrbit bounded;
            if (find_bounded_secondary(base_r, base_i, primary, max_iterations, bits, zoom,
                                       width, height, bounded)) {
                set->secondary.insert(set->secondary.begin(), std::move(bounded));
            }
        }
    }
    mpfr_clear(base_r);
    mpfr_clear(base_i);
    return set;
}

auto make_key(double zoom, const char* cx_text, const char* cy_text, int max_iterations,
              std::uint32_t bits, int multi, int width, int height) -> std::string {
    char buffer[256];
    if (multi != 0) {
        std::snprintf(buffer, sizeof(buffer), "%s|%s|%d|%u|1|%d|%d|%.17g",
                      cx_text, cy_text, max_iterations, bits, width, height, zoom);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%s|%s|%d|%u|0",
                      cx_text, cy_text, max_iterations, bits);
    }
    return buffer;
}

auto get_orbit_set(const char* cx_text, const char* cy_text, int max_iterations,
                   std::uint32_t bits, int multi, int width, int height, double zoom)
    -> std::shared_ptr<mandelbrot::ReferenceOrbitSet> {
    const std::string key = make_key(zoom, cx_text, cy_text, max_iterations, bits, multi,
                                     width, height);
    if (g.orbit_set != nullptr && key == g.orbit_key) {
        return g.orbit_set;
    }
    g.orbit_set = compute_orbit_set(cx_text, cy_text, max_iterations, bits, multi, width, height,
                                    zoom);
    g.orbit_key = key;
    g.bla_key.clear();
    g.bla.reset();
    g.sa.reset();
    return g.orbit_set;
}

auto get_bla_and_sa(const mandelbrot::ReferenceOrbit& primary, double zoom, const std::string& key)
    -> bool {
    char zoom_key[64];
    std::snprintf(zoom_key, sizeof(zoom_key), "|%.17g", zoom);
    const std::string full_key = key + zoom_key;
    if (g.bla != nullptr && full_key == g.bla_key) {
        return g.bla != nullptr && g.bla->max_length > 1;
    }
    g.bla_key = full_key;
    g.bla.reset();
    g.sa.reset();
    auto table = mandelbrot::build_bla_table(primary, 3.0 / zoom, 1e-4);
    if (table == nullptr || table->max_length <= 1) {
        return false;
    }
    g.bla = std::move(table);
    g.sa = mandelbrot::build_auto_series_approximation(
        primary, 3.0 / zoom, 4, mandelbrot::max_series_terms, 1e-8);
    return true;
}

} // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE void mbh_color_reset(void) {
    g.pending_color = mandelbrot::ColorSettings{};
}

EMSCRIPTEN_KEEPALIVE void mbh_color_set_palette(int palette) {
    g.pending_color.palette = palette_name(palette);
}

EMSCRIPTEN_KEEPALIVE void mbh_color_set_cycle(int cycle) {
    g.pending_color.cycle = cycle;
}

EMSCRIPTEN_KEEPALIVE void mbh_color_set_smooth(int smooth) {
    g.pending_color.smooth = smooth != 0;
}

EMSCRIPTEN_KEEPALIVE void mbh_color_set_interior(int red, int green, int blue) {
    g.pending_color.interior_color = {
        static_cast<std::uint8_t>(red & 0xFF),
        static_cast<std::uint8_t>(green & 0xFF),
        static_cast<std::uint8_t>(blue & 0xFF),
    };
}

EMSCRIPTEN_KEEPALIVE int mbh_color_add_stop(int red, int green, int blue, double position) {
    if (g.pending_color.stops.size() >=
        static_cast<std::size_t>(mandelbrot::max_palette_stops)) {
        g.error = "too many palette stops";
        return 1;
    }
    g.pending_color.stops.push_back({
        {static_cast<std::uint8_t>(red & 0xFF),
         static_cast<std::uint8_t>(green & 0xFF),
         static_cast<std::uint8_t>(blue & 0xFF)},
        position,
    });
    return 0;
}

EMSCRIPTEN_KEEPALIVE int mbh_color_commit(void) {
    g.error.clear();
    if (!mandelbrot::validate_color_settings(g.pending_color, g.error)) {
        return 1;
    }
    g.color = g.pending_color;
    return 0;
}

EMSCRIPTEN_KEEPALIVE const unsigned char* mbh_render(const char* cx_text, const char* cy_text,
                                                     double zoom, int width, int height,
                                                     int max_iterations, int multi) {
    g.error.clear();
    try {
        if (cx_text == nullptr || cy_text == nullptr || !(zoom > 0.0) || !std::isfinite(zoom) ||
            width <= 0 || height <= 0 || width > 4096 || height > 4096 || max_iterations <= 0 ||
            max_iterations > 100000) {
            throw std::invalid_argument("invalid render parameters");
        }
        double cx_double = 0.0;
        double cy_double = 0.0;
        if (!parse_double_full(cx_text, cx_double) || !parse_double_full(cy_text, cy_double)) {
            throw std::invalid_argument("invalid center");
        }
        const std::uint32_t bits = choose_bits(zoom, cx_text, cy_text);
        auto orbit_set = get_orbit_set(cx_text, cy_text, max_iterations, bits, multi, width,
                                       height, zoom);
        Mandelbrot& mandelbrot = get_mandelbrot(width, height, max_iterations);
        configure_mandelbrot(mandelbrot, orbit_set, zoom, cx_double, cy_double, max_iterations,
                             multi);

        const int storage_width = mandelbrot.storage_width();
        g.rgb.assign(
            static_cast<std::size_t>(storage_width) * static_cast<std::size_t>(height) * 3, 0);
        const auto t0 = Clock::now();
        mandelbrot.generate_frame({
            .bgr = g.rgb.data(),
            .bgr_stride = static_cast<std::size_t>(storage_width) * 3,
            .iterations = nullptr,
            .iterations_stride = 0,
        });
        g.last_ms = elapsed_ms(t0);
        g.last_bits = bits;
        g.rgba.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const std::size_t src =
                    (static_cast<std::size_t>(y) * storage_width + x) * 3;
                const std::size_t dst =
                    (static_cast<std::size_t>(y) * width + x) * 4;
                g.rgba[dst] = g.rgb[src];
                g.rgba[dst + 1] = g.rgb[src + 1];
                g.rgba[dst + 2] = g.rgb[src + 2];
                g.rgba[dst + 3] = 255;
            }
        }
        return g.rgba.data();
    } catch (const std::exception& error) {
        g.error = error.what();
        return nullptr;
    } catch (...) {
        g.error = "high-precision render failed";
        return nullptr;
    }
}

EMSCRIPTEN_KEEPALIVE const unsigned char* mbh_render_region(const char* cx_text, const char* cy_text,
                                                           double zoom, int full_width,
                                                           int full_height, int max_iterations,
                                                           int multi, int x, int y, int width,
                                                           int height) {
    g.error.clear();
    try {
        if (cx_text == nullptr || cy_text == nullptr || !(zoom > 0.0) || !std::isfinite(zoom) ||
            full_width <= 0 || full_height <= 0 || full_width > 4096 || full_height > 4096 ||
            max_iterations <= 0 || max_iterations > 100000 || width <= 0 || height <= 0 ||
            x < 0 || y < 0 || x + width > full_width || y + height > full_height) {
            throw std::invalid_argument("invalid region parameters");
        }
        double cx_double = 0.0;
        double cy_double = 0.0;
        if (!parse_double_full(cx_text, cx_double) || !parse_double_full(cy_text, cy_double)) {
            throw std::invalid_argument("invalid center");
        }
        const std::uint32_t bits = choose_bits(zoom, cx_text, cy_text);
        auto orbit_set = get_orbit_set(cx_text, cy_text, max_iterations, bits, multi, full_width,
                                       full_height, zoom);
        Mandelbrot& mandelbrot = get_mandelbrot(full_width, full_height, max_iterations);
        configure_mandelbrot(mandelbrot, orbit_set, zoom, cx_double, cy_double, max_iterations,
                             multi);

        g.rgb.assign(
            static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3, 0);
        const auto t0 = Clock::now();
        mandelbrot.generate_region({
            .x = x,
            .y = y,
            .width = width,
            .height = height,
            .bgr = g.rgb.data(),
            .bgr_stride = static_cast<std::size_t>(width) * 3,
        });
        g.last_ms = elapsed_ms(t0);
        g.last_bits = bits;
        g.rgba.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
        for (int row = 0; row < height; ++row) {
            for (int col = 0; col < width; ++col) {
                const std::size_t src =
                    (static_cast<std::size_t>(row) * width + col) * 3;
                const std::size_t dst =
                    (static_cast<std::size_t>(row) * width + col) * 4;
                g.rgba[dst] = g.rgb[src];
                g.rgba[dst + 1] = g.rgb[src + 1];
                g.rgba[dst + 2] = g.rgb[src + 2];
                g.rgba[dst + 3] = 255;
            }
        }
        return g.rgba.data();
    } catch (const std::exception& error) {
        g.error = error.what();
        return nullptr;
    } catch (...) {
        g.error = "high-precision region render failed";
        return nullptr;
    }
}

EMSCRIPTEN_KEEPALIVE double mbh_last_ms(void) {
    return g.last_ms;
}

EMSCRIPTEN_KEEPALIVE int mbh_last_bits(void) {
    return static_cast<int>(g.last_bits);
}

EMSCRIPTEN_KEEPALIVE const char* mbh_last_error(void) {
    return g.error.c_str();
}

} // extern "C"

int main() {
    return 0;
}
