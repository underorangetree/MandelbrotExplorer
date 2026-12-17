#pragma once
#include <string>
#include <vector>
#include "ConfigFile.h"
#include "RenderSettings.h"

namespace mandelbrot_preview {

// A saved view (center + zoom) used for built-in presets and user bookmarks.
struct PreviewBookmark {
    std::string name;
    double zoom = 1.0;
    double center_x = mandelbrot::animation_center_x;
    double center_y = mandelbrot::animation_center_y;
    std::string center_x_text = mandelbrot::animation_center_x_text;
    std::string center_y_text = mandelbrot::animation_center_y_text;
};

struct PreviewExportSettings {
    std::string video_output = "mandelbrot_preview.mp4";
    std::string frame_output = "mandelbrot_preview.png";
    std::string codec = "mp4v";
    int quality = -1; // -1 = encoder default, 0..100 = explicit encoder quality
    int width = 1920;
    int height = 1080;
};

// Persistent preview session state: last render/animation settings, current
// view, export options, HUD visibility and user bookmarks.
struct PreviewConfig {
    RenderSettings settings;
    double zoom = mandelbrot::animation_start_zoom;
    double animation_duration = 10.0;
    double animation_fps = 60.0;
    bool show_sidebar = true;
    // Sidebar width in ImGui logical pixels (adjusted by dragging its edge).
    double sidebar_width = 360.0;
    // UI language: "auto" (follow the system locale), "en" or "zh".
    std::string language = "auto";
    PreviewExportSettings export_settings;
    std::vector<PreviewBookmark> bookmarks;
};

// Converts the preview's current render/animation/export settings to the
// unified config shared with the CLI. The preview viewport width/height are
// replaced by the export resolution; preview-only fields (sidebar, language,
// bookmarks, frame output) are not part of the unified render-job config.
[[nodiscard]] auto preview_config_to_render_job(const PreviewConfig& config)
    -> mandelbrot::RenderJobConfig;

// Applies the unified render-job fields to a preview config while preserving
// preview-only state (viewport size, sidebar, language, bookmarks and frame
// output). The current view is reset to the animation's start zoom.
void apply_render_job_to_preview_config(const mandelbrot::RenderJobConfig& job,
                                        PreviewConfig& config);

// Platform default config path, overridable with MB_PREVIEW_CONFIG. The
// directory is created on the first save.
[[nodiscard]] auto default_preview_config_path() -> std::string;

// Built-in famous Mandelbrot coordinates for the preview presets menu.
[[nodiscard]] auto builtin_preview_presets() -> std::vector<PreviewBookmark>;

// Loads a saved config. A missing file is not an error and leaves `config`
// untouched; malformed files return false with `error` set.
[[nodiscard]] auto load_preview_config(const std::string& path, PreviewConfig& config,
                                       std::string& error) -> bool;

// Saves atomically through a temporary sibling file. Returns false with
// `error` set if the file or its parent directory cannot be written.
auto save_preview_config(const std::string& path, const PreviewConfig& config,
                         std::string& error) -> bool;

} // namespace mandelbrot_preview
