#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <opencv2/core.hpp>
#include "Mandelbrot.h"
#include "MandelbrotOpenCV.h"
#include "ViewSequence.h"
#ifdef MANDELBROT_EXPLORER_WITH_GPU
#include "VulkanBackend.h"
#endif
#ifdef MANDELBROT_EXPLORER_WITH_CUDA
#include "CudaBackend.h"
#endif

namespace {

#if defined(MANDELBROT_EXPLORER_WITH_GPU) || defined(MANDELBROT_EXPLORER_WITH_CUDA)
std::unique_ptr<RenderBackend> gpu_backend;
#endif

struct Measurement {
    double seconds_per_frame;
    unsigned long long checksum;
};

void apply_kernel_from_env(Mandelbrot& mandelbrot) {
    if (const char* const kernel = std::getenv("MB_KERNEL")) {
        if (!mandelbrot.set_kernel(kernel)) {
            std::fprintf(stderr, "Unknown kernel: %s\n", kernel);
            std::exit(1);
        }
    }
}

void apply_precision_from_env(Mandelbrot& mandelbrot) {
    const char* const precision = std::getenv("MB_PRECISION");
    if (precision == nullptr || std::strcmp(precision, "float64") == 0 || std::strcmp(precision, "double") == 0) {
        return;
    }
    if (std::strcmp(precision, "float32") == 0 || std::strcmp(precision, "single") == 0) {
        mandelbrot.set_precision(Mandelbrot::Precision::Float32);
        return;
    }
    std::fprintf(stderr, "Unknown precision: %s\n", precision);
    std::exit(1);
}

void apply_backend_from_env(Mandelbrot& mandelbrot) {
    const char* const backend_name = std::getenv("MB_BACKEND");
    if (backend_name == nullptr || std::strcmp(backend_name, "cpu") == 0) {
        return;
    }
#if defined(MANDELBROT_EXPLORER_WITH_GPU) || defined(MANDELBROT_EXPLORER_WITH_CUDA)
    if (!gpu_backend) {
        std::string error;
#ifdef MANDELBROT_EXPLORER_WITH_CUDA
        if (std::strcmp(backend_name, "cuda") == 0 || std::strcmp(backend_name, "gpu") == 0 ||
            std::strcmp(backend_name, "auto") == 0) {
            gpu_backend = CudaBackend::create_with_error(-1, error);
        }
#endif
#ifdef MANDELBROT_EXPLORER_WITH_GPU
        if (!gpu_backend && (std::strcmp(backend_name, "vulkan") == 0 ||
                             std::strcmp(backend_name, "gpu") == 0 ||
                             std::strcmp(backend_name, "auto") == 0)) {
            gpu_backend = VulkanBackend::create_with_error(-1, error);
        }
#endif
        if (!gpu_backend) {
            std::fprintf(stderr, "Could not initialize the %s backend: %s\n", backend_name, error.c_str());
            std::exit(1);
        }
        std::fprintf(stderr, "GPU: %s (%s, fp64 %s)\n", gpu_backend->device_name(), gpu_backend->name(),
                     gpu_backend->supports_fp64() ? "supported" : "unsupported");
    }
    const char* const precision = std::getenv("MB_PRECISION");
    const bool want_fp64 = precision == nullptr || std::strcmp(precision, "float64") == 0 ||
                           std::strcmp(precision, "double") == 0;
    if (want_fp64 && !gpu_backend->supports_fp64()) {
        std::fprintf(stderr, "The selected GPU does not support float64; use MB_PRECISION=float32\n");
        std::exit(1);
    }
    mandelbrot.set_backend(gpu_backend.get());
#else
    std::fprintf(stderr, "This build has no GPU backend; use MB_BACKEND=cpu\n");
    std::exit(1);
#endif
}

void apply_environment(Mandelbrot& mandelbrot) {
    apply_kernel_from_env(mandelbrot);
    apply_precision_from_env(mandelbrot);
    apply_backend_from_env(mandelbrot);
}

auto measure(Mandelbrot::Schedule schedule, int width, int height, int max_iterations,
             int frames, double zoom, double center_x, double center_y) -> Measurement {
    Mandelbrot mandelbrot(width, height, max_iterations);
    mandelbrot.set_schedule(schedule);
    apply_environment(mandelbrot);
    mandelbrot.setView(zoom, center_x, center_y);
    static_cast<void>(generate_mat(mandelbrot)); // warm-up

    const auto start = std::chrono::steady_clock::now();
    for (int frame = 0; frame < frames; ++frame) {
        mandelbrot.setView(zoom, center_x, center_y);
        static_cast<void>(generate_mat(mandelbrot));
    }
    const auto end = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(end - start).count();

    // Checksum computed outside the timed loop so it cannot skew the result.
    const cv::Mat image = generate_mat(mandelbrot);
    const cv::Scalar sum = cv::sum(image);
    const auto checksum = static_cast<unsigned long long>(sum[0] + sum[1] + sum[2]);
    return {.seconds_per_frame=seconds / frames, .checksum=checksum};
}

// Renders the same zoom animation the application produces (the shared
// ViewSequence.h curve), so the benchmark reflects the real workload
// distribution rather than a single fixed view.
auto measure_animation_once(Mandelbrot::Schedule schedule, int width, int height,
                            int max_iterations, int frames) -> double {
    Mandelbrot mandelbrot(width, height, max_iterations);
    mandelbrot.set_schedule(schedule);
    apply_environment(mandelbrot);
    const auto start = std::chrono::steady_clock::now();
    for (int frame = 0; frame < frames; ++frame) {
        const double zoom = mandelbrot::animation_zoom(frame, frames);
        mandelbrot.setView(zoom, mandelbrot::animation_center_x, mandelbrot::animation_center_y);
        static_cast<void>(generate_mat(mandelbrot));
    }
    const auto end = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(end - start).count();
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "anim") == 0) {
        const int width = argc > 2 ? std::atoi(argv[2]) : 1920;
        const int height = argc > 3 ? std::atoi(argv[3]) : 1080;
        const int max_iterations = argc > 4 ? std::atoi(argv[4]) : 2000;
        const int frames = argc > 5 ? std::atoi(argv[5]) : 120;
        const int repetitions = argc > 6 ? std::atoi(argv[6]) : 3;
        const Mandelbrot::Schedule schedules[2] = {Mandelbrot::Schedule::PerRow, Mandelbrot::Schedule::Tiled};
        const char* const names[2] = {"per-row", "tiled"};
        double best[2] = {std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
        for (int rep = 0; rep < repetitions; ++rep) {
            for (int index = 0; index < 2; ++index) {
                const int slot = (rep % 2 == 0) ? index : 1 - index;
                const double seconds = measure_animation_once(schedules[slot], width, height, max_iterations, frames);
                best[slot] = std::min(best[slot], seconds);
            }
        }
        std::printf("animation %dx%d, maxiter %d, %d frames, reps %d\n", width, height, max_iterations, frames, repetitions);
        for (int index = 0; index < 2; ++index) {
            std::printf("  %-8s total: %.3f s  (%.2f ms/frame avg)\n", names[index], best[index], best[index] / frames * 1000.0);
        }
        std::printf("  speedup (per-row/tiled): %.3fx\n", best[0] / best[1]);
        return 0;
    }
    const int width = argc > 1 ? std::atoi(argv[1]) : 1920;
    const int height = argc > 2 ? std::atoi(argv[2]) : 1080;
    const int max_iterations = argc > 3 ? std::atoi(argv[3]) : 2000;
    const int frames = argc > 4 ? std::atoi(argv[4]) : 20;
    const double zoom = argc > 5 ? std::atof(argv[5]) : 1.0;
    const double center_x = argc > 6 ? std::atof(argv[6]) : -0.5;
    const double center_y = argc > 7 ? std::atof(argv[7]) : 0.0;
    constexpr int repetitions = 5;

    const Mandelbrot::Schedule schedules[2] = {Mandelbrot::Schedule::PerRow, Mandelbrot::Schedule::Tiled};
    const char* const names[2] = {"per-row", "tiled"};
    double best[2] = {std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
    unsigned long long checksum[2] = {0, 0};

    // Alternate the order across repetitions so frequency/thermal drift does
    // not systematically favour one schedule.
    for (int rep = 0; rep < repetitions; ++rep) {
        for (int index = 0; index < 2; ++index) {
            const int slot = (rep % 2 == 0) ? index : 1 - index;
            const Measurement result = measure(schedules[slot], width, height, max_iterations, frames, zoom, center_x, center_y);
            best[slot] = std::min(result.seconds_per_frame, best[slot]);
            checksum[slot] = result.checksum;
        }
    }

    std::printf("resolution %dx%d, maxiter %d, frames %d, zoom %g, center (%g, %g), reps %d\n",
                width, height, max_iterations, frames, zoom, center_x, center_y, repetitions);
    for (int index = 0; index < 2; ++index) {
        std::printf("  %-8s: %8.2f ms/frame  (%7.2f FPS)  checksum %llu\n",
                    names[index], best[index] * 1000.0, 1.0 / best[index], checksum[index]);
    }
    std::printf("  speedup (per-row/tiled): %.3fx\n", best[0] / best[1]);
    if (checksum[0] != checksum[1]) {
        std::printf("  WARNING: checksums differ, schedules produce different output!\n");
    }
    return 0;
}
