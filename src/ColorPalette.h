#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mandelbrot {

// One gradient stop in RGB order. Positions are normalized to [0, 1].
struct ColorStop {
    std::array<std::uint8_t, 3> rgb{0, 0, 0};
    double position = 0.0;
};

// Color configuration shared by the CLI, preview and public APIs.
struct ColorSettings {
    // "blackbody", "grayscale", "classic" or "custom".
    std::string palette = "blackbody";
    // Explicit gradient stops used when palette == "custom".
    std::vector<ColorStop> stops;
    // 0 = normalize the gradient over max_iterations; >0 = repeat every cycle
    // iterations.
    int cycle = 0;
    // Continuous (piecewise-linear corrected) coloring; off by default so the
    // classic integer color map path is preserved.
    bool smooth = false;
    // Color used for pixels that reach max_iterations (interior / skipped).
    std::array<std::uint8_t, 3> interior_color{0, 0, 0};
};

inline constexpr int min_palette_stops = 2;
inline constexpr int max_palette_stops = 16;
inline constexpr int max_palette_cycle = 1000000;

// Smooth-color correction lookup table: piecewise linear interpolation of
// 1 - log2(log2(|z|)) over squared escape magnitude r2 in [4, 256].
inline constexpr int smooth_table_segments = 512;
inline constexpr double smooth_table_min_r2 = 4.0;
inline constexpr double smooth_table_max_r2 = 256.0;

[[nodiscard]] auto color_settings_equal(const ColorSettings& a, const ColorSettings& b) -> bool;
[[nodiscard]] auto validate_color_settings(const ColorSettings& settings, std::string& error)
    -> bool;

[[nodiscard]] auto parse_hex_color(std::string_view text,
                                   std::array<std::uint8_t, 3>& rgb) -> bool;
[[nodiscard]] auto format_hex_color(const std::array<std::uint8_t, 3>& rgb) -> std::string;

// Parses "#RRGGBB,#RRGGBB" (uniform positions) or
// "#RRGGBB@0,#RRGGBB@0.25,#RRGGBB@1" (explicit positions). Mixing the two
// styles is rejected.
[[nodiscard]] auto parse_palette_stops(std::string_view text,
                                       std::vector<ColorStop>& stops,
                                       std::string& error) -> bool;
[[nodiscard]] auto format_palette_stops(const std::vector<ColorStop>& stops) -> std::string;

// Builds max_iterations + 1 entries: 0..max_iterations-1 are the palette and
// max_iterations is the interior color, all in output channel order.
[[nodiscard]] auto build_color_map(const ColorSettings& settings, int max_iterations,
                                   bool rgb_order)
    -> std::vector<std::array<std::uint8_t, 3>>;

[[nodiscard]] auto smooth_table() -> const std::array<float, smooth_table_segments + 1>&;

// Piecewise linear escape correction f(r2) so smooth iteration count is
// iter + f(r2). No logarithms are evaluated per pixel.
[[nodiscard]] inline auto smooth_correction(double r2) -> double {
    const auto& table = smooth_table();
    double value = r2;
    if (!(value >= smooth_table_min_r2)) {
        value = smooth_table_min_r2;
    } else if (value >= smooth_table_max_r2) {
        value = smooth_table_max_r2;
    }
    const double scaled =
        (value - smooth_table_min_r2) *
        (static_cast<double>(smooth_table_segments) /
         (smooth_table_max_r2 - smooth_table_min_r2));
    int index = static_cast<int>(scaled);
    if (index >= smooth_table_segments) {
        index = smooth_table_segments - 1;
    }
    const double fraction = scaled - static_cast<double>(index);
    const double a = static_cast<double>(table[static_cast<std::size_t>(index)]);
    const double b = static_cast<double>(table[static_cast<std::size_t>(index + 1)]);
    return a + ((b - a) * fraction);
}

// Smooth color sample for an escaped pixel (iteration < max_iterations).
[[nodiscard]] inline auto sample_smooth_color(
    const std::array<std::uint8_t, 3>* color_map, int max_iterations, int iteration,
    double r2) -> std::array<std::uint8_t, 3> {
    const double max_position =
        static_cast<double>(max_iterations > 1 ? max_iterations - 1 : 0);
    double position = static_cast<double>(iteration) + smooth_correction(r2);
    if (!(position >= 0.0)) {
        position = 0.0;
    } else if (position > max_position) {
        position = max_position;
    }
    int index = static_cast<int>(position);
    if (index >= max_iterations) {
        index = max_iterations - 1;
    }
    if (index < 0) {
        index = 0;
    }
    const int next = index + 1 < max_iterations ? index + 1 : index;
    const double fraction = position - static_cast<double>(index);
    const auto& a = color_map[index];
    const auto& b = color_map[next];
    const auto blend = [fraction](std::uint8_t low, std::uint8_t high) -> std::uint8_t {
        const double value =
            static_cast<double>(low) +
            ((static_cast<double>(high) - static_cast<double>(low)) * fraction);
        const int rounded = static_cast<int>(value + (value >= 0.0 ? 0.5 : -0.5));
        return static_cast<std::uint8_t>(rounded < 0 ? 0 : (rounded > 255 ? 255 : rounded));
    };
    return {blend(a[0], b[0]), blend(a[1], b[1]), blend(a[2], b[2])};
}

// Writes the final pixel color: iteration == max_iterations uses the interior
// entry; otherwise the smooth interpolation or integer lookup.
inline void write_pixel_color(std::uint8_t* pixel, const std::array<std::uint8_t, 3>* color_map,
                              int max_iterations, int iteration, double escape_r2,
                              bool smooth) {
    if (smooth && iteration < max_iterations) {
        const auto color = sample_smooth_color(color_map, max_iterations, iteration, escape_r2);
        pixel[0] = color[0];
        pixel[1] = color[1];
        pixel[2] = color[2];
        return;
    }
    const auto& color = color_map[iteration];
    pixel[0] = color[0];
    pixel[1] = color[1];
    pixel[2] = color[2];
}

} // namespace mandelbrot
