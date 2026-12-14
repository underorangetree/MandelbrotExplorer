#pragma once
#include <optional>
#include <span>
#include <string>
#include "ExitStatus.h"
#include "ViewSequence.h"

struct RenderConfig {
    int width = 1920;
    int height = 1080;
    int max_iterations = 2000;
    double fps = 60.0;
    double duration_seconds = 10.0;
    std::string output_file = "mandelbrot.mp4";
    std::string frame_times_file; // optional CSV: frame,zoom,render_ms
    std::string kernel = "auto"; // auto, scalar, avx2, avx512, neon
    std::string precision = "float64"; // float64, float32
    std::string backend = "auto"; // auto, cpu, gpu, vulkan, cuda
    int device = -1;             // GPU device index; -1 = backend default
    int threads = 0;             // 0 = auto (hardware_concurrency)
    std::string codec = "mp4v";  // mp4v, h264, h265, vp9, av1, mjpg
    int quality = -1;            // 0..100, -1 = encoder default
    mandelbrot::ZoomAnimation animation; // defaults reproduce the original animation
    // Full-precision decimal center text. `animation.center_x/y` hold the
    // rounded double used by the direct kernels; the high-precision reference
    // orbit path preserves these strings.
    std::string center_x_text = mandelbrot::animation_center_x_text;
    std::string center_y_text = mandelbrot::animation_center_y_text;
    double perturbation_threshold_ulps = 4.0; // switch to perturbation below this ULP spacing
    bool force_direct = false; // disable HP/perturbation (timing/debug only)
    bool gpu_bla = false; // opt into GPU BLA instead of the CPU BLA kernels
};

// Parses command-line arguments into config.
// Returns std::nullopt when parsing succeeded and the program should continue.
// Returns an ExitStatus when the caller should terminate with that status:
// ExitStatus::Success after --help, otherwise an error code.
auto parse_command_line(std::span<char* const> args, RenderConfig& config) -> std::optional<ExitStatus>;
