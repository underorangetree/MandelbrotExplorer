#include "ConfigFile.h"
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <map>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include "MandelbrotLimits.h"

namespace mandelbrot {
namespace {

constexpr int min_device = -1;
constexpr int max_device = 255;
constexpr double min_fps = 0.001;
constexpr double max_fps = 1000.0;
constexpr double min_duration = 0.001;
constexpr double max_duration = 86400.0;
constexpr double min_zoom = 1e-12;
constexpr double max_zoom = 1e300;
constexpr double min_perturbation_threshold = 1.0;
constexpr double max_perturbation_threshold = 1e9;
constexpr double min_center = -10.0;
constexpr double max_center = 10.0;

auto trim(std::string_view text) -> std::string_view {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end &&
           (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\r' ||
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

auto parse_int(std::string_view text, int& value) -> bool {
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto result = std::from_chars(begin, end, value);
    return result.ec == std::errc{} && result.ptr == end;
}

auto parse_double(std::string_view text, double& value) -> bool {
    // std::from_chars for floating-point values is not available in older
    // libc++ (the macOS CI toolchain), so parse through strtod while still
    // requiring the whole trimmed value to match.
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

auto parse_bool(std::string_view text, bool& value) -> bool {
    if (text == "1" || text == "true" || text == "yes" || text == "on") {
        value = true;
        return true;
    }
    if (text == "0" || text == "false" || text == "no" || text == "off") {
        value = false;
        return true;
    }
    return false;
}

auto format_double(double value) -> std::string {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.17g", value);
    return buffer;
}

auto format_bool(bool value) -> std::string {
    return value ? "1" : "0";
}

auto is_one_of(const std::string& value, std::initializer_list<const char*> allowed)
    -> bool {
    for (const char* candidate : allowed) {
        if (value == candidate) {
            return true;
        }
    }
    return false;
}

auto is_valid_codec(const std::string& codec) -> bool {
    // Matches VideoCodec.h (kept here without including OpenCV in the core).
    return is_one_of(codec, {"mp4v", "h264", "avc1", "h265", "hevc", "vp9", "av1", "mjpg"});
}

} // namespace

auto validate_render_settings(const RenderSettings& settings, std::string& error) -> bool {
    if (settings.width < mandelbrot::min_dimension ||
        settings.width > mandelbrot::max_dimension ||
        settings.height < mandelbrot::min_dimension ||
        settings.height > mandelbrot::max_dimension) {
        error = "invalid render dimensions in config";
        return false;
    }
    if (settings.max_iterations < mandelbrot::min_iteration_count ||
        settings.max_iterations > mandelbrot::max_iteration_count) {
        error = "invalid max iterations in config";
        return false;
    }
    if (settings.threads < 0 || settings.threads > mandelbrot::max_thread_count) {
        error = "invalid thread count in config";
        return false;
    }
    if (settings.device < min_device || settings.device > max_device) {
        error = "invalid GPU device index in config";
        return false;
    }
    if (!is_one_of(settings.backend, {"auto", "cpu", "gpu", "vulkan", "cuda"})) {
        error = "invalid backend in config: " + settings.backend;
        return false;
    }
    if (!is_one_of(settings.precision, {"float64", "float32", "double-single"})) {
        error = "invalid precision in config: " + settings.precision;
        return false;
    }
    if (!is_one_of(settings.kernel, {"auto", "scalar", "avx2", "avx512", "neon"})) {
        error = "invalid kernel in config: " + settings.kernel;
        return false;
    }
    if (!is_one_of(settings.palette, {"blackbody", "grayscale", "classic"})) {
        error = "invalid palette in config: " + settings.palette;
        return false;
    }
    const ZoomAnimation& animation = settings.animation;
    if (!std::isfinite(animation.center_x) || !std::isfinite(animation.center_y) ||
        animation.center_x < min_center || animation.center_x > max_center ||
        animation.center_y < min_center || animation.center_y > max_center) {
        error = "invalid animation center in config";
        return false;
    }
    if (!std::isfinite(animation.start_zoom) || animation.start_zoom < min_zoom ||
        animation.start_zoom > max_zoom) {
        error = "invalid start zoom in config";
        return false;
    }
    if (!std::isfinite(animation.end_zoom) ||
        (animation.end_zoom != 0.0 &&
         (animation.end_zoom < min_zoom || animation.end_zoom > max_zoom))) {
        error = "invalid end zoom in config";
        return false;
    }
    if (animation.end_zoom <= 0.0) {
        const double default_end = default_end_zoom(animation.start_zoom);
        if (!std::isfinite(default_end) || default_end <= 0.0 ||
            default_end > max_zoom) {
            error = "default end zoom overflows in config; set animation_end_zoom explicitly";
            return false;
        }
    }
    if (animation.easing != ZoomEasing::Smoothstep &&
        animation.easing != ZoomEasing::Linear) {
        error = "invalid animation easing in config";
        return false;
    }
    if (!std::isfinite(settings.perturbation_threshold_ulps) ||
        settings.perturbation_threshold_ulps < min_perturbation_threshold ||
        settings.perturbation_threshold_ulps > max_perturbation_threshold) {
        error = "invalid perturbation threshold in config";
        return false;
    }
    return true;
}

auto validate_render_job_config(const RenderJobConfig& config, std::string& error) -> bool {
    if (!validate_render_settings(config.settings, error)) {
        return false;
    }
    if (!std::isfinite(config.fps) || config.fps < min_fps || config.fps > max_fps) {
        error = "invalid FPS in config";
        return false;
    }
    if (!std::isfinite(config.duration_seconds) ||
        config.duration_seconds < min_duration ||
        config.duration_seconds > max_duration) {
        error = "invalid duration in config";
        return false;
    }
    if (config.fps * config.duration_seconds < 1.0) {
        error = "FPS * duration must be at least 1 frame in config";
        return false;
    }
    if (config.output_file.empty()) {
        error = "output file in config must not be empty";
        return false;
    }
    if (!is_valid_codec(config.codec)) {
        error = "invalid codec in config: " + config.codec;
        return false;
    }
    if (config.quality < -1 || config.quality > 100) {
        error = "invalid quality in config";
        return false;
    }
    return true;
}

auto load_render_job_config(const std::string& path, RenderJobConfig& config,
                            std::string& error) -> bool {
    error.clear();
    if (path.empty()) {
        error = "config path must not be empty";
        return false;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "could not open config file: " + path;
        return false;
    }
    std::map<std::string, std::string> values;
    std::string line;
    int line_number = 0;
    while (std::getline(file, line)) {
        ++line_number;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const std::string_view trimmed = trim(line);
        if (trimmed.empty() || trimmed.front() == '#') {
            continue;
        }
        const std::size_t separator = trimmed.find('=');
        if (separator == std::string_view::npos) {
            error = "invalid config line " + std::to_string(line_number);
            return false;
        }
        const std::string key(trim(trimmed.substr(0, separator)));
        const std::string value(trim(trimmed.substr(separator + 1)));
        if (key.empty()) {
            error = "empty key in config line " + std::to_string(line_number);
            return false;
        }
        values[key] = value;
    }
    if (!file.eof() && file.fail()) {
        error = "could not read config file: " + path;
        return false;
    }

    const auto version_it = values.find("version");
    int version = 0;
    if (version_it == values.end() || !parse_int(version_it->second, version) ||
        version != 1) {
        error = "missing or unsupported config version";
        return false;
    }

    RenderJobConfig loaded;
    const auto read_string = [&](const char* key, std::string& target) -> bool {
        if (const auto it = values.find(key); it != values.end()) {
            target = it->second;
        }
        return true;
    };
    const auto read_int = [&](const char* key, int& target) -> bool {
        const auto it = values.find(key);
        if (it == values.end()) {
            return true;
        }
        int parsed = 0;
        if (!parse_int(it->second, parsed)) {
            error = std::string("invalid integer for ") + key;
            return false;
        }
        target = parsed;
        return true;
    };
    const auto read_double = [&](const char* key, double& target) -> bool {
        const auto it = values.find(key);
        if (it == values.end()) {
            return true;
        }
        double parsed = 0.0;
        if (!parse_double(it->second, parsed)) {
            error = std::string("invalid number for ") + key;
            return false;
        }
        target = parsed;
        return true;
    };
    const auto read_bool = [&](const char* key, bool& target) -> bool {
        const auto it = values.find(key);
        if (it == values.end()) {
            return true;
        }
        bool parsed = false;
        if (!parse_bool(it->second, parsed)) {
            error = std::string("invalid boolean for ") + key;
            return false;
        }
        target = parsed;
        return true;
    };

    RenderSettings& settings = loaded.settings;
    read_string("backend", settings.backend);
    read_string("precision", settings.precision);
    read_string("palette", settings.palette);
    read_string("kernel", settings.kernel);
    if (!read_int("width", settings.width) || !read_int("height", settings.height) ||
        // A preview config stores its viewport size in width/height and its
        // export resolution in export_width/export_height; prefer the latter
        // so importing preview.ini reproduces the preview's video export size.
        !read_int("export_width", settings.width) ||
        !read_int("export_height", settings.height) ||
        !read_int("max_iterations", settings.max_iterations) ||
        !read_int("threads", settings.threads) || !read_int("device", settings.device) ||
        !read_double("perturbation_threshold_ulps",
                     settings.perturbation_threshold_ulps) ||
        !read_bool("gpu_bla", settings.gpu_bla) ||
        !read_bool("multi_reference", settings.multi_reference) ||
        !read_double("center_x", settings.animation.center_x) ||
        !read_double("center_y", settings.animation.center_y) ||
        !read_string("center_x_text", settings.center_x_text) ||
        !read_string("center_y_text", settings.center_y_text) ||
        !read_double("animation_start_zoom", settings.animation.start_zoom) ||
        !read_double("animation_end_zoom", settings.animation.end_zoom) ||
        !read_double("animation_fps", loaded.fps) ||
        !read_double("animation_duration", loaded.duration_seconds) ||
        !read_string("export_video_output", loaded.output_file) ||
        !read_string("export_codec", loaded.codec) ||
        !read_int("export_quality", loaded.quality) ||
        !read_string("frame_times_file", loaded.frame_times_file) ||
        !read_bool("force_direct", loaded.force_direct)) {
        return false;
    }
    std::string easing_name = zoom_easing_name(settings.animation.easing);
    read_string("animation_easing", easing_name);
    if (!zoom_easing_from_name(easing_name, settings.animation.easing)) {
        error = "invalid animation easing in config: " + easing_name;
        return false;
    }
    if (settings.center_x_text.empty()) {
        settings.center_x_text = format_double(settings.animation.center_x);
    }
    if (settings.center_y_text.empty()) {
        settings.center_y_text = format_double(settings.animation.center_y);
    }
    if (!validate_render_job_config(loaded, error)) {
        return false;
    }
    config = std::move(loaded);
    return true;
}

auto save_render_job_config(const std::string& path, const RenderJobConfig& config,
                            std::string& error) -> bool {
    error.clear();
    if (path.empty()) {
        error = "config path must not be empty";
        return false;
    }
    if (!validate_render_job_config(config, error)) {
        return false;
    }
    const std::filesystem::path target(path);
    if (target.has_parent_path()) {
        std::error_code directory_error;
        std::filesystem::create_directories(target.parent_path(), directory_error);
        if (directory_error) {
            error = "could not create config directory " +
                    target.parent_path().string() + ": " + directory_error.message();
            return false;
        }
    }
    const std::string temporary_path = path + ".tmp";
    std::ofstream file(temporary_path, std::ios::binary | std::ios::trunc);
    if (!file) {
        error = "could not open config for write: " + temporary_path;
        return false;
    }
    const auto write_string = [&](const char* key, const std::string& value) {
        file << key << '=' << value << '\n';
    };
    const auto write_int = [&](const char* key, int value) {
        file << key << '=' << value << '\n';
    };
    const auto write_double = [&](const char* key, double value) {
        file << key << '=' << format_double(value) << '\n';
    };
    const auto write_bool = [&](const char* key, bool value) {
        file << key << '=' << format_bool(value) << '\n';
    };

    const RenderSettings& settings = config.settings;
    write_int("version", 1);
    write_string("backend", settings.backend);
    write_string("precision", settings.precision);
    write_string("palette", settings.palette);
    write_string("kernel", settings.kernel);
    write_int("width", settings.width);
    write_int("height", settings.height);
    write_int("max_iterations", settings.max_iterations);
    write_int("threads", settings.threads);
    write_int("device", settings.device);
    write_double("perturbation_threshold_ulps", settings.perturbation_threshold_ulps);
    write_bool("gpu_bla", settings.gpu_bla);
    write_bool("multi_reference", settings.multi_reference);
    write_double("center_x", settings.animation.center_x);
    write_double("center_y", settings.animation.center_y);
    write_string("center_x_text", settings.center_x_text);
    write_string("center_y_text", settings.center_y_text);
    write_double("animation_start_zoom", settings.animation.start_zoom);
    write_double("animation_end_zoom", settings.animation.end_zoom);
    write_string("animation_easing", zoom_easing_name(settings.animation.easing));
    write_double("animation_fps", config.fps);
    write_double("animation_duration", config.duration_seconds);
    // Also mirror the render resolution under the preview export keys so the
    // same file can be loaded by PreviewConfig without losing export size.
    write_int("export_width", settings.width);
    write_int("export_height", settings.height);
    write_string("export_video_output", config.output_file);
    write_string("export_codec", config.codec);
    write_int("export_quality", config.quality);
    write_string("frame_times_file", config.frame_times_file);
    write_bool("force_direct", config.force_direct);
    file.flush();
    if (!file) {
        file.close();
        std::remove(temporary_path.c_str());
        error = "could not write config: " + temporary_path;
        return false;
    }
    file.close();
    std::error_code remove_error;
    std::filesystem::remove(target, remove_error);
    std::error_code rename_error;
    std::filesystem::rename(temporary_path, target, rename_error);
    if (rename_error) {
        std::remove(temporary_path.c_str());
        error = "could not replace config " + path + ": " + rename_error.message();
        return false;
    }
    return true;
}

} // namespace mandelbrot
