#pragma once
#include <optional>
#include <span>
#include <string>
#include "ConfigFile.h"
#include "ExitStatus.h"
#include "RenderSettings.h"
#include "ViewSequence.h"

struct RenderConfig : RenderSettings {
    double fps = 60.0;
    double duration_seconds = 10.0;
    std::string output_file = "mandelbrot.mp4";
    std::string frame_times_file; // optional CSV: frame,zoom,render_ms
    std::string codec = "mp4v";  // mp4v, h264, h265, vp9, av1, mjpg
    int quality = -1;            // 0..100, -1 = encoder default
    bool force_direct = false; // disable HP/perturbation (timing/debug only)
    std::string export_config_file; // --export-config: write config and exit
};

// Converts between the CLI config and the unified config-file structure.
[[nodiscard]] auto render_job_from_render_config(const RenderConfig& config)
    -> mandelbrot::RenderJobConfig;
void apply_render_job_to_render_config(const mandelbrot::RenderJobConfig& job,
                                       RenderConfig& config);

// Parses command-line arguments into config.
// A --config file is loaded first; explicit command-line options override it.
// Returns std::nullopt when parsing succeeded and the program should continue.
// Returns an ExitStatus when the caller should terminate with that status:
// ExitStatus::Success after --help, otherwise an error code.
auto parse_command_line(std::span<char* const> args, RenderConfig& config) -> std::optional<ExitStatus>;
