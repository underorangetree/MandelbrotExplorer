#pragma once
#include <string>
#include "ViewSequence.h"

// Shared render configuration used by the CLI, the preview window and the
// library examples. Video-only CLI fields live in RenderConfig (which derives
// from this struct) so the headless core and preview share one source of truth.
struct RenderSettings {
    int width = 1920;
    int height = 1080;
    int max_iterations = 2000;
    int threads = 0;             // 0 = auto (hardware_concurrency)
    std::string kernel = "auto"; // auto, scalar, avx2, avx512, neon
    std::string precision = "float64"; // float64, float32, double-single
    std::string backend = "auto"; // auto, cpu, gpu, vulkan, cuda
    int device = -1;              // GPU device index; -1 = backend default
    mandelbrot::ZoomAnimation animation;
    // Full-precision decimal center text. `animation.center_x/y` hold the
    // rounded double used by the direct kernels; the high-precision reference
    // orbit path preserves these strings.
    std::string center_x_text = mandelbrot::animation_center_x_text;
    std::string center_y_text = mandelbrot::animation_center_y_text;
    double perturbation_threshold_ulps = 4.0;
    bool gpu_bla = false;       // force GPU BLA; default auto policy
    std::string palette = "blackbody"; // blackbody, grayscale, classic
    bool multi_reference = true;
};
