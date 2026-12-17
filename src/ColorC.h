#pragma once
#include <cstdint>
#include <stdexcept>
#include <string>
#include "ColorPalette.h"

namespace mandelbrot {

inline auto interior_color_from_u32(std::uint32_t value)
    -> std::array<std::uint8_t, 3> {
    return {static_cast<std::uint8_t>((value >> 16) & 0xFFu),
            static_cast<std::uint8_t>((value >> 8) & 0xFFu),
            static_cast<std::uint8_t>(value & 0xFFu)};
}

inline auto interior_color_to_u32(const std::array<std::uint8_t, 3>& rgb)
    -> std::uint32_t {
    return (static_cast<std::uint32_t>(rgb[0]) << 16) |
           (static_cast<std::uint32_t>(rgb[1]) << 8) |
           static_cast<std::uint32_t>(rgb[2]);
}

// Applies optional C API color fields to a ColorSettings value. Only fields
// whose `has_*` flag is true were covered by the caller's struct_size.
inline void apply_c_color_overrides(
    ColorSettings& color, const char* palette, bool has_palette,
    const char* palette_stops, bool has_stops, int palette_cycle, bool has_cycle,
    int smooth_color, bool has_smooth, std::uint32_t interior_color,
    bool has_interior) {
    bool palette_explicit = false;
    if (has_palette && palette != nullptr && palette[0] != '\0') {
        color.palette = palette;
        palette_explicit = true;
    }
    if (has_stops && palette_stops != nullptr && palette_stops[0] != '\0') {
        std::string parse_error;
        std::vector<ColorStop> stops;
        if (!parse_palette_stops(palette_stops, stops, parse_error)) {
            throw std::invalid_argument("invalid palette_stops: " + parse_error);
        }
        color.stops = std::move(stops);
        if (!palette_explicit || color.palette == "custom") {
            color.palette = "custom";
        }
    }
    if (has_cycle) {
        if (palette_cycle < 0 || palette_cycle > max_palette_cycle) {
            throw std::invalid_argument("palette_cycle is out of range");
        }
        color.cycle = palette_cycle;
    }
    if (has_smooth) {
        if (smooth_color != 0 && smooth_color != 1) {
            throw std::invalid_argument("smooth_color must be 0 or 1");
        }
        color.smooth = smooth_color != 0;
    }
    if (has_interior) {
        if ((interior_color & 0xFF000000u) != 0u) {
            throw std::invalid_argument("interior_color must be 0xRRGGBB");
        }
        color.interior_color = interior_color_from_u32(interior_color);
    }
    std::string validation_error;
    if (!validate_color_settings(color, validation_error)) {
        throw std::invalid_argument(validation_error);
    }
}

} // namespace mandelbrot
