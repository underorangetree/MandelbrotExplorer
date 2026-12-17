#include "ConfigFile.h"
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>
#include "MandelbrotLimits.h"
#include "TomlConfigHelpers.h"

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

auto format_double(double value) -> std::string {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.17g", value);
    return buffer;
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

auto write_text_atomic(const std::string& path, const std::string& text, std::string& error)
    -> bool {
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
    file << text;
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
    if (!validate_color_settings(settings.color, error)) {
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
            error = "default end zoom overflows in config; set animation.end_zoom explicitly";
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
    if (!is_one_of(config.codec, {"mp4v", "h264", "avc1", "h265", "hevc", "vp9",
                                  "av1", "mjpg"})) {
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
    std::error_code exists_error;
    if (!std::filesystem::exists(path, exists_error)) {
        if (exists_error) {
            error = "could not inspect config " + path + ": " + exists_error.message();
        } else {
            error = "could not open config file: " + path;
        }
        return false;
    }
    toml::table root;
    try {
        root = toml::parse_file(path);
    } catch (const toml::parse_error& parse_error) {
        error = "invalid TOML in " + path + ": " + std::string(parse_error.what());
        return false;
    } catch (const std::exception& exception) {
        error = "could not read config " + path + ": " + exception.what();
        return false;
    }

    const toml::node* version_node = root.get("version");
    const toml::value<std::int64_t>* version =
        version_node != nullptr ? version_node->as_integer() : nullptr;
    if (version == nullptr || version->get() != 1) {
        error = "missing or unsupported config version (expected version = 1)";
        return false;
    }

    using namespace toml_config;
    RenderJobConfig loaded;
    const toml::table* render = section(root, "render", "config", error);
    if (!error.empty()) {
        return false;
    }
    if (render != nullptr) {
        if (!read_string(*render, "backend", "render", loaded.settings.backend, error) ||
            !read_string(*render, "precision", "render", loaded.settings.precision, error) ||
            !read_string(*render, "kernel", "render", loaded.settings.kernel, error) ||
            !read_int(*render, "device", "render", loaded.settings.device, error) ||
            !read_int(*render, "max_iterations", "render",
                      loaded.settings.max_iterations, error) ||
            !read_int(*render, "threads", "render", loaded.settings.threads, error) ||
            !read_double(*render, "perturbation_threshold_ulps", "render",
                         loaded.settings.perturbation_threshold_ulps, error) ||
            !read_bool(*render, "gpu_bla", "render", loaded.settings.gpu_bla, error) ||
            !read_bool(*render, "multi_reference", "render",
                       loaded.settings.multi_reference, error) ||
            !read_bool(*render, "force_direct", "render", loaded.force_direct, error)) {
            return false;
        }
    }
    const toml::table* animation = section(root, "animation", "config", error);
    if (!error.empty()) {
        return false;
    }
    if (animation != nullptr) {
        std::string easing = zoom_easing_name(loaded.settings.animation.easing);
        if (!read_double(*animation, "center_x", "animation",
                         loaded.settings.animation.center_x, error) ||
            !read_double(*animation, "center_y", "animation",
                         loaded.settings.animation.center_y, error) ||
            !read_string(*animation, "center_x_text", "animation",
                         loaded.settings.center_x_text, error) ||
            !read_string(*animation, "center_y_text", "animation",
                         loaded.settings.center_y_text, error) ||
            !read_double(*animation, "start_zoom", "animation",
                         loaded.settings.animation.start_zoom, error) ||
            !read_double(*animation, "end_zoom", "animation",
                         loaded.settings.animation.end_zoom, error) ||
            !read_string(*animation, "easing", "animation", easing, error) ||
            !read_double(*animation, "fps", "animation", loaded.fps, error) ||
            !read_double(*animation, "duration", "animation",
                         loaded.duration_seconds, error)) {
            return false;
        }
        if (!zoom_easing_from_name(easing, loaded.settings.animation.easing)) {
            error = "invalid animation easing in config: " + easing;
            return false;
        }
    }
    if (loaded.settings.center_x_text.empty()) {
        loaded.settings.center_x_text = format_double(loaded.settings.animation.center_x);
    }
    if (loaded.settings.center_y_text.empty()) {
        loaded.settings.center_y_text = format_double(loaded.settings.animation.center_y);
    }
    const toml::table* color = section(root, "color", "config", error);
    if (!error.empty()) {
        return false;
    }
    if (color != nullptr && !read_color_settings(*color, loaded.settings.color, error)) {
        return false;
    }
    const toml::table* export_table = section(root, "export", "config", error);
    if (!error.empty()) {
        return false;
    }
    if (export_table != nullptr) {
        if (!read_int(*export_table, "width", "export", loaded.settings.width, error) ||
            !read_int(*export_table, "height", "export", loaded.settings.height, error) ||
            !read_string(*export_table, "video_output", "export",
                         loaded.output_file, error) ||
            !read_string(*export_table, "codec", "export", loaded.codec, error) ||
            !read_int(*export_table, "quality", "export", loaded.quality, error) ||
            !read_string(*export_table, "frame_times_file", "export",
                         loaded.frame_times_file, error)) {
            return false;
        }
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
    using namespace toml_config;
    const RenderSettings& settings = config.settings;
    toml::table root;
    root.insert_or_assign("version", 1);

    toml::table render;
    render.insert_or_assign("backend", settings.backend);
    render.insert_or_assign("precision", settings.precision);
    render.insert_or_assign("kernel", settings.kernel);
    render.insert_or_assign("device", settings.device);
    render.insert_or_assign("max_iterations", settings.max_iterations);
    render.insert_or_assign("threads", settings.threads);
    render.insert_or_assign("perturbation_threshold_ulps",
                            settings.perturbation_threshold_ulps);
    render.insert_or_assign("gpu_bla", settings.gpu_bla);
    render.insert_or_assign("multi_reference", settings.multi_reference);
    render.insert_or_assign("force_direct", config.force_direct);
    root.insert_or_assign("render", std::move(render));

    toml::table animation;
    animation.insert_or_assign("center_x", settings.animation.center_x);
    animation.insert_or_assign("center_y", settings.animation.center_y);
    animation.insert_or_assign("center_x_text", settings.center_x_text);
    animation.insert_or_assign("center_y_text", settings.center_y_text);
    animation.insert_or_assign("start_zoom", settings.animation.start_zoom);
    animation.insert_or_assign("end_zoom", settings.animation.end_zoom);
    animation.insert_or_assign("easing", zoom_easing_name(settings.animation.easing));
    animation.insert_or_assign("fps", config.fps);
    animation.insert_or_assign("duration", config.duration_seconds);
    root.insert_or_assign("animation", std::move(animation));

    root.insert_or_assign("color", make_color_table(settings.color));

    toml::table export_table;
    export_table.insert_or_assign("width", settings.width);
    export_table.insert_or_assign("height", settings.height);
    export_table.insert_or_assign("video_output", config.output_file);
    export_table.insert_or_assign("codec", config.codec);
    export_table.insert_or_assign("quality", config.quality);
    export_table.insert_or_assign("frame_times_file", config.frame_times_file);
    root.insert_or_assign("export", std::move(export_table));

    return write_text_atomic(path, render_to_string(root), error);
}

} // namespace mandelbrot
