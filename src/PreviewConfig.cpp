#include "PreviewConfig.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <system_error>
#include <utility>
#include <vector>
#include "MandelbrotLimits.h"
#include "TomlConfigHelpers.h"

namespace mandelbrot_preview {
namespace {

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
    if (!mandelbrot::validate_color_settings(settings.color, error)) {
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

auto write_text_atomic(const std::string& path, const std::string& text, std::string& error)
    -> bool {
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
    file << text;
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
        error = "could not replace preview config " + path + ": " +
                rename_error.message();
        return false;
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
        return appdata + "\\MandelbrotExplorer\\preview.toml";
    }
    if (const std::string profile = environment_value("USERPROFILE"); !profile.empty()) {
        return profile + "\\MandelbrotExplorer\\preview.toml";
    }
    return "preview.toml";
#elif defined(__APPLE__)
    if (const std::string home = environment_value("HOME"); !home.empty()) {
        return home + "/Library/Application Support/MandelbrotExplorer/preview.toml";
    }
    return "preview.toml";
#else
    if (const std::string xdg = environment_value("XDG_CONFIG_HOME"); !xdg.empty()) {
        return xdg + "/mandelbrot-explorer/preview.toml";
    }
    if (const std::string home = environment_value("HOME"); !home.empty()) {
        return home + "/.config/mandelbrot-explorer/preview.toml";
    }
    return "preview.toml";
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
    toml::table root;
    try {
        root = toml::parse_file(path);
    } catch (const toml::parse_error& parse_error) {
        error = "invalid TOML in preview config " + path + ": " +
                std::string(parse_error.what());
        return false;
    } catch (const std::exception& exception) {
        error = "could not read preview config " + path + ": " + exception.what();
        return false;
    }

    const toml::node* version_node = root.get("version");
    const toml::value<std::int64_t>* version =
        version_node != nullptr ? version_node->as_integer() : nullptr;
    if (version == nullptr || version->get() != 1) {
        error = "missing or unsupported preview config version (expected version = 1)";
        return false;
    }

    using namespace mandelbrot::toml_config;
    PreviewConfig loaded = config;
    RenderSettings& settings = loaded.settings;

    const toml::table* render = section(root, "render", "preview config", error);
    if (!error.empty()) {
        return false;
    }
    if (render != nullptr) {
        if (!read_string(*render, "backend", "render", settings.backend, error) ||
            !read_string(*render, "precision", "render", settings.precision, error) ||
            !read_string(*render, "kernel", "render", settings.kernel, error) ||
            !read_int(*render, "device", "render", settings.device, error) ||
            !read_int(*render, "max_iterations", "render", settings.max_iterations,
                      error) ||
            !read_int(*render, "threads", "render", settings.threads, error) ||
            !read_double(*render, "perturbation_threshold_ulps", "render",
                         settings.perturbation_threshold_ulps, error) ||
            !read_bool(*render, "gpu_bla", "render", settings.gpu_bla, error) ||
            !read_bool(*render, "multi_reference", "render", settings.multi_reference,
                       error)) {
            return false;
        }
    }

    const toml::table* animation = section(root, "animation", "preview config", error);
    if (!error.empty()) {
        return false;
    }
    if (animation != nullptr) {
        std::string easing = mandelbrot::zoom_easing_name(settings.animation.easing);
        if (!read_double(*animation, "center_x", "animation",
                         settings.animation.center_x, error) ||
            !read_double(*animation, "center_y", "animation",
                         settings.animation.center_y, error) ||
            !read_string(*animation, "center_x_text", "animation",
                         settings.center_x_text, error) ||
            !read_string(*animation, "center_y_text", "animation",
                         settings.center_y_text, error) ||
            !read_double(*animation, "start_zoom", "animation",
                         settings.animation.start_zoom, error) ||
            !read_double(*animation, "end_zoom", "animation",
                         settings.animation.end_zoom, error) ||
            !read_string(*animation, "easing", "animation", easing, error) ||
            !read_double(*animation, "fps", "animation", loaded.animation_fps, error) ||
            !read_double(*animation, "duration", "animation",
                         loaded.animation_duration, error)) {
            return false;
        }
        if (!mandelbrot::zoom_easing_from_name(easing, settings.animation.easing)) {
            error = "invalid animation easing in preview config: " + easing;
            return false;
        }
    }

    const toml::table* color = section(root, "color", "preview config", error);
    if (!error.empty()) {
        return false;
    }
    if (color != nullptr && !read_color_settings(*color, settings.color, error)) {
        return false;
    }

    const toml::table* export_table = section(root, "export", "preview config", error);
    if (!error.empty()) {
        return false;
    }
    if (export_table != nullptr) {
        if (!read_int(*export_table, "width", "export", loaded.export_settings.width,
                      error) ||
            !read_int(*export_table, "height", "export", loaded.export_settings.height,
                      error) ||
            !read_string(*export_table, "video_output", "export",
                         loaded.export_settings.video_output, error) ||
            !read_string(*export_table, "frame_output", "export",
                         loaded.export_settings.frame_output, error) ||
            !read_string(*export_table, "codec", "export",
                         loaded.export_settings.codec, error) ||
            !read_int(*export_table, "quality", "export",
                      loaded.export_settings.quality, error)) {
            return false;
        }
    }

    const toml::table* preview = section(root, "preview", "preview config", error);
    if (!error.empty()) {
        return false;
    }
    if (preview != nullptr) {
        if (!read_int(*preview, "width", "preview", settings.width, error) ||
            !read_int(*preview, "height", "preview", settings.height, error) ||
            !read_double(*preview, "current_zoom", "preview", loaded.zoom, error) ||
            !read_bool(*preview, "show_sidebar", "preview", loaded.show_sidebar, error) ||
            !read_double(*preview, "sidebar_width", "preview", loaded.sidebar_width,
                         error) ||
            !read_string(*preview, "language", "preview", loaded.language, error)) {
            return false;
        }
    }

    const toml::node* bookmarks_node = root.get("bookmarks");
    if (bookmarks_node != nullptr) {
        const toml::array* bookmarks = bookmarks_node->as_array();
        if (bookmarks == nullptr) {
            error = "invalid bookmarks array in preview config";
            return false;
        }
        if (bookmarks->size() > 1000) {
            error = "too many bookmarks in preview config";
            return false;
        }
        loaded.bookmarks.clear();
        loaded.bookmarks.reserve(bookmarks->size());
        for (const toml::node& entry : *bookmarks) {
            const toml::table* bookmark_table = entry.as_table();
            if (bookmark_table == nullptr) {
                error = "each bookmark must be a TOML table";
                return false;
            }
            PreviewBookmark bookmark;
            if (!read_string(*bookmark_table, "name", "bookmark", bookmark.name, error) ||
                !read_double(*bookmark_table, "zoom", "bookmark", bookmark.zoom, error) ||
                !read_double(*bookmark_table, "center_x", "bookmark", bookmark.center_x,
                             error) ||
                !read_double(*bookmark_table, "center_y", "bookmark", bookmark.center_y,
                             error) ||
                !read_string(*bookmark_table, "center_x_text", "bookmark",
                             bookmark.center_x_text, error) ||
                !read_string(*bookmark_table, "center_y_text", "bookmark",
                             bookmark.center_y_text, error)) {
                return false;
            }
            if (bookmark.name.empty()) {
                error = "missing bookmark name in preview config";
                return false;
            }
            if (bookmark.center_x_text.empty()) {
                bookmark.center_x_text = format_double(bookmark.center_x);
            }
            if (bookmark.center_y_text.empty()) {
                bookmark.center_y_text = format_double(bookmark.center_y);
            }
            loaded.bookmarks.push_back(std::move(bookmark));
        }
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
    using namespace mandelbrot::toml_config;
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
    root.insert_or_assign("render", std::move(render));

    toml::table animation;
    animation.insert_or_assign("center_x", settings.animation.center_x);
    animation.insert_or_assign("center_y", settings.animation.center_y);
    animation.insert_or_assign("center_x_text", settings.center_x_text);
    animation.insert_or_assign("center_y_text", settings.center_y_text);
    animation.insert_or_assign("start_zoom", settings.animation.start_zoom);
    animation.insert_or_assign("end_zoom", settings.animation.end_zoom);
    animation.insert_or_assign("easing",
                               mandelbrot::zoom_easing_name(settings.animation.easing));
    animation.insert_or_assign("fps", config.animation_fps);
    animation.insert_or_assign("duration", config.animation_duration);
    root.insert_or_assign("animation", std::move(animation));

    root.insert_or_assign("color", make_color_table(settings.color));

    toml::table export_table;
    export_table.insert_or_assign("width", config.export_settings.width);
    export_table.insert_or_assign("height", config.export_settings.height);
    export_table.insert_or_assign("video_output", config.export_settings.video_output);
    export_table.insert_or_assign("frame_output", config.export_settings.frame_output);
    export_table.insert_or_assign("codec", config.export_settings.codec);
    export_table.insert_or_assign("quality", config.export_settings.quality);
    root.insert_or_assign("export", std::move(export_table));

    toml::table preview;
    preview.insert_or_assign("width", settings.width);
    preview.insert_or_assign("height", settings.height);
    preview.insert_or_assign("current_zoom", config.zoom);
    preview.insert_or_assign("show_sidebar", config.show_sidebar);
    preview.insert_or_assign("sidebar_width", config.sidebar_width);
    preview.insert_or_assign("language", config.language);
    root.insert_or_assign("preview", std::move(preview));

    toml::array bookmarks;
    for (const PreviewBookmark& bookmark : config.bookmarks) {
        toml::table entry;
        entry.insert_or_assign("name", bookmark.name);
        entry.insert_or_assign("zoom", bookmark.zoom);
        entry.insert_or_assign("center_x", bookmark.center_x);
        entry.insert_or_assign("center_y", bookmark.center_y);
        entry.insert_or_assign("center_x_text", bookmark.center_x_text);
        entry.insert_or_assign("center_y_text", bookmark.center_y_text);
        bookmarks.push_back(std::move(entry));
    }
    root.insert_or_assign("bookmarks", std::move(bookmarks));

    return write_text_atomic(path, render_to_string(root), error);
}

} // namespace mandelbrot_preview
