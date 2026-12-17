#include "PreviewConfig.h"
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstddef>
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

namespace mandelbrot_preview {
namespace {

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
    // libc++ (notably the Apple Clang toolchain used by macOS CI), so parse
    // through strtod while still requiring the whole trimmed value to match.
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

auto environment_value(const char* name) -> std::string {
#ifdef _MSC_VER
    char* buffer = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&buffer, &size, name) == 0 && buffer != nullptr) {
        std::string value(buffer);
        std::free(buffer);
        return value;
    }
    return {};
#else
    const char* value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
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

auto validate_config(const PreviewConfig& config, std::string& error) -> bool {
    const RenderSettings& settings = config.settings;
    if (!is_one_of(settings.backend, {"auto", "cpu", "gpu", "vulkan", "cuda"})) {
        error = "invalid backend in preview config: " + settings.backend;
        return false;
    }
    if (!is_one_of(settings.precision, {"float64", "float32", "double-single"})) {
        error = "invalid precision in preview config: " + settings.precision;
        return false;
    }
    if (!is_one_of(settings.palette, {"blackbody", "grayscale", "classic"})) {
        error = "invalid palette in preview config: " + settings.palette;
        return false;
    }
    if (!is_one_of(settings.kernel, {"auto", "scalar", "avx2", "avx512", "neon"})) {
        error = "invalid kernel in preview config: " + settings.kernel;
        return false;
    }
    if (settings.width <= 0 || settings.height <= 0 ||
        settings.max_iterations <= 0 || settings.threads < 0) {
        error = "invalid render dimensions, iterations or thread count in preview config";
        return false;
    }
    if (!(settings.animation.start_zoom > 0.0) ||
        !(settings.animation.end_zoom >= 0.0) ||
        !std::isfinite(settings.perturbation_threshold_ulps) ||
        settings.perturbation_threshold_ulps <= 0.0) {
        error = "invalid animation or perturbation values in preview config";
        return false;
    }
    if (!(config.zoom > 0.0) || !(config.animation_duration > 0.0) ||
        !(config.animation_fps > 0.0)) {
        error = "invalid view or animation timing in preview config";
        return false;
    }
    if (!is_one_of(config.language, {"auto", "en", "zh"})) {
        error = "invalid language in preview config: " + config.language;
        return false;
    }
    if (!(config.sidebar_width > 0.0) || !std::isfinite(config.sidebar_width)) {
        error = "invalid sidebar width in preview config";
        return false;
    }
    if (config.export_settings.quality < -1 || config.export_settings.quality > 100) {
        error = "invalid export quality in preview config";
        return false;
    }
    if (config.export_settings.width < mandelbrot::min_dimension ||
        config.export_settings.height < mandelbrot::min_dimension ||
        config.export_settings.width > mandelbrot::max_dimension ||
        config.export_settings.height > mandelbrot::max_dimension) {
        error = "invalid export resolution in preview config";
        return false;
    }
    if (!is_one_of(config.export_settings.codec,
                   {"mp4v", "h264", "h265", "vp9", "av1", "mjpg"})) {
        error = "invalid export codec in preview config: " +
                config.export_settings.codec;
        return false;
    }
    if (config.bookmarks.size() > 1000) {
        error = "too many bookmarks in preview config";
        return false;
    }
    for (const PreviewBookmark& bookmark : config.bookmarks) {
        if (bookmark.name.empty() || !(bookmark.zoom > 0.0) ||
            !std::isfinite(bookmark.center_x) || !std::isfinite(bookmark.center_y)) {
            error = "invalid bookmark in preview config";
            return false;
        }
    }
    return true;
}

} // namespace

auto default_preview_config_path() -> std::string {
    if (const std::string override_path = environment_value("MB_PREVIEW_CONFIG");
        !override_path.empty()) {
        return override_path;
    }
#ifdef _WIN32
    if (const std::string appdata = environment_value("APPDATA"); !appdata.empty()) {
        return appdata + "\\MandelbrotExplorer\\preview.ini";
    }
    if (const std::string profile = environment_value("USERPROFILE"); !profile.empty()) {
        return profile + "\\MandelbrotExplorer\\preview.ini";
    }
    return "preview.ini";
#elif defined(__APPLE__)
    if (const std::string home = environment_value("HOME"); !home.empty()) {
        return home + "/Library/Application Support/MandelbrotExplorer/preview.ini";
    }
    return "preview.ini";
#else
    if (const std::string xdg = environment_value("XDG_CONFIG_HOME"); !xdg.empty()) {
        return xdg + "/mandelbrot-explorer/preview.ini";
    }
    if (const std::string home = environment_value("HOME"); !home.empty()) {
        return home + "/.config/mandelbrot-explorer/preview.ini";
    }
    return "preview.ini";
#endif
}

auto preview_config_to_render_job(const PreviewConfig& config)
    -> mandelbrot::RenderJobConfig {
    mandelbrot::RenderJobConfig job;
    job.settings = config.settings;
    job.settings.width = config.export_settings.width;
    job.settings.height = config.export_settings.height;
    job.fps = config.animation_fps;
    job.duration_seconds = config.animation_duration;
    job.output_file = config.export_settings.video_output;
    job.codec = config.export_settings.codec;
    job.quality = config.export_settings.quality;
    return job;
}

void apply_render_job_to_preview_config(const mandelbrot::RenderJobConfig& job,
                                        PreviewConfig& config) {
    const int viewport_width = config.settings.width;
    const int viewport_height = config.settings.height;
    config.settings = job.settings;
    // The preview always renders at the window size; keep the current viewport
    // dimensions and use the job resolution for image/video exports.
    config.settings.width = viewport_width;
    config.settings.height = viewport_height;
    config.animation_fps = job.fps;
    config.animation_duration = job.duration_seconds;
    config.export_settings.width = job.settings.width;
    config.export_settings.height = job.settings.height;
    config.export_settings.video_output = job.output_file;
    config.export_settings.codec = job.codec;
    if (config.export_settings.codec == "avc1") {
        config.export_settings.codec = "h264";
    } else if (config.export_settings.codec == "hevc") {
        config.export_settings.codec = "h265";
    }
    config.export_settings.quality = job.quality;
    config.zoom = job.settings.animation.start_zoom;
}

auto builtin_preview_presets() -> std::vector<PreviewBookmark> {
    return {
        {"Seahorse Valley", 1.0, mandelbrot::animation_center_x,
         mandelbrot::animation_center_y, mandelbrot::animation_center_x_text,
         mandelbrot::animation_center_y_text},
        {"Seahorse Valley 1e6", 1e6, mandelbrot::animation_center_x,
         mandelbrot::animation_center_y, mandelbrot::animation_center_x_text,
         mandelbrot::animation_center_y_text},
        {"Seahorse Valley 1e12", 1e12, mandelbrot::animation_center_x,
         mandelbrot::animation_center_y, mandelbrot::animation_center_x_text,
         mandelbrot::animation_center_y_text},
        {"Misiurewicz 1e35", 1e35, -1.54368901269207636157085597180174798652520329765098,
         -0.0,
         "-1.543689012692076361570855971801747986525203297650983935240804037831168673927973866485157914576059125",
         "0"},
        {"Elephant Valley", 200.0, 0.281717, 0.577135, "0.281717", "0.577135"},
        {"Triple Spiral", 500.0, -0.088, 0.654, "-0.088", "0.654"},
        {"Scepter Valley", 20.0, -1.36, 0.0, "-1.36", "0"},
    };
}

auto load_preview_config(const std::string& path, PreviewConfig& config,
                         std::string& error) -> bool {
    error.clear();
    std::error_code exists_error;
    if (!std::filesystem::exists(path, exists_error)) {
        if (exists_error) {
            error = "could not inspect preview config " + path + ": " +
                    exists_error.message();
            return false;
        }
        return true;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "could not open preview config: " + path;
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
            error = "invalid preview config line " + std::to_string(line_number);
            return false;
        }
        const std::string key(trim(trimmed.substr(0, separator)));
        const std::string value(trim(trimmed.substr(separator + 1)));
        if (key.empty()) {
            error = "empty key in preview config line " + std::to_string(line_number);
            return false;
        }
        values[key] = value;
    }
    if (!file.eof() && file.fail()) {
        error = "could not read preview config: " + path;
        return false;
    }

    const auto version_it = values.find("version");
    int version = 0;
    if (version_it == values.end() || !parse_int(version_it->second, version) ||
        version != 1) {
        error = "missing or unsupported preview config version";
        return false;
    }

    PreviewConfig loaded = config;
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
        !read_double("current_zoom", loaded.zoom) ||
        !read_double("animation_duration", loaded.animation_duration) ||
        !read_double("animation_fps", loaded.animation_fps) ||
        !read_bool("show_sidebar", loaded.show_sidebar)) {
        return false;
    }
    // Older configs used show_hud for the former top-left HUD toggle; keep
    // reading it as the sidebar visibility flag.
    if (values.find("show_sidebar") == values.end() &&
        !read_bool("show_hud", loaded.show_sidebar)) {
        return false;
    }
    std::string animation_easing =
        mandelbrot::zoom_easing_name(settings.animation.easing);
    read_string("animation_easing", animation_easing);
    if (!mandelbrot::zoom_easing_from_name(animation_easing, settings.animation.easing)) {
        error = "invalid animation easing in preview config: " + animation_easing;
        return false;
    }
    read_string("language", loaded.language);
    if (!read_double("sidebar_width", loaded.sidebar_width)) {
        return false;
    }
    read_string("export_video_output", loaded.export_settings.video_output);
    read_string("export_frame_output", loaded.export_settings.frame_output);
    read_string("export_codec", loaded.export_settings.codec);
    if (!read_int("export_quality", loaded.export_settings.quality) ||
        !read_int("export_width", loaded.export_settings.width) ||
        !read_int("export_height", loaded.export_settings.height)) {
        return false;
    }

    int bookmark_count = static_cast<int>(loaded.bookmarks.size());
    if (!read_int("bookmark_count", bookmark_count)) {
        return false;
    }
    if (bookmark_count < 0 || bookmark_count > 1000) {
        error = "invalid bookmark count in preview config";
        return false;
    }
    loaded.bookmarks.clear();
    loaded.bookmarks.reserve(static_cast<std::size_t>(bookmark_count));
    for (int index = 0; index < bookmark_count; ++index) {
        const std::string prefix = "bookmark_" + std::to_string(index) + "_";
        PreviewBookmark bookmark;
        const auto name_it = values.find(prefix + "name");
        if (name_it == values.end() || name_it->second.empty()) {
            error = "missing bookmark name for bookmark " + std::to_string(index);
            return false;
        }
        bookmark.name = name_it->second;
        if (!read_double((prefix + "zoom").c_str(), bookmark.zoom) ||
            !read_double((prefix + "center_x").c_str(), bookmark.center_x) ||
            !read_double((prefix + "center_y").c_str(), bookmark.center_y)) {
            return false;
        }
        if (const auto x_text_it = values.find(prefix + "center_x_text");
            x_text_it != values.end()) {
            bookmark.center_x_text = x_text_it->second;
        }
        if (const auto y_text_it = values.find(prefix + "center_y_text");
            y_text_it != values.end()) {
            bookmark.center_y_text = y_text_it->second;
        }
        if (bookmark.center_x_text.empty()) {
            bookmark.center_x_text = format_double(bookmark.center_x);
        }
        if (bookmark.center_y_text.empty()) {
            bookmark.center_y_text = format_double(bookmark.center_y);
        }
        loaded.bookmarks.push_back(std::move(bookmark));
    }

    if (!validate_config(loaded, error)) {
        return false;
    }
    config = std::move(loaded);
    return true;
}

auto save_preview_config(const std::string& path, const PreviewConfig& config,
                         std::string& error) -> bool {
    error.clear();
    if (path.empty()) {
        error = "preview config path must not be empty";
        return false;
    }
    if (!validate_config(config, error)) {
        return false;
    }
    const std::filesystem::path target(path);
    if (target.has_parent_path()) {
        std::error_code directory_error;
        std::filesystem::create_directories(target.parent_path(), directory_error);
        if (directory_error) {
            error = "could not create preview config directory " +
                    target.parent_path().string() + ": " + directory_error.message();
            return false;
        }
    }
    const std::string temporary_path = path + ".tmp";
    std::ofstream file(temporary_path, std::ios::binary | std::ios::trunc);
    if (!file) {
        error = "could not open preview config for write: " + temporary_path;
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
    write_string("animation_easing", mandelbrot::zoom_easing_name(settings.animation.easing));
    write_double("current_zoom", config.zoom);
    write_double("animation_duration", config.animation_duration);
    write_double("animation_fps", config.animation_fps);
    write_bool("show_sidebar", config.show_sidebar);
    write_double("sidebar_width", config.sidebar_width);
    write_string("language", config.language);
    write_string("export_video_output", config.export_settings.video_output);
    write_string("export_frame_output", config.export_settings.frame_output);
    write_string("export_codec", config.export_settings.codec);
    write_int("export_quality", config.export_settings.quality);
    write_int("export_width", config.export_settings.width);
    write_int("export_height", config.export_settings.height);
    write_int("bookmark_count", static_cast<int>(config.bookmarks.size()));
    for (std::size_t index = 0; index < config.bookmarks.size(); ++index) {
        const PreviewBookmark& bookmark = config.bookmarks[index];
        const std::string prefix = "bookmark_" + std::to_string(index) + "_";
        write_string((prefix + "name").c_str(), bookmark.name);
        write_double((prefix + "zoom").c_str(), bookmark.zoom);
        write_double((prefix + "center_x").c_str(), bookmark.center_x);
        write_double((prefix + "center_y").c_str(), bookmark.center_y);
        write_string((prefix + "center_x_text").c_str(), bookmark.center_x_text);
        write_string((prefix + "center_y_text").c_str(), bookmark.center_y_text);
    }
    file.flush();
    if (!file) {
        file.close();
        std::remove(temporary_path.c_str());
        error = "could not write preview config: " + temporary_path;
        return false;
    }
    file.close();
    std::error_code remove_error;
    std::filesystem::remove(target, remove_error);
    std::error_code rename_error;
    std::filesystem::rename(temporary_path, target, rename_error);
    if (rename_error) {
        std::remove(temporary_path.c_str());
        error = "could not replace preview config " + path + ": " + rename_error.message();
        return false;
    }
    return true;
}

} // namespace mandelbrot_preview
