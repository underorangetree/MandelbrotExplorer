#pragma once
#include <string>
#include "RenderSettings.h"

namespace mandelbrot {

// Unified render-job configuration shared by the CLI and the preview GUI.
// The TOML file uses sections [render], [animation], [color] and [export]
// (version = 1); a preview config is the same schema with additional
// [preview] and [[bookmarks]] sections. CLI export/import writes/reads this
// render-job subset, and loading accepts a preview config too.
struct RenderJobConfig {
    RenderSettings settings;
    double fps = 60.0;
    double duration_seconds = 10.0;
    std::string output_file = "mandelbrot.mp4";
    std::string frame_times_file; // optional CLI CSV, empty by default
    std::string codec = "mp4v";
    int quality = -1; // -1 = encoder default, 0..100 = explicit quality
    bool force_direct = false;
};

// Validates dimensions, iterations, backend/precision/kernel/palette names,
// coordinates, animation ranges, easing and perturbation settings.
[[nodiscard]] auto validate_render_settings(const RenderSettings& settings,
                                            std::string& error) -> bool;

// Validates both the shared render settings and the CLI video fields.
[[nodiscard]] auto validate_render_job_config(const RenderJobConfig& config,
                                              std::string& error) -> bool;

// Loads a unified config file (or a preview config's superset). Returns false
// with `error` set when the file is missing or any value is invalid; `config`
// is left untouched on failure.
[[nodiscard]] auto load_render_job_config(const std::string& path,
                                          RenderJobConfig& config,
                                          std::string& error) -> bool;

// Writes the unified config atomically through a temporary sibling file.
// Returns false with `error` set on validation or I/O failure.
auto save_render_job_config(const std::string& path, const RenderJobConfig& config,
                            std::string& error) -> bool;

} // namespace mandelbrot
