#pragma once
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <toml++/toml.hpp>
#include "ColorPalette.h"

namespace mandelbrot::toml_config {

inline auto section(const toml::table& root, const char* key, const char* context,
                    std::string& error) -> const toml::table* {
    const toml::node* node = root.get(key);
    if (node == nullptr) {
        return nullptr;
    }
    const toml::table* table = node->as_table();
    if (table == nullptr) {
        error = std::string("invalid ") + context + " section [" + key + "]";
    }
    return table;
}

inline auto read_string(const toml::table& table, const char* key, const char* context,
                        std::string& target, std::string& error) -> bool {
    const toml::node* node = table.get(key);
    if (node == nullptr) {
        return true;
    }
    const toml::value<std::string>* value = node->as_string();
    if (value == nullptr) {
        error = std::string("invalid string for ") + context + "." + key;
        return false;
    }
    target = value->get();
    return true;
}

inline auto read_int64(const toml::table& table, const char* key, const char* context,
                       std::int64_t& target, std::string& error) -> bool {
    const toml::node* node = table.get(key);
    if (node == nullptr) {
        return true;
    }
    const toml::value<std::int64_t>* value = node->as_integer();
    if (value == nullptr) {
        error = std::string("invalid integer for ") + context + "." + key;
        return false;
    }
    target = value->get();
    return true;
}

inline auto read_int(const toml::table& table, const char* key, const char* context,
                     int& target, std::string& error) -> bool {
    std::int64_t value = target;
    if (!read_int64(table, key, context, value, error)) {
        return false;
    }
    if (value < std::numeric_limits<int>::min() ||
        value > std::numeric_limits<int>::max()) {
        error = std::string("integer out of range for ") + context + "." + key;
        return false;
    }
    target = static_cast<int>(value);
    return true;
}

inline auto read_double(const toml::table& table, const char* key, const char* context,
                        double& target, std::string& error) -> bool {
    const toml::node* node = table.get(key);
    if (node == nullptr) {
        return true;
    }
    if (const toml::value<double>* value = node->as_floating_point()) {
        target = value->get();
        return true;
    }
    if (const toml::value<std::int64_t>* value = node->as_integer()) {
        target = static_cast<double>(value->get());
        return true;
    }
    error = std::string("invalid number for ") + context + "." + key;
    return false;
}

inline auto read_bool(const toml::table& table, const char* key, const char* context,
                      bool& target, std::string& error) -> bool {
    const toml::node* node = table.get(key);
    if (node == nullptr) {
        return true;
    }
    const toml::value<bool>* value = node->as_boolean();
    if (value == nullptr) {
        error = std::string("invalid boolean for ") + context + "." + key;
        return false;
    }
    target = value->get();
    return true;
}

inline auto read_color(const toml::table& table, const char* key, const char* context,
                       std::array<std::uint8_t, 3>& target, std::string& error) -> bool {
    std::string text;
    if (!read_string(table, key, context, text, error)) {
        return false;
    }
    if (table.get(key) != nullptr && !parse_hex_color(text, target)) {
        error = std::string("invalid color for ") + context + "." + key + ": " + text;
        return false;
    }
    return true;
}

inline auto read_color_settings(const toml::table& color_table, ColorSettings& settings,
                                std::string& error) -> bool {
    if (!read_string(color_table, "palette", "color", settings.palette, error) ||
        !read_bool(color_table, "smooth", "color", settings.smooth, error) ||
        !read_color(color_table, "interior_color", "color", settings.interior_color, error) ||
        !read_int(color_table, "cycle", "color", settings.cycle, error)) {
        return false;
    }
    const toml::node* stops_node = color_table.get("stops");
    if (stops_node != nullptr) {
        const toml::array* stops = stops_node->as_array();
        if (stops == nullptr) {
            error = "invalid array for color.stops";
            return false;
        }
        std::vector<ColorStop> parsed;
        parsed.reserve(stops->size());
        for (const toml::node& entry : *stops) {
            const toml::table* stop_table = entry.as_table();
            if (stop_table == nullptr) {
                error = "each color.stops entry must be a table { color, position }";
                return false;
            }
            ColorStop stop;
            std::string color_text;
            if (!read_string(*stop_table, "color", "color.stops", color_text, error)) {
                return false;
            }
            if (stop_table->get("color") == nullptr ||
                !parse_hex_color(color_text, stop.rgb)) {
                error = "missing or invalid color in color.stops";
                return false;
            }
            if (!read_double(*stop_table, "position", "color.stops", stop.position, error)) {
                return false;
            }
            if (stop_table->get("position") == nullptr) {
                error = "missing position in color.stops";
                return false;
            }
            parsed.push_back(stop);
        }
        settings.stops = std::move(parsed);
    }
    return true;
}

inline auto make_color_table(const ColorSettings& settings) -> toml::table {
    toml::table color;
    color.insert_or_assign("palette", settings.palette);
    color.insert_or_assign("smooth", settings.smooth);
    color.insert_or_assign("interior_color", format_hex_color(settings.interior_color));
    color.insert_or_assign("cycle", settings.cycle);
    toml::array stops;
    for (const ColorStop& stop : settings.stops) {
        toml::table stop_table;
        stop_table.insert_or_assign("color", format_hex_color(stop.rgb));
        stop_table.insert_or_assign("position", stop.position);
        stops.push_back(std::move(stop_table));
    }
    color.insert_or_assign("stops", std::move(stops));
    return color;
}

inline auto render_to_string(const toml::table& root) -> std::string {
    std::ostringstream stream;
    stream << root;
    return stream.str();
}

} // namespace mandelbrot::toml_config
