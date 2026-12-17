#include "ColorPalette.h"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace mandelbrot {
namespace {

auto hex_digit(char character) -> int {
    if (character >= '0' && character <= '9') {
        return character - '0';
    }
    if (character >= 'a' && character <= 'f') {
        return character - 'a' + 10;
    }
    if (character >= 'A' && character <= 'F') {
        return character - 'A' + 10;
    }
    return -1;
}

auto parse_double(std::string_view text, double& value) -> bool {
    if (text.empty()) {
        return false;
    }
    const std::string buffer(text);
    char* end = nullptr;
    errno = 0;
    const double parsed = std::strtod(buffer.c_str(), &end);
    if (end != buffer.c_str() + buffer.size() || errno == ERANGE ||
        !std::isfinite(parsed)) {
        return false;
    }
    value = parsed;
    return true;
}

auto trim(std::string_view text) -> std::string_view {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\r' ||
                           text[begin] == '\n')) {
        ++begin;
    }
    while (end > begin &&
           (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r' ||
            text[end - 1] == '\n')) {
        --end;
    }
    return text.substr(begin, end - begin);
}

auto format_double(double value) -> std::string {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.17g", value);
    return buffer;
}

auto clamp_byte(double value) -> std::uint8_t {
    const double clamped = std::clamp(value, 0.0, 255.0);
    return static_cast<std::uint8_t>(clamped);
}

auto sample_stops(const std::vector<ColorStop>& stops, double t,
                  std::array<std::uint8_t, 3>& rgb) -> void {
    if (stops.empty()) {
        rgb = {0, 0, 0};
        return;
    }
    if (t <= stops.front().position) {
        rgb = stops.front().rgb;
        return;
    }
    if (t >= stops.back().position) {
        rgb = stops.back().rgb;
        return;
    }
    for (std::size_t index = 0; index + 1 < stops.size(); ++index) {
        const ColorStop& a = stops[index];
        const ColorStop& b = stops[index + 1];
        if (t >= a.position && t <= b.position) {
            const double span = b.position - a.position;
            const double f = span > 0.0 ? (t - a.position) / span : 1.0;
            for (int channel = 0; channel < 3; ++channel) {
                const double value =
                    static_cast<double>(a.rgb[static_cast<std::size_t>(channel)]) +
                    ((static_cast<double>(b.rgb[static_cast<std::size_t>(channel)]) -
                      static_cast<double>(a.rgb[static_cast<std::size_t>(channel)])) *
                     f);
                rgb[static_cast<std::size_t>(channel)] = clamp_byte(value + 0.5);
            }
            return;
        }
    }
    rgb = stops.back().rgb;
}

auto to_pixel_order(const std::array<std::uint8_t, 3>& rgb, bool rgb_order)
    -> std::array<std::uint8_t, 3> {
    if (rgb_order) {
        return rgb;
    }
    return {rgb[2], rgb[1], rgb[0]};
}

} // namespace

auto color_settings_equal(const ColorSettings& a, const ColorSettings& b) -> bool {
    if (a.palette != b.palette || a.cycle != b.cycle || a.smooth != b.smooth ||
        a.interior_color != b.interior_color || a.stops.size() != b.stops.size()) {
        return false;
    }
    for (std::size_t index = 0; index < a.stops.size(); ++index) {
        if (a.stops[index].position != b.stops[index].position ||
            a.stops[index].rgb != b.stops[index].rgb) {
            return false;
        }
    }
    return true;
}

auto validate_color_settings(const ColorSettings& settings, std::string& error) -> bool {
    if (settings.palette != "blackbody" && settings.palette != "grayscale" &&
        settings.palette != "classic" && settings.palette != "custom") {
        error = "invalid palette in config: " + settings.palette;
        return false;
    }
    if (settings.cycle < 0 || settings.cycle > max_palette_cycle) {
        error = "invalid palette cycle in config";
        return false;
    }
    if (settings.palette == "custom") {
        if (settings.stops.size() < static_cast<std::size_t>(min_palette_stops) ||
            settings.stops.size() > static_cast<std::size_t>(max_palette_stops)) {
            error = "custom palette needs 2..16 stops";
            return false;
        }
        for (std::size_t index = 0; index < settings.stops.size(); ++index) {
            const double position = settings.stops[index].position;
            if (!std::isfinite(position) || position < 0.0 || position > 1.0) {
                error = "custom palette stop position must be in [0, 1]";
                return false;
            }
            if (index > 0 && !(position > settings.stops[index - 1].position)) {
                error = "custom palette stop positions must be strictly increasing";
                return false;
            }
        }
    }
    return true;
}

auto parse_hex_color(std::string_view text, std::array<std::uint8_t, 3>& rgb) -> bool {
    text = trim(text);
    if (!text.empty() && text.front() == '#') {
        text.remove_prefix(1);
    }
    if (text.size() != 6) {
        return false;
    }
    std::array<std::uint8_t, 3> parsed{};
    for (std::size_t index = 0; index < 3; ++index) {
        const int high = hex_digit(text[index * 2]);
        const int low = hex_digit(text[index * 2 + 1]);
        if (high < 0 || low < 0) {
            return false;
        }
        parsed[index] = static_cast<std::uint8_t>((high << 4) | low);
    }
    rgb = parsed;
    return true;
}

auto format_hex_color(const std::array<std::uint8_t, 3>& rgb) -> std::string {
    char buffer[8];
    std::snprintf(buffer, sizeof(buffer), "#%02X%02X%02X", rgb[0], rgb[1], rgb[2]);
    return buffer;
}

auto parse_palette_stops(std::string_view text, std::vector<ColorStop>& stops,
                         std::string& error) -> bool {
    error.clear();
    std::vector<ColorStop> parsed;
    bool have_explicit = false;
    bool have_uniform = false;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t comma = text.find(',', start);
        const std::string_view token =
            trim(text.substr(start, comma == std::string_view::npos ? std::string_view::npos
                                                                    : comma - start));
        if (!token.empty()) {
            const std::size_t at = token.find('@');
            const std::string_view color_text =
                at == std::string_view::npos ? token : token.substr(0, at);
            ColorStop stop;
            if (!parse_hex_color(color_text, stop.rgb)) {
                error = "invalid palette color: " + std::string(color_text);
                return false;
            }
            if (at != std::string_view::npos) {
                if (token.find('@', at + 1) != std::string_view::npos ||
                    !parse_double(trim(token.substr(at + 1)), stop.position)) {
                    error = "invalid palette stop position: " + std::string(token);
                    return false;
                }
                have_explicit = true;
            } else {
                have_uniform = true;
            }
            parsed.push_back(stop);
        }
        if (comma == std::string_view::npos) {
            break;
        }
        start = comma + 1;
    }
    if (have_explicit && have_uniform) {
        error = "palette stops must all use #RRGGBB or all use #RRGGBB@position";
        return false;
    }
    if (parsed.size() < static_cast<std::size_t>(min_palette_stops) ||
        parsed.size() > static_cast<std::size_t>(max_palette_stops)) {
        error = "palette needs 2..16 stops";
        return false;
    }
    if (!have_explicit) {
        for (std::size_t index = 0; index < parsed.size(); ++index) {
            parsed[index].position =
                static_cast<double>(index) / static_cast<double>(parsed.size() - 1);
        }
    } else {
        for (std::size_t index = 0; index < parsed.size(); ++index) {
            if (!(parsed[index].position >= 0.0 && parsed[index].position <= 1.0)) {
                error = "palette stop position must be in [0, 1]";
                return false;
            }
            if (index > 0 && !(parsed[index].position > parsed[index - 1].position)) {
                error = "palette stop positions must be strictly increasing";
                return false;
            }
        }
    }
    stops = std::move(parsed);
    return true;
}

auto format_palette_stops(const std::vector<ColorStop>& stops) -> std::string {
    std::string result;
    for (std::size_t index = 0; index < stops.size(); ++index) {
        if (index != 0) {
            result += ',';
        }
        result += format_hex_color(stops[index].rgb);
        result += '@';
        result += format_double(stops[index].position);
    }
    return result;
}

auto build_color_map(const ColorSettings& settings, int max_iterations, bool rgb_order)
    -> std::vector<std::array<std::uint8_t, 3>> {
    std::vector<std::array<std::uint8_t, 3>> color_map;
    color_map.reserve(static_cast<std::size_t>(max_iterations) + 1);
    const float iter_scale = 4.0F;
    const float min_kelvin = 100.0F;
    const float max_kelvin = 6000.0F;
    auto clamp = [](float value) -> std::uint8_t {
        return static_cast<std::uint8_t>(std::clamp(value, 0.0F, 255.0F));
    };
    const double custom_cycle =
        settings.cycle > 0 ? static_cast<double>(settings.cycle)
                           : static_cast<double>(std::max(1, max_iterations - 1));
    const bool cyclic_custom = settings.cycle > 0;
    for (int iter = 0; iter < max_iterations; ++iter) {
        float r = 0.0F;
        float g = 0.0F;
        float b = 0.0F;
        if (settings.palette == "custom") {
            double t = static_cast<double>(iter) / custom_cycle;
            if (cyclic_custom) {
                t -= std::floor(t);
            } else {
                t = std::clamp(t, 0.0, 1.0);
            }
            std::array<std::uint8_t, 3> rgb{};
            sample_stops(settings.stops, t, rgb);
            r = static_cast<float>(rgb[0]);
            g = static_cast<float>(rgb[1]);
            b = static_cast<float>(rgb[2]);
        } else if (settings.palette == "grayscale") {
            const float t =
                static_cast<float>(iter) /
                static_cast<float>(std::max(1, max_iterations - 1));
            const float value = clamp(255.0F * std::sqrt(t));
            r = value;
            g = value;
            b = value;
        } else if (settings.palette == "classic") {
            // Classic rainbow: hue starts at red and repeats every 360
            // iterations regardless of max_iterations.
            constexpr int classic_cycle_length = 360;
            const int cycle = iter % classic_cycle_length;
            const float hue =
                static_cast<float>(cycle) / static_cast<float>(classic_cycle_length);
            const float scaled = hue * 6.0F;
            const float sector_float = std::floor(scaled);
            const int sector = static_cast<int>(sector_float) % 6;
            const float f = scaled - sector_float;
            constexpr float saturation = 0.8F;
            constexpr float brightness = 0.8F;
            const float value = 255.0F * brightness;
            const float p = value * (1.0F - saturation);
            const float q = value * (1.0F - (saturation * f));
            const float u = value * (1.0F - (saturation * (1.0F - f)));
            switch (sector) {
                case 0: r = value; g = u; b = p; break;
                case 1: r = q; g = value; b = p; break;
                case 2: r = p; g = value; b = u; break;
                case 3: r = p; g = q; b = value; break;
                case 4: r = u; g = p; b = value; break;
                default: r = value; g = p; b = q; break;
            }
        } else {
            const float kelvin =
                std::min(min_kelvin + (iter_scale * static_cast<float>(iter)), max_kelvin);
            b = 51 * iter_scale * kelvin * (kelvin - 2000) / 800 / max_kelvin;
            g = 51 * iter_scale * kelvin * (kelvin - 500) / 1100 / max_kelvin;
            r = 255 * iter_scale * kelvin / max_kelvin;
        }
        const std::array<std::uint8_t, 3> rgb = {clamp(r), clamp(g), clamp(b)};
        color_map.push_back(to_pixel_order(rgb, rgb_order));
    }
    color_map.push_back(to_pixel_order(settings.interior_color, rgb_order));
    return color_map;
}

auto smooth_table() -> const std::array<float, smooth_table_segments + 1>& {
    static const std::array<float, smooth_table_segments + 1> table = [] {
        std::array<float, smooth_table_segments + 1> result{};
        const double step =
            (smooth_table_max_r2 - smooth_table_min_r2) /
            static_cast<double>(smooth_table_segments);
        for (int index = 0; index <= smooth_table_segments; ++index) {
            const double r2 =
                smooth_table_min_r2 + (static_cast<double>(index) * step);
            // log2(log2(sqrt(r2))) = log2(0.5 * log2(r2)).
            const double correction =
                1.0 - std::log2(0.5 * std::log2(r2));
            result[static_cast<std::size_t>(index)] =
                static_cast<float>(correction);
        }
        return result;
    }();
    return table;
}

} // namespace mandelbrot
