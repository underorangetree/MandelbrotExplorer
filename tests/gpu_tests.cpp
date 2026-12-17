#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>
#include "Mandelbrot.h"
#include "BlaTable.h"
#include "ReferenceOrbit.h"
#include "SecondaryReferenceGpu.h"
#include "SeriesApproximation.h"
#ifdef MANDELBROT_EXPLORER_WITH_GPU
#include "VulkanBackend.h"
#endif
#ifdef MANDELBROT_EXPLORER_WITH_CUDA
#include "CudaBackend.h"
#endif

#define CHECK(condition)                                                                        \
    do {                                                                                        \
        if (!(condition)) {                                                                     \
            std::fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__); \
            return false;                                                                       \
        }                                                                                       \
    } while (false)

namespace {

struct Frame {
    std::vector<std::uint8_t> colors;
    std::vector<std::int32_t> iterations;
};

auto render(Mandelbrot& mandelbrot, bool colors, bool iterations) -> Frame {
    Frame frame;
    const std::size_t stride = static_cast<std::size_t>(mandelbrot.storage_width()) * 3;
    frame.colors.resize(colors ? static_cast<std::size_t>(mandelbrot.frame_height()) * stride : 0);
    frame.iterations.resize(iterations
                                ? static_cast<std::size_t>(mandelbrot.frame_height()) * mandelbrot.storage_width()
                                : 0);
    mandelbrot.generate_frame({
        .bgr = colors ? frame.colors.data() : nullptr,
        .bgr_stride = colors ? stride : 0,
        .iterations = iterations ? frame.iterations.data() : nullptr,
        .iterations_stride = iterations
                                 ? static_cast<std::size_t>(mandelbrot.storage_width()) * sizeof(std::int32_t)
                                 : 0,
    });
    return frame;
}

auto compare(const Frame& reference, const Frame& actual, int width, int height) -> bool {
    const std::size_t pixels = static_cast<std::size_t>(width) * height;
    if (!reference.iterations.empty()) {
        std::size_t differences = 0;
        for (std::size_t index = 0; index < pixels; ++index) {
            differences += reference.iterations[index] != actual.iterations[index] ? 1 : 0;
        }
        if (differences > std::max<std::size_t>(1, pixels / 1000)) {
            std::fprintf(stderr, "GPU/CPU iteration mismatch: %zu / %zu pixels\n", differences, pixels);
            return false;
        }
        std::printf("  iteration differences: %zu / %zu\n", differences, pixels);
    }
    if (!reference.colors.empty()) {
        std::size_t differences = 0;
        for (std::size_t index = 0; index < pixels; ++index) {
            const std::size_t offset = index * 3;
            differences += (reference.colors[offset] != actual.colors[offset] ||
                            reference.colors[offset + 1] != actual.colors[offset + 1] ||
                            reference.colors[offset + 2] != actual.colors[offset + 2])
                               ? 1
                               : 0;
        }
        if (differences > std::max<std::size_t>(1, pixels / 1000)) {
            std::fprintf(stderr, "GPU/CPU color mismatch: %zu / %zu pixels\n", differences, pixels);
            return false;
        }
        std::printf("  color differences: %zu / %zu\n", differences, pixels);
    }
    return true;
}

auto make_period_two_orbit(int max_iterations)
    -> std::shared_ptr<mandelbrot::ReferenceOrbit> {
    auto orbit = std::make_shared<mandelbrot::ReferenceOrbit>();
    orbit->center_high_real = 0.0;
    orbit->center_high_imag = 1.0;
    orbit->bits = 128;
    orbit->escaped = false;
    orbit->real.resize(static_cast<std::size_t>(max_iterations) + 1);
    orbit->imag.resize(static_cast<std::size_t>(max_iterations) + 1);
    for (int n = 0; n <= max_iterations; ++n) {
        if (n == 0) {
            orbit->real[n] = 0.0;
            orbit->imag[n] = 0.0;
        } else if (n == 1) {
            orbit->real[n] = 0.0;
            orbit->imag[n] = 1.0;
        } else if ((n % 2) == 0) {
            orbit->real[n] = -1.0;
            orbit->imag[n] = 1.0;
        } else {
            orbit->real[n] = 0.0;
            orbit->imag[n] = -1.0;
        }
    }
    return orbit;
}

auto make_smooth_color_settings() -> mandelbrot::ColorSettings {
    mandelbrot::ColorSettings color;
    color.palette = "custom";
    std::string parse_error;
    if (!mandelbrot::parse_palette_stops("#000000@0,#FF0000@0.25,#FFFFFF@1",
                                          color.stops, parse_error)) {
        std::fprintf(stderr, "could not parse test palette stops: %s\n",
                     parse_error.c_str());
    }
    color.cycle = 32;
    color.smooth = true;
    color.interior_color = {0x10, 0x20, 0x30};
    return color;
}

auto test_multi_reference_backend(RenderBackend& backend) -> bool {
    constexpr int width = 64;
    constexpr int height = 16;
    constexpr int max_iterations = 4;
    constexpr double zoom = 2.0;
    auto orbit_set = std::make_shared<mandelbrot::ReferenceOrbitSet>();
    orbit_set->primary.real.assign(static_cast<std::size_t>(max_iterations) + 1, 1.0);
    orbit_set->primary.imag.assign(static_cast<std::size_t>(max_iterations) + 1, 0.0);
    orbit_set->primary.real[0] = 0.0;
    // First secondary is too short and must be skipped, exercising the
    // flattened metadata base index for the second secondary.
    mandelbrot::SecondaryReferenceOrbit short_secondary;
    short_secondary.offset_real = 0.0;
    short_secondary.real.assign(static_cast<std::size_t>(max_iterations), 0.0);
    short_secondary.imag.assign(static_cast<std::size_t>(max_iterations), 0.0);
    orbit_set->secondary.push_back(std::move(short_secondary));
    mandelbrot::SecondaryReferenceOrbit secondary;
    secondary.offset_real = -1.0;
    secondary.real.assign(static_cast<std::size_t>(max_iterations) + 1, 2.0);
    secondary.imag.assign(static_cast<std::size_t>(max_iterations) + 1, 0.0);
    secondary.real[0] = 0.0;
    orbit_set->secondary.push_back(std::move(secondary));
    auto table = mandelbrot::build_bla_table(orbit_set->primary, 0.01, 0.2);
    CHECK(table != nullptr);
    CHECK(!table->entries.empty());

    Mandelbrot cpu(width, height, max_iterations, 2);
    Mandelbrot gpu(width, height, max_iterations, 2);
    for (Mandelbrot* mandelbrot : {&cpu, &gpu}) {
        mandelbrot->set_reference_orbits(orbit_set);
        mandelbrot->set_bla_table(table);
        mandelbrot->set_perturbation_enabled(true);
        mandelbrot->setView(zoom, 0.0, 0.0);
    }
    CHECK(cpu.set_perturbation_kernel("bla-scalar"));
    CHECK(gpu.set_perturbation_kernel("bla"));
    gpu.set_gpu_perturbation_enabled(true);
    gpu.set_backend(&backend);
    std::printf("BLA multi-reference glitch rebase:\n");
    const Frame reference = render(cpu, false, true);
    const Frame actual = render(gpu, false, true);
    CHECK(!gpu.perturbation_backend_failed());
    CHECK(reference.iterations[8 * width] == 1);
    CHECK(actual.iterations[8 * width] == 1);
    return compare(reference, actual, cpu.storage_width(), height);
}

auto test_direct_double_single_backend(RenderBackend& backend) -> bool {
    constexpr int width = 64;
    constexpr int height = 64;
    constexpr int max_iterations = 1024;
    constexpr double center_x = -0.743643887037158704752191506114774;
    constexpr double center_y = 0.131825904205311970493132056385139;
    std::size_t fp32_differences = 0;
    for (const double zoom : {1e6, 1e9}) {
        Mandelbrot cpu(width, height, max_iterations, 2);
        Mandelbrot gpu(width, height, max_iterations, 2);
        cpu.setView(zoom, center_x, center_y);
        gpu.set_precision(Mandelbrot::Precision::DoubleSingle);
        gpu.setView(zoom, center_x, center_y);
        gpu.set_backend(&backend);
        std::printf("double-single zoom %g:\n", zoom);
        const Frame reference = render(cpu, true, true);
        const Frame actual = render(gpu, true, true);
        CHECK(!gpu.backend_failed());
        const std::size_t pixels = static_cast<std::size_t>(cpu.storage_width()) * height;
        std::size_t iteration_differences = 0;
        std::size_t color_differences = 0;
        for (std::size_t index = 0; index < pixels; ++index) {
            iteration_differences +=
                reference.iterations[index] != actual.iterations[index] ? 1 : 0;
            const std::size_t offset = index * 3;
            color_differences += (reference.colors[offset] != actual.colors[offset] ||
                                  reference.colors[offset + 1] != actual.colors[offset + 1] ||
                                  reference.colors[offset + 2] != actual.colors[offset + 2])
                                     ? 1
                                     : 0;
        }
        std::printf("  iteration differences: %zu / %zu\n", iteration_differences, pixels);
        std::printf("  color differences: %zu / %zu\n", color_differences, pixels);
        const std::size_t tolerance = std::max<std::size_t>(16, pixels / 20);
        CHECK(iteration_differences <= tolerance);
        CHECK(color_differences <= tolerance);

        // Float32 coordinates quantize the view at these depths while the
        // double-single path still resolves it to nearly float64 accuracy.
        Mandelbrot fp32(width, height, max_iterations, 2);
        fp32.set_precision(Mandelbrot::Precision::Float32);
        fp32.setView(zoom, center_x, center_y);
        fp32.set_backend(&backend);
        const Frame fp32_actual = render(fp32, false, true);
        std::size_t differences = 0;
        for (std::size_t index = 0; index < pixels; ++index) {
            differences +=
                reference.iterations[index] != fp32_actual.iterations[index] ? 1 : 0;
        }
        std::printf("  float32 differences at zoom %g: %zu / %zu\n", zoom, differences,
                    pixels);
        fp32_differences += differences;
        CHECK(iteration_differences * 8 <= differences);
    }
    CHECK(fp32_differences > 0);
    return true;
}

auto test_region_backend(RenderBackend& backend) -> bool {
    constexpr int width = 64;
    constexpr int height = 36;
    constexpr int max_iterations = 256;
    constexpr double zoom = 1e4;
    constexpr double center_x = -0.743643887037158704752191506114774;
    constexpr double center_y = 0.131825904205311970493132056385139;
    constexpr int region_x = 5;
    constexpr int region_y = 3;
    constexpr int region_width = 13;
    constexpr int region_height = 7;
    const std::array<Mandelbrot::Precision, 3> precisions = {
        Mandelbrot::Precision::Float32,
        Mandelbrot::Precision::DoubleSingle,
        Mandelbrot::Precision::Float64,
    };
    for (const Mandelbrot::Precision precision : precisions) {
        if (precision == Mandelbrot::Precision::Float64 && !backend.supports_fp64()) {
            continue;
        }
        Mandelbrot gpu(width, height, max_iterations, 2);
        gpu.set_precision(precision);
        gpu.set_pixel_order(Mandelbrot::PixelOrder::Rgb);
        gpu.setView(zoom, center_x, center_y);
        gpu.set_backend(&backend);
        const Frame full = render(gpu, true, false);
        CHECK(!gpu.backend_failed());
        gpu.set_backend(&backend);
        std::vector<std::uint8_t> region(
            static_cast<std::size_t>(region_width) * region_height * 3);
        gpu.generate_region({
            .x = region_x,
            .y = region_y,
            .width = region_width,
            .height = region_height,
            .bgr = region.data(),
            .bgr_stride = static_cast<std::size_t>(region_width) * 3,
        });
        CHECK(!gpu.backend_failed());
        std::size_t differences = 0;
        for (int row = 0; row < region_height; ++row) {
            for (int col = 0; col < region_width; ++col) {
                const std::size_t dst =
                    (static_cast<std::size_t>(row) * region_width + col) * 3;
                const std::size_t src =
                    (static_cast<std::size_t>(row + region_y) * gpu.storage_width() +
                     col + region_x) * 3;
                for (int channel = 0; channel < 3; ++channel) {
                    differences += region[dst + channel] != full.colors[src + channel] ? 1 : 0;
                }
            }
        }
        std::printf("region %s: %zu channel differences\n",
                    precision == Mandelbrot::Precision::Float32
                        ? "float32"
                        : (precision == Mandelbrot::Precision::DoubleSingle
                               ? "double-single"
                               : "float64"),
                    differences);
        CHECK(differences == 0);
    }
    return true;
}

auto test_perturbation_backend(RenderBackend& backend) -> bool {
    if (!backend.supports_perturbation()) {
        std::printf("skipping BLA: backend does not support perturbation\n");
        return true;
    }
    constexpr int width = 64;
    constexpr int height = 64;
    constexpr int max_iterations = 256;
    const auto orbit = make_period_two_orbit(max_iterations);
    for (const double zoom : {1e14, 1e16}) {
        const auto table = mandelbrot::build_bla_table(*orbit, 3.0 / zoom, 1e-4);
        CHECK(table != nullptr);
        CHECK(table->max_length > 1);
        Mandelbrot cpu(width, height, max_iterations, 2);
        Mandelbrot gpu(width, height, max_iterations, 2);
        for (Mandelbrot* mandelbrot : {&cpu, &gpu}) {
            mandelbrot->set_reference_orbit(orbit);
            mandelbrot->set_bla_table(table);
            mandelbrot->set_perturbation_enabled(true);
            mandelbrot->setView(zoom, 0.0, 1.0);
        }
        CHECK(cpu.set_perturbation_kernel("bla-scalar"));
        CHECK(gpu.set_perturbation_kernel("bla"));
        gpu.set_gpu_perturbation_enabled(true);
        gpu.set_backend(&backend);
        std::printf("BLA zoom %g:\n", zoom);
        const Frame reference = render(cpu, false, true);
        const Frame actual = render(gpu, false, true);
        CHECK(!gpu.perturbation_backend_failed());
        CHECK(compare(reference, actual, cpu.storage_width(), height));

        const mandelbrot::ColorSettings smooth_color = make_smooth_color_settings();
        cpu.set_color_settings(smooth_color);
        gpu.set_color_settings(smooth_color);
        const Frame smooth_reference = render(cpu, true, true);
        const Frame smooth_actual = render(gpu, true, true);
        CHECK(!gpu.perturbation_backend_failed());
        CHECK(compare(smooth_reference, smooth_actual, cpu.storage_width(), height));
        cpu.set_color_settings(mandelbrot::ColorSettings{});
        gpu.set_color_settings(mandelbrot::ColorSettings{});

        const auto approximation =
            mandelbrot::build_series_approximation(*orbit, 3.0 / zoom, 6, 1e-8);
        CHECK(approximation != nullptr);
        CHECK(approximation->skip_iterations >= 32);
        CHECK(approximation->skip_iterations < max_iterations);
        Mandelbrot cpu_sa(width, height, max_iterations, 2);
        Mandelbrot gpu_sa(width, height, max_iterations, 2);
        for (Mandelbrot* mandelbrot : {&cpu_sa, &gpu_sa}) {
            mandelbrot->set_reference_orbit(orbit);
            mandelbrot->set_bla_table(table);
            mandelbrot->set_series_approximation(approximation);
            mandelbrot->set_perturbation_enabled(true);
            mandelbrot->setView(zoom, 0.0, 1.0);
        }
        CHECK(cpu_sa.set_perturbation_kernel("bla-scalar"));
        CHECK(gpu_sa.set_perturbation_kernel("bla"));
        gpu_sa.set_gpu_perturbation_enabled(true);
        gpu_sa.set_backend(&backend);
        std::printf("BLA+SA zoom %g (skip %d):\n", zoom, approximation->skip_iterations);
        const Frame reference_sa = render(cpu_sa, false, true);
        const Frame actual_sa = render(gpu_sa, false, true);
        CHECK(!gpu_sa.perturbation_backend_failed());
        CHECK(compare(reference_sa, actual_sa, cpu_sa.storage_width(), height));

        cpu_sa.set_color_settings(smooth_color);
        gpu_sa.set_color_settings(smooth_color);
        const Frame smooth_sa_reference = render(cpu_sa, true, true);
        const Frame smooth_sa_actual = render(gpu_sa, true, true);
        CHECK(!gpu_sa.perturbation_backend_failed());
        CHECK(compare(smooth_sa_reference, smooth_sa_actual, cpu_sa.storage_width(), height));
    }
    return test_multi_reference_backend(backend);
}

auto test_smooth_color_backend(RenderBackend& backend) -> bool {
    constexpr int width = 96;
    constexpr int height = 64;
    constexpr int max_iterations = 128;
    mandelbrot::ColorSettings color;
    color.palette = "custom";
    std::string parse_error;
    if (!mandelbrot::parse_palette_stops("#000000@0,#FF0000@0.25,#FFFFFF@1",
                                          color.stops, parse_error)) {
        std::fprintf(stderr, "could not parse test palette stops: %s\n",
                     parse_error.c_str());
        return false;
    }
    color.cycle = 32;
    color.smooth = true;
    color.interior_color = {0x10, 0x20, 0x30};

    Mandelbrot cpu(width, height, max_iterations, 2);
    Mandelbrot gpu(width, height, max_iterations, 2);
    cpu.setView(1.0, -0.5, 0.0);
    gpu.setView(1.0, -0.5, 0.0);
    gpu.set_backend(&backend);
    cpu.set_color_settings(color);
    gpu.set_color_settings(color);
    const Frame reference = render(cpu, true, true);
    const Frame actual = render(gpu, true, true);

    const std::size_t pixels = static_cast<std::size_t>(width) * height;
    if (!reference.iterations.empty() && !actual.iterations.empty()) {
        std::size_t differences = 0;
        for (std::size_t index = 0; index < pixels; ++index) {
            differences += reference.iterations[index] != actual.iterations[index] ? 1 : 0;
        }
        if (differences > std::max<std::size_t>(1, pixels / 1000)) {
            std::fprintf(stderr, "GPU/CPU smooth iteration mismatch: %zu / %zu pixels\n",
                         differences, pixels);
            return false;
        }
    }
    if (!reference.colors.empty() && !actual.colors.empty()) {
        std::size_t differing_pixels = 0;
        int max_channel_delta = 0;
        for (std::size_t index = 0; index < pixels; ++index) {
            const std::size_t offset = index * 3;
            bool differs = false;
            for (int channel = 0; channel < 3; ++channel) {
                const int delta =
                    std::abs(static_cast<int>(reference.colors[offset + static_cast<std::size_t>(channel)]) -
                             static_cast<int>(actual.colors[offset + static_cast<std::size_t>(channel)]));
                max_channel_delta = std::max(max_channel_delta, delta);
                differs = differs || delta != 0;
            }
            differing_pixels += differs ? 1 : 0;
        }
        std::printf("  smooth color max channel delta: %d, differing pixels: %zu / %zu\n",
                    max_channel_delta, differing_pixels, pixels);
        if (max_channel_delta > 2 || differing_pixels > pixels / 10) {
            std::fprintf(stderr, "GPU/CPU smooth color mismatch\n");
            return false;
        }
    }
    const std::size_t center =
        (static_cast<std::size_t>(height / 2) * static_cast<std::size_t>(cpu.storage_width()) +
         static_cast<std::size_t>(width / 2)) * 3;
    if (reference.colors.size() <= center + 2 || actual.colors.size() <= center + 2 ||
        reference.colors[center] != 0x30 || reference.colors[center + 1] != 0x20 ||
        reference.colors[center + 2] != 0x10 ||
        actual.colors[center] != reference.colors[center] ||
        actual.colors[center + 1] != reference.colors[center + 1] ||
        actual.colors[center + 2] != reference.colors[center + 2]) {
        std::fprintf(stderr, "smooth interior color mismatch\n");
        return false;
    }
    return true;
}

auto test_backend(RenderBackend& backend) -> bool {
    std::printf("%s device: %s (fp64 %s)\n", backend.name(), backend.device_name(),
                backend.supports_fp64() ? "supported" : "unsupported");

    constexpr int width = 320;
    constexpr int height = 240;
    constexpr int max_iterations = 300;
    constexpr double center_x = -0.743643887037158704752191506114774;
    constexpr double center_y = 0.131825904205311970493132056385139;
    const std::array<double, 4> zooms = {0.8, 100.0, 10000.0, 1000000.0};

    for (const bool single : {true, false}) {
        if (!single && !backend.supports_fp64()) {
            std::printf("skipping float64: device has no FP64 support\n");
            continue;
        }
        std::printf("%s:\n", single ? "float32" : "float64");
        Mandelbrot cpu(width, height, max_iterations, 2);
        Mandelbrot gpu(width, height, max_iterations, 2);
        gpu.set_backend(&backend);
        cpu.set_precision(single ? Mandelbrot::Precision::Float32 : Mandelbrot::Precision::Float64);
        gpu.set_precision(single ? Mandelbrot::Precision::Float32 : Mandelbrot::Precision::Float64);

        for (const double zoom : zooms) {
            std::printf(" zoom %g\n", zoom);
            cpu.setView(zoom, center_x, center_y);
            gpu.setView(zoom, center_x, center_y);
            const Frame reference = render(cpu, true, true);
            const Frame actual = render(gpu, true, true);
            CHECK(compare(reference, actual, cpu.storage_width(), height));
        }

        // The color map is rebuilt on pixel-order changes and uploaded again.
        cpu.set_pixel_order(Mandelbrot::PixelOrder::Rgb);
        gpu.set_pixel_order(Mandelbrot::PixelOrder::Rgb);
        cpu.setView(1.0, -0.5, 0.0);
        gpu.setView(1.0, -0.5, 0.0);
        CHECK(compare(render(cpu, true, true), render(gpu, true, true), cpu.storage_width(), height));
        cpu.set_pixel_order(Mandelbrot::PixelOrder::Bgr);
        gpu.set_pixel_order(Mandelbrot::PixelOrder::Bgr);

        // Iterations-only output must work without a color target.
        cpu.setView(1.0, 0.0, 0.0);
        gpu.setView(1.0, 0.0, 0.0);
        const Frame reference_iterations = render(cpu, false, true);
        const Frame actual_iterations = render(gpu, false, true);
        CHECK(compare(reference_iterations, actual_iterations, cpu.storage_width(), height));
        CHECK(reference_iterations.iterations[(height / 2) * cpu.storage_width() + cpu.storage_width() / 2] ==
              max_iterations);

        // A caller-provided stride wider than the storage width must be honoured.
        const int wide_stride = (gpu.storage_width() + 16) * 3;
        std::vector<std::uint8_t> wide(static_cast<std::size_t>(height) * wide_stride, 0xCD);
        gpu.generate_frame({.bgr=wide.data(), .bgr_stride=static_cast<std::size_t>(wide_stride)});
        const Frame narrow = render(gpu, true, false);
        bool same_valid_region = true;
        for (int row = 0; row < height; ++row) {
            for (int column = 0; column < gpu.storage_width() * 3; ++column) {
                same_valid_region = same_valid_region &&
                                    wide[static_cast<std::size_t>(row) * wide_stride + column] ==
                                        narrow.colors[static_cast<std::size_t>(row) * gpu.storage_width() * 3 + column];
            }
        }
        CHECK(same_valid_region);
    }
    if (!test_direct_double_single_backend(backend)) {
        return false;
    }
    if (!test_region_backend(backend)) {
        return false;
    }
    if (!test_smooth_color_backend(backend)) {
        return false;
    }
    if (!test_perturbation_backend(backend)) {
        return false;
    }
    return true;
}

} // namespace

namespace {

auto set_tile_rows_env(const char* value) -> void {
#if defined(_WIN32)
    _putenv_s("MB_GPU_TILE_ROWS", value);
#else
    if (value[0] == '\0') {
        unsetenv("MB_GPU_TILE_ROWS");
    } else {
        setenv("MB_GPU_TILE_ROWS", value, 1);
    }
#endif
}

} // namespace

auto main() -> int {
    int tested = 0;
    std::string error;
#ifdef MANDELBROT_EXPLORER_WITH_GPU
    {
        bool available = false;
        {
            const std::unique_ptr<VulkanBackend> backend = VulkanBackend::create_with_error(-1, error);
            if (backend) {
                if (!test_backend(*backend)) {
                    return 1;
                }
                available = true;
            }
        }
        if (!available) {
            std::printf("skipping Vulkan backend: %s\n", error.c_str());
        } else {
            // Force 8-row bands to exercise the tiled upload/dispatch/readback path.
            set_tile_rows_env("7");
            const std::unique_ptr<VulkanBackend> banded = VulkanBackend::create_with_error(-1, error);
            set_tile_rows_env("");
            if (!banded || !test_backend(*banded)) {
                return 1;
            }
            ++tested;
        }
    }
    error.clear();
#endif
#ifdef MANDELBROT_EXPLORER_WITH_CUDA
    {
        bool available = false;
        {
            const std::unique_ptr<CudaBackend> backend = CudaBackend::create_with_error(-1, error);
            if (backend) {
                if (!test_backend(*backend)) {
                    return 1;
                }
                available = true;
            }
        }
        if (!available) {
            std::printf("skipping CUDA backend: %s\n", error.c_str());
        } else {
            set_tile_rows_env("7");
            const std::unique_ptr<CudaBackend> banded = CudaBackend::create_with_error(-1, error);
            set_tile_rows_env("");
            if (!banded || !test_backend(*banded)) {
                return 1;
            }
            ++tested;
        }
    }
#endif
    if (tested == 0) {
        std::printf("no GPU backend available\n");
        return 3;
    }
    std::printf("gpu backend OK\n");
    return 0;
}
