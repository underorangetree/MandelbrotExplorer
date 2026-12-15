#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <vector>
#include "HighPrecision.h"
#include "BlaTable.h"
#include "BackendSelection.h"
#include "SeriesApproximation.h"
#include "Mandelbrot.h"
#include "ReferenceOrbit.h"
#include "ViewSequence.h"

namespace {

constexpr int default_width = 640;
constexpr int default_height = 360;
constexpr int default_max_iterations = 1000;
constexpr int default_reps = 3;
constexpr int default_accuracy_size = 32;
constexpr int default_accuracy_iterations = 128;
constexpr double default_zoom = 1e6;

struct Measurement {
    double seconds = 0.0;
    unsigned long long checksum = 0;
    std::vector<std::int32_t> iterations;
    int storage_width = 0;
};

auto render_once(Mandelbrot& mandelbrot, std::vector<std::int32_t>& iterations) -> void {
    const int storage_width = mandelbrot.storage_width();
    mandelbrot.generate_frame({
        .bgr = nullptr,
        .bgr_stride = 0,
        .iterations = iterations.data(),
        .iterations_stride = static_cast<std::size_t>(storage_width) * sizeof(std::int32_t),
    });
}

auto measure(Mandelbrot& mandelbrot, int reps) -> Measurement {
    Measurement result;
    result.storage_width = mandelbrot.storage_width();
    result.iterations.assign(
        static_cast<std::size_t>(result.storage_width) * mandelbrot.frame_height(), 0);
    render_once(mandelbrot, result.iterations); // warm-up

    const auto start = std::chrono::steady_clock::now();
    for (int rep = 0; rep < reps; ++rep) {
        render_once(mandelbrot, result.iterations);
    }
    const auto end = std::chrono::steady_clock::now();
    result.seconds = std::chrono::duration<double>(end - start).count() / reps;

    for (const std::int32_t value : result.iterations) {
        result.checksum += static_cast<unsigned long long>(value);
    }
    return result;
}

auto make_reference_orbit(const std::string& center_x, const std::string& center_y,
                          int max_iterations, double zoom,
                          double* build_seconds = nullptr) -> std::shared_ptr<mandelbrot::ReferenceOrbit> {
    const double magnitude = std::max(std::fabs(std::stod(center_x)), std::fabs(std::stod(center_y)));
    const auto bits = mandelbrot::high_precision_bits(zoom, magnitude);
    const auto start = std::chrono::steady_clock::now();
    auto orbit = std::make_shared<mandelbrot::ReferenceOrbit>(
        mandelbrot::compute_reference_orbit({center_x, center_y}, max_iterations, bits));
    const auto end = std::chrono::steady_clock::now();
    if (build_seconds != nullptr) {
        *build_seconds = std::chrono::duration<double>(end - start).count();
    }
    return orbit;
}

auto configure_direct(Mandelbrot& mandelbrot, double zoom, double center_x, double center_y,
                      Mandelbrot::Precision precision) -> void {
    if (const char* kernel = std::getenv("MB_KERNEL")) {
        if (!mandelbrot.set_kernel(kernel)) {
            std::fprintf(stderr, "Unknown kernel: %s\n", kernel);
            std::exit(1);
        }
    }
    mandelbrot.set_precision(precision);
    mandelbrot.setView(zoom, center_x, center_y);
}

auto configure_direct(Mandelbrot& mandelbrot, double zoom, double center_x, double center_y,
                      bool float32) -> void {
    configure_direct(mandelbrot, zoom, center_x, center_y,
                     float32 ? Mandelbrot::Precision::Float32
                             : Mandelbrot::Precision::Float64);
}

// Optional GPU direct rows: FP32, FP64 and the float-float double-single
// (~48-bit) path. They use the same view and measurands as the CPU rows so
// the consumer-GPU FP64/FP32 gap and the double-single tradeoff are visible.
auto measure_gpu_direct_row(RenderBackend& backend, const char* name, int width, int height,
                            int max_iterations, int threads, int reps, double zoom,
                            double center_x, double center_y,
                            Mandelbrot::Precision precision, bool requires_fp64,
                            const std::function<void(const char*, const Measurement&)>& print_row)
    -> void {
    if (requires_fp64 && !backend.supports_fp64()) {
        std::printf("  skipping %s: device has no FP64 support\n", name);
        return;
    }
    Mandelbrot mandelbrot(width, height, max_iterations, threads);
    configure_direct(mandelbrot, zoom, center_x, center_y, precision);
    mandelbrot.set_backend(&backend);
    const Measurement measurement = measure(mandelbrot, reps);
    if (mandelbrot.backend_failed()) {
        std::printf("  warning: %s failed (%s); CPU fallback was measured\n", name,
                    mandelbrot.backend_error());
    }
    print_row(name, measurement);
}

auto create_gpu_backend_from_env() -> std::unique_ptr<RenderBackend> {
    const char* const name = std::getenv("MB_BACKEND");
    if (name == nullptr || std::strcmp(name, "cpu") == 0) {
        return nullptr;
    }
    BackendChoice choice = BackendChoice::Auto;
    if (std::strcmp(name, "auto") == 0) {
        choice = BackendChoice::Auto;
    } else if (std::strcmp(name, "gpu") == 0) {
        choice = BackendChoice::Gpu;
    } else if (std::strcmp(name, "vulkan") == 0) {
        choice = BackendChoice::Vulkan;
    } else if (std::strcmp(name, "cuda") == 0) {
        choice = BackendChoice::Cuda;
    } else {
        std::fprintf(stderr, "Unknown backend: %s (expected cpu|gpu|vulkan|cuda|auto)\n", name);
        std::exit(1);
    }
    std::string error;
    std::unique_ptr<RenderBackend> backend = create_backend(choice, error, -1);
    if (!backend) {
        std::fprintf(stderr, "Could not initialize the %s backend: %s\n", name, error.c_str());
        std::exit(1);
    }
    std::printf("GPU backend: %s (%s, fp64 %s)\n", backend->device_name(), backend->name(),
                backend->supports_fp64() ? "supported" : "unsupported");
    return backend;
}

auto configure_perturbation(Mandelbrot& mandelbrot,
                            const std::shared_ptr<mandelbrot::ReferenceOrbit>& orbit,
                            double zoom, double center_x, double center_y,
                            bool print_series = true) -> void {
    if (const char* kernel = std::getenv("MB_PERTURBATION_KERNEL")) {
        if (std::strncmp(kernel, "bla", 3) == 0) {
            // 3/zoom covers the corner radius of the 4/zoom-wide view.
            mandelbrot.set_bla_table(mandelbrot::build_bla_table(*orbit, 3.0 / zoom, 1e-4));
        }
        if (!mandelbrot.set_perturbation_kernel(kernel)) {
            std::fprintf(stderr, "Unknown perturbation kernel: %s\n", kernel);
            std::exit(1);
        }
    }
    const char* const sa_env = std::getenv("MB_SERIES_APPROX");
    const bool sa_disabled =
        sa_env != nullptr &&
        (std::strcmp(sa_env, "0") == 0 || std::strcmp(sa_env, "off") == 0 ||
         std::strcmp(sa_env, "false") == 0);
    if (!sa_disabled && std::strncmp(mandelbrot.perturbation_kernel_name(), "bla", 3) == 0) {
        double epsilon = 1e-8;
        if (const char* value = std::getenv("MB_SERIES_APPROX_EPS")) {
            const double parsed = std::atof(value);
            if (parsed > 0.0) {
                epsilon = parsed;
            }
        }
        int min_terms = 4;
        int max_terms = mandelbrot::max_series_terms;
        if (const char* value = std::getenv("MB_SERIES_APPROX_TERMS")) {
            const int terms =
                std::clamp(std::atoi(value), 1, mandelbrot::max_series_terms);
            min_terms = terms;
            max_terms = terms;
        }
        auto approximation = mandelbrot::build_auto_series_approximation(
            *orbit, 3.0 / zoom, min_terms, max_terms, epsilon);
        if (approximation != nullptr) {
            if (print_series) {
                std::printf("series approximation: skip %d, terms %d, error %.3g\n",
                            approximation->skip_iterations, approximation->term_count,
                            approximation->error_bound);
            }
            mandelbrot.set_series_approximation(std::move(approximation));
        } else if (print_series) {
            std::printf("series approximation: unavailable\n");
        }
    }
    mandelbrot.set_reference_orbit(orbit);
    mandelbrot.set_perturbation_enabled(true);
    mandelbrot.setView(zoom, center_x, center_y);
}

auto print_usage(const char* program) -> void {
    std::printf(
        "Usage:\n"
        "  %s perf [width height maxiter reps zoom center_x center_y [threads]]\n"
        "  %s accuracy [width height maxiter zoom center_x center_y [mpfr_bits]]\n",
        program, program);
}

struct Accuracy {
    int exact = 0;
    int within_one = 0;
    int serious = 0;
    int max_difference = 0;
    double mean_abs_difference = 0.0;
    int escaped = 0;
};

auto compare_accuracy(const std::vector<std::int32_t>& actual, int storage_width,
                      const std::vector<std::int32_t>& reference, int width, int height,
                      int max_iterations) -> Accuracy {
    Accuracy result;
    long long sum_abs = 0;
    for (int row = 0; row < height; ++row) {
        for (int col = 0; col < width; ++col) {
            const int expected = reference[static_cast<std::size_t>(row) * width + col];
            const int value = actual[static_cast<std::size_t>(row) * storage_width + col];
            const int difference = std::abs(value - expected);
            if (difference == 0) {
                ++result.exact;
            }
            if (difference <= 1) {
                ++result.within_one;
            }
            if ((value == max_iterations) != (expected == max_iterations)) {
                ++result.serious;
            }
            result.max_difference = std::max(result.max_difference, difference);
            sum_abs += difference;
            if (expected < max_iterations) {
                ++result.escaped;
            }
        }
    }
    const int pixels = width * height;
    result.mean_abs_difference = static_cast<double>(sum_abs) / pixels;
    return result;
}

auto run_performance(int argc, char** argv) -> int {
    const int width = argc > 2 ? std::atoi(argv[2]) : default_width;
    const int height = argc > 3 ? std::atoi(argv[3]) : default_height;
    const int max_iterations = argc > 4 ? std::atoi(argv[4]) : default_max_iterations;
    const int reps = argc > 5 ? std::max(1, std::atoi(argv[5])) : default_reps;
    const double zoom = argc > 6 ? std::atof(argv[6]) : default_zoom;
    const std::string center_x = argc > 7 ? argv[7] : mandelbrot::animation_center_x_text;
    const std::string center_y = argc > 8 ? argv[8] : mandelbrot::animation_center_y_text;
    const int threads = argc > 9 ? std::max(0, std::atoi(argv[9])) : 0;
    const double center_x_double = std::stod(center_x);
    const double center_y_double = std::stod(center_y);

    std::printf("performance: %dx%d, maxiter %d, zoom %g, reps %d, threads %d\n",
                width, height, max_iterations, zoom, reps, threads);
    std::printf("center: %s,%s\n", center_x.c_str(), center_y.c_str());

    double orbit_seconds = 0.0;
    const auto orbit = make_reference_orbit(center_x, center_y, max_iterations, zoom, &orbit_seconds);
    std::printf("reference orbit: %zu points, %u bits, escaped=%s, build %.3f ms\n",
                orbit->size(), orbit->bits, orbit->escaped ? "yes" : "no", orbit_seconds * 1000.0);
    const std::unique_ptr<RenderBackend> gpu_backend = create_gpu_backend_from_env();

    Mandelbrot direct64(width, height, max_iterations, threads);
    configure_direct(direct64, zoom, center_x_double, center_y_double, false);
    std::printf("direct kernel: %s\n", direct64.kernel_name());
    const Measurement f64 = measure(direct64, reps);

    Mandelbrot direct32(width, height, max_iterations, threads);
    configure_direct(direct32, zoom, center_x_double, center_y_double, true);
    const Measurement f32 = measure(direct32, reps);

    Mandelbrot perturbed(width, height, max_iterations, threads);
    configure_perturbation(perturbed, orbit, zoom, center_x_double, center_y_double);
    std::printf("perturbation kernel: %s\n", perturbed.perturbation_kernel_name());
    const Measurement perturbation = measure(perturbed, reps);

    const double pixels = static_cast<double>(width) * height;
    const double iteration_work = pixels * max_iterations;
    const auto print_row = [&](const char* name, const Measurement& measurement) {
        const double speedup = measurement.seconds > 0.0 ? f64.seconds / measurement.seconds : 0.0;
        const double miter_per_second = measurement.seconds > 0.0
            ? iteration_work / measurement.seconds / 1e6
            : 0.0;
        std::printf("  %-18s %9.3f ms/frame  %6.3fx  %8.1f Miter/s  checksum %llu\n",
                    name, measurement.seconds * 1000.0, speedup, miter_per_second,
                    measurement.checksum);
    };
    print_row("direct float64", f64);
    print_row("direct float32", f32);
    print_row("perturbation f64", perturbation);
    if (gpu_backend != nullptr) {
        measure_gpu_direct_row(*gpu_backend, "GPU double-single", width, height,
                               max_iterations, threads, reps, zoom, center_x_double,
                               center_y_double, Mandelbrot::Precision::DoubleSingle, false,
                               print_row);
        measure_gpu_direct_row(*gpu_backend, "GPU direct float32", width, height, max_iterations,
                               threads, reps, zoom, center_x_double, center_y_double,
                               Mandelbrot::Precision::Float32, false, print_row);
        measure_gpu_direct_row(*gpu_backend, "GPU direct float64", width, height, max_iterations,
                               threads, reps, zoom, center_x_double, center_y_double,
                               Mandelbrot::Precision::Float64, true, print_row);
    }
    const bool gpu_perturbation_ready =
        gpu_backend != nullptr && gpu_backend->supports_perturbation() &&
        std::strncmp(perturbed.perturbation_kernel_name(), "bla", 3) == 0;
    if (gpu_backend != nullptr && !gpu_perturbation_ready) {
        std::printf("  warning: GPU perturbation requires MB_PERTURBATION_KERNEL=bla and a "
                    "backend with perturbation support; skipping GPU row\n");
    }
    if (gpu_perturbation_ready) {
        Mandelbrot gpu_perturbed(width, height, max_iterations, threads);
        configure_perturbation(gpu_perturbed, orbit, zoom, center_x_double, center_y_double,
                               false);
        gpu_perturbed.set_backend(gpu_backend.get());
        gpu_perturbed.set_gpu_perturbation_enabled(true);
        const Measurement gpu_perturbation = measure(gpu_perturbed, reps);
        if (gpu_perturbed.perturbation_backend_failed()) {
            std::printf("  warning: GPU perturbation failed (%s); CPU fallback was measured\n",
                        gpu_perturbed.backend_error());
        }
        print_row("GPU perturbation f64", gpu_perturbation);
    }
    return 0;
}

auto run_accuracy(int argc, char** argv) -> int {
    const int width = argc > 2 ? std::atoi(argv[2]) : default_accuracy_size;
    const int height = argc > 3 ? std::atoi(argv[3]) : default_accuracy_size;
    const int max_iterations = argc > 4 ? std::atoi(argv[4]) : default_accuracy_iterations;
    const double zoom = argc > 5 ? std::atof(argv[5]) : default_zoom;
    const std::string center_x = argc > 6 ? argv[6] : mandelbrot::animation_center_x_text;
    const std::string center_y = argc > 7 ? argv[7] : mandelbrot::animation_center_y_text;
    const double center_x_double = std::stod(center_x);
    const double center_y_double = std::stod(center_y);
    const double magnitude = std::max(std::fabs(center_x_double), std::fabs(center_y_double));
    const int requested_bits = argc > 8 ? std::atoi(argv[8]) : 256;
    const std::uint32_t minimum_bits = static_cast<std::uint32_t>(
        std::clamp(requested_bits, 128, 4096));
    const std::uint32_t bits = std::max(minimum_bits, mandelbrot::high_precision_bits(zoom, magnitude));

    std::printf("accuracy: %dx%d, maxiter %d, zoom %g, reference MPFR %u bits\n",
                width, height, max_iterations, zoom, bits);
    std::printf("center: %s,%s\n", center_x.c_str(), center_y.c_str());

    Mandelbrot direct64(width, height, max_iterations, 0);
    configure_direct(direct64, zoom, center_x_double, center_y_double, false);
    std::printf("float64 min step: %.3f ULP; float32 min step: ",
                direct64.float64_min_step_ulps());
    Measurement f64;
    f64.storage_width = direct64.storage_width();
    f64.iterations.resize(static_cast<std::size_t>(f64.storage_width) * height);
    render_once(direct64, f64.iterations);

    Mandelbrot direct32(width, height, max_iterations, 0);
    configure_direct(direct32, zoom, center_x_double, center_y_double, true);
    std::printf("%.3f ULP\n", direct32.float32_min_step_ulps());
    Measurement f32;
    f32.storage_width = direct32.storage_width();
    f32.iterations.resize(static_cast<std::size_t>(f32.storage_width) * height);
    render_once(direct32, f32.iterations);

    const auto orbit = make_reference_orbit(center_x, center_y, max_iterations, zoom);
    const std::unique_ptr<RenderBackend> gpu_backend = create_gpu_backend_from_env();

    Measurement gpu_ds;
    Measurement gpu_f32;
    Measurement gpu_f64;
    bool gpu_ds_ready = false;
    bool gpu_f32_ready = false;
    bool gpu_f64_ready = false;
    if (gpu_backend != nullptr) {
        const auto render_gpu_direct = [&](Mandelbrot::Precision precision, bool requires_fp64,
                                           Measurement& out, bool& ready, const char* name) {
            if (requires_fp64 && !gpu_backend->supports_fp64()) {
                std::printf("  skipping %s: device has no FP64 support\n", name);
                return;
            }
            Mandelbrot mandelbrot(width, height, max_iterations, 0);
            configure_direct(mandelbrot, zoom, center_x_double, center_y_double, precision);
            mandelbrot.set_backend(gpu_backend.get());
            out.storage_width = mandelbrot.storage_width();
            out.iterations.resize(static_cast<std::size_t>(out.storage_width) * height);
            render_once(mandelbrot, out.iterations);
            if (mandelbrot.backend_failed()) {
                std::printf("  warning: %s failed (%s); skipping row\n", name,
                            mandelbrot.backend_error());
                return;
            }
            ready = true;
        };
        render_gpu_direct(Mandelbrot::Precision::DoubleSingle, false, gpu_ds, gpu_ds_ready,
                          "GPU double-single");
        render_gpu_direct(Mandelbrot::Precision::Float32, false, gpu_f32, gpu_f32_ready,
                          "GPU direct float32");
        render_gpu_direct(Mandelbrot::Precision::Float64, true, gpu_f64, gpu_f64_ready,
                          "GPU direct float64");
    }

    Mandelbrot perturbed(width, height, max_iterations, 0);
    configure_perturbation(perturbed, orbit, zoom, center_x_double, center_y_double);
    std::printf("perturbation kernel: %s\n", perturbed.perturbation_kernel_name());
    Measurement perturbation;
    perturbation.storage_width = perturbed.storage_width();
    perturbation.iterations.resize(static_cast<std::size_t>(perturbation.storage_width) * height);
    render_once(perturbed, perturbation.iterations);

    const bool gpu_perturbation_ready =
        gpu_backend != nullptr && gpu_backend->supports_perturbation() &&
        std::strncmp(perturbed.perturbation_kernel_name(), "bla", 3) == 0;
    if (gpu_backend != nullptr && !gpu_perturbation_ready) {
        std::printf("  warning: GPU perturbation requires MB_PERTURBATION_KERNEL=bla and a "
                    "backend with perturbation support; skipping GPU row\n");
    }
    Measurement gpu_perturbation;
    if (gpu_perturbation_ready) {
        Mandelbrot gpu_perturbed(width, height, max_iterations, 0);
        configure_perturbation(gpu_perturbed, orbit, zoom, center_x_double, center_y_double,
                               false);
        gpu_perturbed.set_backend(gpu_backend.get());
        gpu_perturbed.set_gpu_perturbation_enabled(true);
        gpu_perturbation.storage_width = gpu_perturbed.storage_width();
        gpu_perturbation.iterations.resize(
            static_cast<std::size_t>(gpu_perturbation.storage_width) * height);
        render_once(gpu_perturbed, gpu_perturbation.iterations);
        if (gpu_perturbed.perturbation_backend_failed()) {
            std::printf("  warning: GPU perturbation failed (%s); CPU fallback was measured\n",
                        gpu_perturbed.backend_error());
        }
    }

    const double delta = 4.0 / std::max(width, height) / zoom;
    std::vector<std::int32_t> reference(static_cast<std::size_t>(width) * height, 0);
    for (int row = 0; row < height; ++row) {
        for (int col = 0; col < width; ++col) {
            const double offset_real = (col - (width / 2)) * delta;
            const double offset_imag = (row - (height / 2)) * delta;
            reference[static_cast<std::size_t>(row) * width + col] =
                mandelbrot::compute_pixel_iterations({center_x, center_y}, offset_real, offset_imag,
                                                     max_iterations, bits);
        }
    }

    int reference_escaped = 0;
    int reference_min = max_iterations;
    int reference_max = 0;
    for (const std::int32_t value : reference) {
        reference_min = std::min(reference_min, value);
        reference_max = std::max(reference_max, value);
        reference_escaped += value < max_iterations ? 1 : 0;
    }
    const Accuracy f64_accuracy = compare_accuracy(f64.iterations, f64.storage_width, reference,
                                                   width, height, max_iterations);
    const Accuracy f32_accuracy = compare_accuracy(f32.iterations, f32.storage_width, reference,
                                                   width, height, max_iterations);
    const Accuracy perturbation_accuracy = compare_accuracy(perturbation.iterations,
                                                            perturbation.storage_width, reference,
                                                            width, height, max_iterations);
    std::printf("reference escaped pixels: %d/%d (iterations %d..%d)\n", reference_escaped,
                width * height, reference_min, reference_max);
    std::printf("  %-18s %8s %8s %8s %8s %10s\n",
                "strategy", "exact", "<=1", "serious", "maxdiff", "meanabs");
    const auto print_accuracy = [&](const char* name, const Accuracy& accuracy) {
        const double pixels = static_cast<double>(width) * height;
        std::printf("  %-18s %7.2f%% %7.2f%% %8d %8d %10.4f\n",
                    name,
                    100.0 * accuracy.exact / pixels,
                    100.0 * accuracy.within_one / pixels,
                    accuracy.serious,
                    accuracy.max_difference,
                    accuracy.mean_abs_difference);
    };
    print_accuracy("direct float64", f64_accuracy);
    print_accuracy("direct float32", f32_accuracy);
    print_accuracy("perturbation f64", perturbation_accuracy);
    const auto print_gpu_accuracy = [&](const char* name, bool ready, const Measurement& measurement) {
        if (!ready) {
            return;
        }
        const Accuracy accuracy = compare_accuracy(measurement.iterations, measurement.storage_width,
                                                   reference, width, height, max_iterations);
        print_accuracy(name, accuracy);
    };
    print_gpu_accuracy("GPU double-single", gpu_ds_ready, gpu_ds);
    print_gpu_accuracy("GPU direct float32", gpu_f32_ready, gpu_f32);
    print_gpu_accuracy("GPU direct float64", gpu_f64_ready, gpu_f64);
    if (gpu_perturbation_ready) {
        const Accuracy gpu_accuracy = compare_accuracy(
            gpu_perturbation.iterations, gpu_perturbation.storage_width, reference, width, height,
            max_iterations);
        print_accuracy("GPU perturbation f64", gpu_accuracy);
    }
    return 0;
}

} // namespace

auto main(int argc, char** argv) -> int {
    if (argc < 2) {
        print_usage(argv[0]);
        return 1;
    }
    if (std::strcmp(argv[1], "perf") == 0) {
        return run_performance(argc, argv);
    }
    if (std::strcmp(argv[1], "accuracy") == 0) {
        return run_accuracy(argc, argv);
    }
    print_usage(argv[0]);
    return 1;
}
