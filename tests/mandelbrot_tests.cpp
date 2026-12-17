#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
#include <opencv2/core.hpp>
#include "BackendSelection.h"
#include "CommandLine.h"
#include "ConfigFile.h"
#include "ExitStatus.h"
#include "GpuPolicy.h"
#include "Mandelbrot.h"
#include "MandelbrotOpenCV.h"
#include "MandelbrotKernel.h"
#include "ThreadPool.h"
#include "VideoCodec.h"

// Always-on check: unlike CHECK(), it fires even with NDEBUG defined, so the
// tests cannot silently become no-ops in a Release build.
#define CHECK(condition)                                                                        \
    do {                                                                                        \
        if (!(condition)) {                                                                     \
            std::fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__); \
            std::abort();                                                                       \
        }                                                                                       \
    } while (false)

namespace {

auto parse(std::vector<std::string>& storage, RenderConfig& config) -> std::optional<ExitStatus> {
    std::vector<char*> argv;
    argv.reserve(storage.size());
    for (auto& argument : storage) {
        argv.push_back(argument.data());
    }
    return parse_command_line({argv.data(), argv.size()}, config);
}

// Escape-time checks for two known points, independent of the color map: the
// color entries encode the iteration count.
void test_known_point_iterations() {
    constexpr int max_iterations = 128;
    const double real_parts[2] = {0.0, 1.0};
    const float real_parts_f32[2] = {0.0F, 1.0F};
    std::vector<std::array<uint8_t, 3>> color_map(max_iterations + 1);
    for (int iter = 0; iter <= max_iterations; ++iter) {
        color_map[iter] = {static_cast<uint8_t>(iter & 0xFF),
                           static_cast<uint8_t>((iter >> 8) & 0xFF),
                           static_cast<uint8_t>((iter >> 16) & 0xFF)};
    }
    const auto iteration_at = [](const std::vector<uint8_t>& buffer, int index) -> int {
        return static_cast<int>(buffer[index * 3]) |
               (static_cast<int>(buffer[index * 3 + 1]) << 8) |
               (static_cast<int>(buffer[index * 3 + 2]) << 16);
    };

    std::vector<uint8_t> buffer(2 * 3);
    const RowContext context{.r_data=real_parts, .ci=0.0, .row_ptr=buffer.data(), .x_begin=0, .x_end=2, .max_iterations=max_iterations, .color_map=color_map.data()};
    render_row_scalar(context);
    CHECK(iteration_at(buffer, 0) == max_iterations); // (0,0) is inside the set
    CHECK(iteration_at(buffer, 1) > 0);               // (1,0) escapes
    CHECK(iteration_at(buffer, 1) < 10);              // ... quickly

    std::vector<uint8_t> buffer_f32(2 * 3);
    const RowContextF context_f32{.r_data=real_parts_f32, .ci=0.0F, .row_ptr=buffer_f32.data(), .x_begin=0, .x_end=2, .max_iterations=max_iterations, .color_map=color_map.data()};
    render_row_scalar_f32(context_f32);
    CHECK(buffer_f32 == buffer);
}

void test_mandelbrot_known_points() {
    Mandelbrot mandelbrot(16, 16, 64);
    mandelbrot.setView(1.0, 0.0, 0.0);
    cv::Mat image = generate_mat(mandelbrot);
    CHECK(image.cols == 16 && image.rows == 16);
    CHECK(image.at<cv::Vec3b>(8, 8) == cv::Vec3b(0, 0, 0)); // (0,0) is in the set; interior is black
}

void test_crop_to_requested_width() {
    Mandelbrot mandelbrot(17, 16, 64);
    cv::Mat image = generate_mat(mandelbrot);
    CHECK(image.cols == 17 && image.rows == 16);
}

void test_schedule_equivalence() {
    Mandelbrot tiled(256, 32, 64);
    Mandelbrot per_row(256, 32, 64);
    tiled.setView(1.5, -0.5, 0.0);
    per_row.setView(1.5, -0.5, 0.0);
    tiled.set_schedule(Mandelbrot::Schedule::Tiled);
    per_row.set_schedule(Mandelbrot::Schedule::PerRow);
    const cv::Mat a = generate_mat(tiled);
    const cv::Mat b = generate_mat(per_row);
    CHECK(a.size() == b.size());
    CHECK(cv::norm(a, b, cv::NORM_INF) == 0.0);
}

void test_thread_pool() {
    ThreadPool pool(8);
    std::atomic<int> count{0};
    for (int i = 0; i < 100; ++i) {
        pool.enqueue([&count] { ++count; });
    }
    pool.wait_all_idle();
    CHECK(count == 100);
}

void test_kernel_selection() {
    const KernelSelection selection = select_kernel();
    CHECK(selection.function != nullptr);
    CHECK(selection.function_f32 != nullptr);
    CHECK(selection.name != nullptr);
    // The scalar kernel is always available; "auto" resolves to the best kernel
    // for this CPU; unknown names are rejected.
    CHECK(find_kernel("scalar").function != nullptr);
    CHECK(find_kernel("scalar").function_f32 != nullptr);
    CHECK(find_kernel("auto").function != nullptr);
    CHECK(find_kernel("auto").function_f32 != nullptr);
    CHECK(find_kernel("bogus").function == nullptr);
    CHECK(find_kernel("bogus").function_f32 == nullptr);
    Mandelbrot mandelbrot(8, 8, 16);
    CHECK(mandelbrot.kernel_name() != nullptr);
    CHECK(mandelbrot.set_kernel("scalar"));
    CHECK(!mandelbrot.set_kernel("bogus"));
}

void test_command_line_success() {
    RenderConfig config;
    CHECK(config.kernel == "auto"); // default
    CHECK(config.precision == "float64"); // default
    CHECK(config.backend == "auto"); // default: try GPU, fall back to CPU
    CHECK(config.codec == "mp4v");
    CHECK(config.quality == -1);
    CHECK(config.perturbation_threshold_ulps == 4.0); // default
    CHECK(config.animation.easing == mandelbrot::ZoomEasing::Smoothstep); // default
    CHECK(!config.force_direct);
    CHECK(!config.gpu_bla);
    std::vector<std::string> args = {"prog", "--size", "100x50", "--maxiter", "10", "--fps", "2", "--duration", "3", "-o", "out.mp4", "--kernel", "scalar", "--precision", "float32", "--backend", "gpu", "--threads", "3", "--codec", "h264", "--quality", "80", "--center", "-0.5,0.5", "--start-zoom", "2", "--end-zoom", "1024", "--easing", "linear", "--perturbation-threshold", "8", "--force-direct", "--gpu-bla", "--palette", "classic"};
    auto result = parse(args, config);
    CHECK(!result.has_value());
    CHECK(config.kernel == "scalar");
    CHECK(config.precision == "float32");
    CHECK(config.backend == "gpu");
    CHECK(config.threads == 3);
    CHECK(config.codec == "h264");
    CHECK(config.quality == 80);
    CHECK(config.width == 100);
    CHECK(config.height == 50);
    CHECK(config.max_iterations == 10);
    CHECK(config.fps == 2.0);
    CHECK(config.duration_seconds == 3.0);
    CHECK(config.output_file == "out.mp4");
    CHECK(config.animation.center_x == -0.5);
    CHECK(config.animation.center_y == 0.5);
    CHECK(config.center_x_text == "-0.5");
    CHECK(config.center_y_text == "0.5");
    CHECK(config.animation.start_zoom == 2.0);
    CHECK(config.animation.end_zoom == 1024.0);
    CHECK(config.animation.easing == mandelbrot::ZoomEasing::Linear);
    CHECK(config.perturbation_threshold_ulps == 8.0);
    CHECK(config.force_direct);
    CHECK(config.gpu_bla);
    CHECK(config.color.palette == "classic");

    // double-single (and its short alias) is accepted and normalised; palettes
    // are validated.
    RenderConfig ds_config;
    std::vector<std::string> ds_args = {"prog", "--precision", "ds", "--palette", "grayscale"};
    CHECK(!parse(ds_args, ds_config).has_value());
    CHECK(ds_config.precision == "double-single");
    CHECK(ds_config.color.palette == "grayscale");

    RenderConfig bad_palette;
    std::vector<std::string> bad_palette_args = {"prog", "--palette", "rainbow"};
    const auto bad_result = parse(bad_palette_args, bad_palette);
    CHECK(bad_result.has_value());
    CHECK(*bad_result == ExitStatus::InvalidArgument);

    RenderConfig bad_precision;
    std::vector<std::string> bad_precision_args = {"prog", "--precision", "float16"};
    const auto bad_precision_result = parse(bad_precision_args, bad_precision);
    CHECK(bad_precision_result.has_value());
    CHECK(*bad_precision_result == ExitStatus::InvalidArgument);

    RenderConfig bad_easing;
    std::vector<std::string> bad_easing_args = {"prog", "--easing", "bounce"};
    const auto bad_easing_result = parse(bad_easing_args, bad_easing);
    CHECK(bad_easing_result.has_value());
    CHECK(*bad_easing_result == ExitStatus::InvalidArgument);
    CHECK(bad_easing.animation.easing == mandelbrot::ZoomEasing::Smoothstep);

    RenderConfig color_config;
    std::vector<std::string> color_args = {
        "prog", "--palette-stops", "#000000@0,#ff0000@0.25,#ffffff@1",
        "--palette-cycle", "24", "--smooth-color", "--interior-color", "#102030"};
    CHECK(!parse(color_args, color_config).has_value());
    CHECK(color_config.color.palette == "custom");
    CHECK(color_config.color.stops.size() == 3);
    CHECK(color_config.color.stops[1].position == 0.25);
    CHECK(color_config.color.cycle == 24);
    CHECK(color_config.color.smooth);
    CHECK((color_config.color.interior_color ==
           std::array<std::uint8_t, 3>{0x10, 0x20, 0x30}));

    RenderConfig bad_stops;
    std::vector<std::string> bad_stops_args = {
        "prog", "--palette-stops", "#000000,#ff0000@0.25"};
    const auto bad_stops_result = parse(bad_stops_args, bad_stops);
    CHECK(bad_stops_result.has_value());
    CHECK(*bad_stops_result == ExitStatus::InvalidArgument);
    RenderConfig bad_interior;
    std::vector<std::string> bad_interior_args = {"prog", "--interior-color", "red"};
    const auto bad_interior_result = parse(bad_interior_args, bad_interior);
    CHECK(bad_interior_result.has_value());
    CHECK(*bad_interior_result == ExitStatus::InvalidArgument);
}

void test_unified_config() {
    const std::string path = "cli_config_test.toml";
    std::remove(path.c_str());
    RenderConfig source;
    source.width = 320;
    source.height = 240;
    source.max_iterations = 77;
    source.threads = 2;
    source.backend = "cpu";
    source.precision = "float32";
    source.kernel = "scalar";
    source.device = 1;
    source.color.palette = "custom";
    source.color.stops = {{{0, 0, 0}, 0.0},
                          {{255, 0, 0}, 0.25},
                          {{255, 255, 255}, 1.0}};
    source.color.cycle = 16;
    source.color.smooth = true;
    source.color.interior_color = {0x12, 0x34, 0x56};
    source.gpu_bla = true;
    source.multi_reference = false;
    source.perturbation_threshold_ulps = 12.5;
    source.animation.center_x = -0.75;
    source.animation.center_y = 0.1;
    source.center_x_text = "-0.7500000000000000";
    source.center_y_text = "0.1000000000000000";
    source.animation.start_zoom = 2.0;
    source.animation.end_zoom = 1024.0;
    source.animation.easing = mandelbrot::ZoomEasing::Linear;
    source.fps = 24.0;
    source.duration_seconds = 3.5;
    source.output_file = "out file.mp4";
    source.frame_times_file = "times.csv";
    source.codec = "h264";
    source.quality = 81;
    source.force_direct = true;

    const mandelbrot::RenderJobConfig job = render_job_from_render_config(source);
    std::string error;
    CHECK(mandelbrot::save_render_job_config(path, job, error));
    CHECK(error.empty());

    RenderConfig imported;
    imported.kernel = "neon";
    imported.output_file = "should_be_overridden.mp4";
    std::vector<std::string> args = {"prog", "-o", "override.mp4", "--config", path,
                                     "--maxiter", "88"};
    const auto result = parse(args, imported);
    CHECK(!result.has_value());
    CHECK(imported.width == 320 && imported.height == 240);
    CHECK(imported.max_iterations == 88); // explicit CLI option overrides the file
    CHECK(imported.threads == 2);
    CHECK(imported.backend == "cpu");
    CHECK(imported.precision == "float32");
    CHECK(imported.kernel == "scalar");
    CHECK(imported.device == 1);
    CHECK(imported.color.palette == "custom");
    CHECK(imported.color.stops.size() == 3);
    CHECK((imported.color.stops[1].rgb ==
           std::array<std::uint8_t, 3>{255, 0, 0}));
    CHECK(imported.color.stops[1].position == 0.25);
    CHECK(imported.color.cycle == 16);
    CHECK(imported.color.smooth);
    CHECK(imported.color.interior_color ==
          (std::array<std::uint8_t, 3>{0x12, 0x34, 0x56}));
    CHECK(imported.gpu_bla);
    CHECK(!imported.multi_reference);
    CHECK(imported.perturbation_threshold_ulps == 12.5);
    CHECK(imported.animation.center_x == -0.75);
    CHECK(imported.animation.center_y == 0.1);
    CHECK(imported.center_x_text == "-0.7500000000000000");
    CHECK(imported.center_y_text == "0.1000000000000000");
    CHECK(imported.animation.start_zoom == 2.0);
    CHECK(imported.animation.end_zoom == 1024.0);
    CHECK(imported.animation.easing == mandelbrot::ZoomEasing::Linear);
    CHECK(imported.fps == 24.0);
    CHECK(imported.duration_seconds == 3.5);
    CHECK(imported.output_file == "override.mp4");
    CHECK(imported.frame_times_file == "times.csv");
    CHECK(imported.codec == "h264");
    CHECK(imported.quality == 81);
    CHECK(imported.force_direct);

    // A preview config is a superset; importing it uses the export resolution
    // and video export fields, not the preview viewport dimensions.
    const std::string preview_style = "cli_config_preview_style.toml";
    {
        std::ofstream file(preview_style, std::ios::binary | std::ios::trunc);
        file << "version = 1\n"
                "[export]\nwidth = 1280\nheight = 720\n"
                "video_output = \"preview_export.mp4\"\n"
                "codec = \"h265\"\nquality = 73\n"
                "[animation]\nfps = 30\nduration = 2.5\n";
    }
    RenderConfig from_preview;
    std::vector<std::string> preview_args = {"prog", "--config", preview_style};
    CHECK(!parse(preview_args, from_preview).has_value());
    CHECK(from_preview.width == 1280 && from_preview.height == 720);
    CHECK(from_preview.fps == 30.0);
    CHECK(from_preview.duration_seconds == 2.5);
    CHECK(from_preview.output_file == "preview_export.mp4");
    CHECK(from_preview.codec == "h265");
    CHECK(from_preview.quality == 73);
    std::remove(preview_style.c_str());

    // Malformed, missing and invalid config files fail with InvalidArgument.
    RenderConfig missing;
    std::vector<std::string> missing_args = {"prog", "--config",
                                             "no_such_config_test.toml"};
    const auto missing_result = parse(missing_args, missing);
    CHECK(missing_result.has_value());
    CHECK(*missing_result == ExitStatus::InvalidArgument);

    const std::string bad_path = "cli_config_bad_test.toml";
    {
        std::ofstream file(bad_path, std::ios::binary | std::ios::trunc);
        file << "version = 1\n[animation]\neasing = \"bounce\"\n";
    }
    RenderConfig bad_config;
    std::vector<std::string> bad_args = {"prog", "--config", bad_path};
    const auto bad_result = parse(bad_args, bad_config);
    CHECK(bad_result.has_value());
    CHECK(*bad_result == ExitStatus::InvalidArgument);

    {
        std::ofstream file(bad_path, std::ios::binary | std::ios::trunc);
        file << "version = 1\n[export]\nwidth = 0\n";
    }
    const auto bad_width_result = parse(bad_args, bad_config);
    CHECK(bad_width_result.has_value());
    CHECK(*bad_width_result == ExitStatus::InvalidArgument);
    std::remove(bad_path.c_str());

    // --export-config records the target path after resolving the options.
    RenderConfig export_config;
    std::vector<std::string> export_args = {"prog", "--export-config", "chosen.toml",
                                            "--size", "64x32", "--easing", "linear"};
    CHECK(!parse(export_args, export_config).has_value());
    CHECK(export_config.export_config_file == "chosen.toml");
    CHECK(export_config.width == 64 && export_config.height == 32);
    CHECK(export_config.animation.easing == mandelbrot::ZoomEasing::Linear);
    std::remove(path.c_str());
}

void test_command_line_high_precision_center_text() {
    const std::string x = "-0.743643887037158704752191506114774";
    const std::string y = "0.131825904205311970493132056385139";
    RenderConfig config;
    std::vector<std::string> args = {"prog", "--center", x + "," + y};
    const auto result = parse(args, config);
    CHECK(!result.has_value());
    CHECK(config.center_x_text == x);
    CHECK(config.center_y_text == y);
    CHECK(config.animation.center_x == std::stod(x));
    CHECK(config.animation.center_y == std::stod(y));
}

void test_command_line_help() {
    RenderConfig config;
    std::vector<std::string> args = {"prog", "--help"};
    auto result = parse(args, config);
    CHECK(result.has_value() && *result == ExitStatus::Success);
}

void test_command_line_version() {
    RenderConfig config;
    std::vector<std::string> args = {"prog", "-v"};
    auto result = parse(args, config);
    CHECK(result.has_value() && *result == ExitStatus::Success);

    args = {"prog", "--version"};
    result = parse(args, config);
    CHECK(result.has_value() && *result == ExitStatus::Success);
}

void test_command_line_errors() {
    const std::vector<std::vector<std::string>> invalid = {
        {"prog", "--size", "0x0"},
        {"prog", "--size", "1920"},
        {"prog", "--size", "1920x"},
        {"prog", "--size", "1920x1080x5"},
        {"prog", "--width", "-5"},
        {"prog", "--fps", "0"},
        {"prog", "--fps", "nan"},
        {"prog", "--fps", "abc"},
        {"prog", "--duration", "-1"},
        {"prog", "--duration", "abc"},
        {"prog", "--maxiter", "abc"},
        {"prog", "-o", ""},
        {"prog", "--width"},
        {"prog", "--duration"},
        {"prog", "--unknown"},
        {"prog", "--fps", "0.1", "--duration", "1"},
        {"prog", "--width", "32769"},
        {"prog", "--height", "0"},
        {"prog", "--maxiter", "0"},
        {"prog", "--maxiter", "1000001"},
        {"prog", "--fps", "1001"},
        {"prog", "--fps", "0.0005"},
        {"prog", "--duration", "86401"},
        {"prog", "--duration", "0.0005"},
        {"prog", "--size", "1920X1080"},
        {"prog", "--size", "32769x1080"},
        {"prog", "--size", "10x-10"},
        {"prog", "--width", "abc"},
        {"prog", "--kernel", "bogus"},
        {"prog", "--precision", "bogus"},
        {"prog", "--precision", "float16"},
        {"prog", "--backend", "bogus"},
        {"prog", "--threads", "-1"},
        {"prog", "--threads", "abc"},
        {"prog", "--threads", "1025"},
        {"prog", "--center", "1"},
        {"prog", "--center", ",0.5"},
        {"prog", "--center", "0.5,"},
        {"prog", "--center", "0.5,0.5,0.5"},
        {"prog", "--center", "a,b"},
        {"prog", "--center", "11,0"},
        {"prog", "--center", "0,-11"},
        {"prog", "--start-zoom", "0"},
        {"prog", "--start-zoom", "-1"},
        {"prog", "--start-zoom", "abc"},
        {"prog", "--start-zoom", "2e300"},
        {"prog", "--end-zoom", "0"},
        {"prog", "--end-zoom", "nan"},
        {"prog", "--end-zoom", "2e300"},
        {"prog", "--codec", "bogus"},
        {"prog", "--quality", "101"},
        {"prog", "--quality", "-1"},
        {"prog", "--quality", "abc"},
        {"prog", "--perturbation-threshold", "0"},
        {"prog", "--perturbation-threshold", "abc"},
        {"prog", "--perturbation-threshold", "1e10"}
    };
    for (const auto& args : invalid) {
        RenderConfig config;
        std::vector<std::string> mutable_args = args;
        auto result = parse(mutable_args, config);
        CHECK(result.has_value() && *result == ExitStatus::InvalidArgument);
    }
}

void test_command_line_boundaries_accepted() {
    const std::vector<std::vector<std::string>> valid = {
        {"prog", "--size", "32768x1", "--maxiter", "1000000", "--fps", "1000", "--duration", "86400"},
        {"prog", "--size", "1x32768", "--fps", "0.001", "--duration", "2000"},
        {"prog", "--maxiter", "1"},
        {"prog", "--width", "32768"},
        {"prog", "--height", "32768"},
        {"prog", "--kernel", "auto"},
        {"prog", "--precision", "float64"},
        {"prog", "--precision", "float32"},
        {"prog", "--precision", "double-single"},
        {"prog", "--precision", "ds"},
        {"prog", "--palette", "blackbody"},
        {"prog", "--palette", "grayscale"},
        {"prog", "--palette", "classic"},
        {"prog", "--backend", "cpu"},
        {"prog", "--backend", "gpu"},
        {"prog", "--backend", "vulkan"},
        {"prog", "--backend", "cuda"},
        {"prog", "--backend", "auto"},
        {"prog", "--threads", "0"},
        {"prog", "--threads", "1024"},
        {"prog", "--codec", "mp4v"},
        {"prog", "--codec", "mjpg"},
        {"prog", "--quality", "0"},
        {"prog", "--quality", "100"},
        {"prog", "--center", "-10,-10"},
        {"prog", "--center", "10,10"},
        {"prog", "--start-zoom", "1e-12"},
        {"prog", "--start-zoom", "1e12"},
        {"prog", "--start-zoom", "1e300", "--end-zoom", "1e300"},
        {"prog", "--end-zoom", "1e-12"},
        {"prog", "--end-zoom", "1e12"},
        {"prog", "--end-zoom", "1e300"},
        {"prog", "--perturbation-threshold", "1"},
        {"prog", "--perturbation-threshold", "1e9"}
    };
    for (const auto& args : valid) {
        RenderConfig config;
        std::vector<std::string> mutable_args = args;
        auto result = parse(mutable_args, config);
        CHECK(!result.has_value());
    }
}

// The zoom animation interpolates exponentially between start and end zoom
// with a selectable easing curve: smoothstep by default or linear with a
// constant per-frame zoom ratio. The first frame is start_zoom, the last frame
// is exactly end_zoom (or the historical depth factor when end_zoom is not
// set), and single-frame sequences stay at start_zoom.
void test_zoom_animation() {
    const auto close = [](double a, double b, double tolerance) {
        return std::abs(a - b) <= tolerance * std::max(1.0, std::abs(b));
    };

    const mandelbrot::ZoomAnimation custom{.center_x=0.25, .center_y=-0.5,
                                           .start_zoom=1.0, .end_zoom=100.0};
    CHECK(mandelbrot::animation_zoom(0, 60, custom) == 1.0);
    CHECK(close(mandelbrot::animation_zoom(59, 60, custom), 100.0, 1e-9));

    double previous = mandelbrot::animation_zoom(0, 60, custom);
    for (int frame = 1; frame < 60; ++frame) {
        const double zoom = mandelbrot::animation_zoom(frame, 60, custom);
        CHECK(zoom > previous);
        previous = zoom;
    }

    // start_zoom == end_zoom renders a static view.
    const mandelbrot::ZoomAnimation static_view{.start_zoom=3.0, .end_zoom=3.0};
    CHECK(mandelbrot::animation_zoom(0, 10, static_view) == 3.0);
    CHECK(mandelbrot::animation_zoom(9, 10, static_view) == 3.0);

    // Zooming out is supported.
    const mandelbrot::ZoomAnimation zoom_out{.start_zoom=10.0, .end_zoom=1.0};
    CHECK(close(mandelbrot::animation_zoom(99, 100, zoom_out), 1.0, 1e-9));

    // A single frame stays at start_zoom, and an unset end_zoom keeps the
    // historical depth factor.
    CHECK(mandelbrot::animation_zoom(0, 1, custom) == 1.0);
    const mandelbrot::ZoomAnimation defaults;
    CHECK(mandelbrot::animation_zoom(0, 100, defaults) == defaults.start_zoom);
    CHECK(close(mandelbrot::animation_zoom(999, 1000, defaults),
                mandelbrot::default_end_zoom(defaults.start_zoom), 1e-9));

    // Linear easing uses a constant per-frame zoom ratio (exponential
    // interpolation with eased == progress).
    const mandelbrot::ZoomAnimation linear{.start_zoom=1.0, .end_zoom=256.0,
                                           .easing=mandelbrot::ZoomEasing::Linear};
    CHECK(mandelbrot::animation_zoom(0, 9, linear) == 1.0);
    for (int frame = 0; frame <= 8; ++frame) {
        CHECK(close(mandelbrot::animation_zoom(frame, 9, linear),
                    std::pow(256.0, static_cast<double>(frame) / 8.0), 1e-9));
    }
    CHECK(close(mandelbrot::animation_zoom(2, 9, linear), 4.0, 1e-9));
    CHECK(close(mandelbrot::animation_zoom(8, 9, linear), 256.0, 1e-9));
    CHECK(mandelbrot::animation_zoom(4, 9, linear) !=
          mandelbrot::animation_zoom(4, 9, custom));
    CHECK(std::string(mandelbrot::zoom_easing_name(mandelbrot::ZoomEasing::Smoothstep)) ==
          "smoothstep");
    CHECK(std::string(mandelbrot::zoom_easing_name(mandelbrot::ZoomEasing::Linear)) ==
          "linear");
    mandelbrot::ZoomEasing parsed_easing = mandelbrot::ZoomEasing::Smoothstep;
    CHECK(mandelbrot::zoom_easing_from_name("linear", parsed_easing));
    CHECK(parsed_easing == mandelbrot::ZoomEasing::Linear);
    CHECK(mandelbrot::zoom_easing_from_name("smoothstep", parsed_easing));
    CHECK(parsed_easing == mandelbrot::ZoomEasing::Smoothstep);
    CHECK(!mandelbrot::zoom_easing_from_name("bounce", parsed_easing));
}

template <typename T>
struct AlignedDelete {
    void operator()(T* ptr) const noexcept {
        operator delete(ptr, std::align_val_t(32));
    }
};

// Renders the same rows with the scalar kernel and with every kernel available
// in this build and supported by the CPU, then compares both the color and the
// iteration-count buffers byte for byte. The color map encodes the iteration
// count, so any difference in the escape-time result shows up as a byte diff.
void test_kernel_matches_scalar() {
    constexpr int width = 32;
    constexpr int height = 8;
    constexpr int max_iterations = 200;
    constexpr double delta = 4.0 / (width > height ? width : height) / 1.5;

    // The vector kernels use aligned loads, so r_data must be 32-byte aligned.
    const std::unique_ptr<double, AlignedDelete<double>> r_data(
        static_cast<double*>(operator new(sizeof(double) * width, std::align_val_t(32))));
    std::vector<double> i_data(height);
    std::vector<std::array<uint8_t, 3>> color_map(max_iterations + 1);
    std::vector<uint8_t> scalar_buffer(static_cast<size_t>(width) * height * 3);
    std::vector<uint8_t> kernel_buffer(static_cast<size_t>(width) * height * 3);
    std::vector<std::int32_t> scalar_iterations(static_cast<size_t>(width) * height);
    std::vector<std::int32_t> kernel_iterations(static_cast<size_t>(width) * height);

    for (int col = 0; col < width; ++col) {
        r_data.get()[col] = (col - width / 2) * delta - 0.5;
    }
    for (int row = 0; row < height; ++row) {
        i_data[row] = (row - height / 2) * delta;
    }
    for (int iter = 0; iter <= max_iterations; ++iter) {
        color_map[iter] = {static_cast<uint8_t>(iter & 0xFF),
                           static_cast<uint8_t>((iter >> 8) & 0xFF),
                           static_cast<uint8_t>((iter >> 16) & 0xFF)};
    }

    for (int row = 0; row < height; ++row) {
        const RowContext context{.r_data=r_data.get(), .ci=i_data[row],
                                 .row_ptr=scalar_buffer.data() + static_cast<size_t>(row) * width * 3,
                                 .x_begin=0, .x_end=width, .max_iterations=max_iterations, .color_map=color_map.data(),
                                 .iterations=scalar_iterations.data() + static_cast<size_t>(row) * width,
                                 .iterations_step=width * sizeof(std::int32_t)};
        render_row_scalar(context);
    }

    for (const char* name : {"avx512", "avx2", "neon"}) {
        const KernelSelection selection = find_kernel(name);
        if (selection.function == nullptr) {
            continue; // not compiled into this build, or unsupported by this CPU
        }
        for (int row = 0; row < height; ++row) {
            const RowContext context{.r_data=r_data.get(), .ci=i_data[row],
                                     .row_ptr=kernel_buffer.data() + static_cast<size_t>(row) * width * 3,
                                     .x_begin=0, .x_end=width, .max_iterations=max_iterations, .color_map=color_map.data(),
                                     .iterations=kernel_iterations.data() + static_cast<size_t>(row) * width,
                                     .iterations_step=width * sizeof(std::int32_t)};
            selection.function(context);
        }
        CHECK(kernel_buffer == scalar_buffer);
        CHECK(kernel_iterations == scalar_iterations);
    }
}

// Same bit-exactness check as test_kernel_matches_scalar(), for the float32
// kernels against the scalar float32 reference.
void test_float32_kernels_match_scalar() {
    constexpr int width = 32;
    constexpr int height = 8;
    constexpr int max_iterations = 200;
    constexpr double delta = 4.0 / (width > height ? width : height) / 1.5;

    const std::unique_ptr<float, AlignedDelete<float>> r_data(
        static_cast<float*>(operator new(sizeof(float) * width, std::align_val_t(32))));
    std::vector<float> i_data(height);
    std::vector<std::array<uint8_t, 3>> color_map(max_iterations + 1);
    std::vector<uint8_t> scalar_buffer(static_cast<size_t>(width) * height * 3);
    std::vector<uint8_t> kernel_buffer(static_cast<size_t>(width) * height * 3);
    std::vector<std::int32_t> scalar_iterations(static_cast<size_t>(width) * height);
    std::vector<std::int32_t> kernel_iterations(static_cast<size_t>(width) * height);

    for (int col = 0; col < width; ++col) {
        r_data.get()[col] = static_cast<float>((col - width / 2) * delta - 0.5);
    }
    for (int row = 0; row < height; ++row) {
        i_data[row] = static_cast<float>((row - height / 2) * delta);
    }
    for (int iter = 0; iter <= max_iterations; ++iter) {
        color_map[iter] = {static_cast<uint8_t>(iter & 0xFF),
                           static_cast<uint8_t>((iter >> 8) & 0xFF),
                           static_cast<uint8_t>((iter >> 16) & 0xFF)};
    }

    for (int row = 0; row < height; ++row) {
        const RowContextF context{.r_data=r_data.get(), .ci=i_data[row],
                                  .row_ptr=scalar_buffer.data() + static_cast<size_t>(row) * width * 3,
                                  .x_begin=0, .x_end=width, .max_iterations=max_iterations, .color_map=color_map.data(),
                                  .iterations=scalar_iterations.data() + static_cast<size_t>(row) * width,
                                  .iterations_step=width * sizeof(std::int32_t)};
        render_row_scalar_f32(context);
    }

    for (const char* name : {"avx512", "avx2", "neon"}) {
        const KernelSelection selection = find_kernel(name);
        if (selection.function_f32 == nullptr) {
            continue; // not compiled into this build, or unsupported by this CPU
        }
        for (int row = 0; row < height; ++row) {
            const RowContextF context{.r_data=r_data.get(), .ci=i_data[row],
                                      .row_ptr=kernel_buffer.data() + static_cast<size_t>(row) * width * 3,
                                      .x_begin=0, .x_end=width, .max_iterations=max_iterations, .color_map=color_map.data(),
                                      .iterations=kernel_iterations.data() + static_cast<size_t>(row) * width,
                                      .iterations_step=width * sizeof(std::int32_t)};
            selection.function_f32(context);
        }
        CHECK(kernel_buffer == scalar_buffer);
        CHECK(kernel_iterations == scalar_iterations);
    }
}

// Every kernel must produce the same image through the full framework
// (coordinate setup, padding, scheduling, cropping) as the scalar kernel.
void test_color_system() {
    std::array<std::uint8_t, 3> rgb{};
    CHECK(mandelbrot::parse_hex_color("#0a1B2c", rgb));
    CHECK((rgb == std::array<std::uint8_t, 3>{0x0A, 0x1B, 0x2C}));
    CHECK(mandelbrot::format_hex_color(rgb) == "#0A1B2C");
    CHECK(!mandelbrot::parse_hex_color("#12345", rgb));

    std::vector<mandelbrot::ColorStop> stops;
    std::string error;
    CHECK(mandelbrot::parse_palette_stops("#000000,#FF0000,#FFFFFF", stops, error));
    CHECK(stops.size() == 3);
    CHECK(stops[0].position == 0.0 && stops[1].position == 0.5 &&
          stops[2].position == 1.0);
    CHECK((stops[1].rgb == std::array<std::uint8_t, 3>{255, 0, 0}));
    CHECK(mandelbrot::parse_palette_stops("#000000@0,#ff0000@0.25,#ffffff@1", stops,
                                          error));
    CHECK(stops.size() == 3 && stops[1].position == 0.25);
    CHECK(!mandelbrot::parse_palette_stops("#000000,#ff0000@0.25", stops, error));
    CHECK(!mandelbrot::parse_palette_stops("#000000@0,#ff0000@0", stops, error));
    CHECK(!mandelbrot::parse_palette_stops("bad", stops, error));

    // Custom gradient sampling, normalized and cyclic, plus interior color.
    mandelbrot::ColorSettings color;
    color.palette = "custom";
    color.stops = {{{0, 0, 0}, 0.0}, {{255, 255, 255}, 1.0}};
    color.interior_color = {0x10, 0x20, 0x30};
    const auto normalized = mandelbrot::build_color_map(color, 5, true);
    CHECK(normalized.size() == 6);
    CHECK((normalized[0] == std::array<std::uint8_t, 3>{0, 0, 0}));
    CHECK((normalized[1] == std::array<std::uint8_t, 3>{64, 64, 64}));
    CHECK((normalized[2] == std::array<std::uint8_t, 3>{128, 128, 128}));
    CHECK((normalized[3] == std::array<std::uint8_t, 3>{191, 191, 191}));
    CHECK((normalized[4] == std::array<std::uint8_t, 3>{255, 255, 255}));
    CHECK((normalized[5] ==
           std::array<std::uint8_t, 3>{0x10, 0x20, 0x30}));
    const auto bgr = mandelbrot::build_color_map(color, 5, false);
    CHECK((bgr[5] == std::array<std::uint8_t, 3>{0x30, 0x20, 0x10}));
    color.cycle = 4;
    const auto cyclic = mandelbrot::build_color_map(color, 5, true);
    CHECK((cyclic[1] == std::array<std::uint8_t, 3>{64, 64, 64}));
    CHECK((cyclic[3] == std::array<std::uint8_t, 3>{191, 191, 191}));
    CHECK((cyclic[4] == std::array<std::uint8_t, 3>{0, 0, 0}));

    // A context renders custom colors and the interior color.
    Mandelbrot mandelbrot(32, 32, 64);
    mandelbrot.setView(1.0, -0.5, 0.0);
    mandelbrot.set_color_settings(color);
    const cv::Mat frame = generate_mat(mandelbrot);
    CHECK(frame.at<cv::Vec3b>(16, 16) == cv::Vec3b(0x30, 0x20, 0x10));

    // Smooth correction lookup is a finite, monotone piecewise-linear table.
    CHECK(std::fabs(mandelbrot::smooth_correction(4.0) - 1.0) < 1e-6);
    const double correction_16 = mandelbrot::smooth_correction(16.0);
    CHECK(std::fabs(correction_16) < 0.02);
    CHECK(std::isfinite(mandelbrot::smooth_correction(256.0)));
    CHECK(mandelbrot::smooth_correction(512.0) ==
          mandelbrot::smooth_correction(256.0));

    std::string validation_error;
    mandelbrot::ColorSettings invalid;
    invalid.palette = "custom";
    CHECK(!mandelbrot::validate_color_settings(invalid, validation_error));
    invalid.palette = "bogus";
    CHECK(!mandelbrot::validate_color_settings(invalid, validation_error));
}

void test_smooth_color_kernels() {
    constexpr int width = 64;
    constexpr int height = 32;
    constexpr int max_iterations = 96;
    mandelbrot::ColorSettings color;
    color.palette = "blackbody";
    color.smooth = true;
    color.interior_color = {0x10, 0x20, 0x30};

    Mandelbrot scalar(width, height, max_iterations);
    scalar.setView(1.0, -0.5, 0.0);
    CHECK(scalar.set_kernel("scalar"));
    scalar.set_color_settings(color);
    const cv::Mat smooth_reference = generate_mat(scalar);
    CHECK(smooth_reference.at<cv::Vec3b>(height / 2, width / 2) ==
          cv::Vec3b(0x30, 0x20, 0x10));

    Mandelbrot plain(width, height, max_iterations);
    plain.setView(1.0, -0.5, 0.0);
    CHECK(plain.set_kernel("scalar"));
    const cv::Mat integer_reference = generate_mat(plain);
    CHECK(cv::norm(smooth_reference, integer_reference, cv::NORM_INF) > 0.0);

    for (const char* name : {"avx512", "avx2", "neon"}) {
        if (find_kernel(name).function == nullptr) {
            continue;
        }
        Mandelbrot forced(width, height, max_iterations);
        forced.setView(1.0, -0.5, 0.0);
        CHECK(forced.set_kernel(name));
        forced.set_color_settings(color);
        const cv::Mat smooth = generate_mat(forced);
        CHECK(cv::norm(smooth, smooth_reference, cv::NORM_INF) == 0.0);

        Mandelbrot forced_f32(width, height, max_iterations);
        forced_f32.setView(1.0, -0.5, 0.0);
        if (find_kernel(name).function_f32 == nullptr) {
            continue;
        }
        CHECK(forced_f32.set_kernel(name));
        forced_f32.set_precision(Mandelbrot::Precision::Float32);
        forced_f32.set_color_settings(color);
        const cv::Mat smooth_f32 = generate_mat(forced_f32);
        CHECK(smooth_f32.at<cv::Vec3b>(height / 2, width / 2) ==
              cv::Vec3b(0x30, 0x20, 0x10));

        Mandelbrot scalar_f32(width, height, max_iterations);
        scalar_f32.setView(1.0, -0.5, 0.0);
        CHECK(scalar_f32.set_kernel("scalar"));
        scalar_f32.set_precision(Mandelbrot::Precision::Float32);
        scalar_f32.set_color_settings(color);
        const cv::Mat smooth_scalar_f32 = generate_mat(scalar_f32);
        CHECK(cv::norm(smooth_f32, smooth_scalar_f32, cv::NORM_INF) == 0.0);
    }
}

void test_forced_kernel_rendering() {
    Mandelbrot automatic(64, 32, 64);
    automatic.setView(1.0, 0.0, 0.0);
    const cv::Mat reference = generate_mat(automatic);

    Mandelbrot forced_scalar(64, 32, 64);
    forced_scalar.setView(1.0, 0.0, 0.0);
    CHECK(forced_scalar.set_kernel("scalar"));
    CHECK(std::string(forced_scalar.kernel_name()) == "scalar");
    CHECK(cv::norm(generate_mat(forced_scalar), reference, cv::NORM_INF) == 0.0);

    for (const char* name : {"avx512", "avx2", "neon"}) {
        if (find_kernel(name).function == nullptr) {
            continue;
        }
        Mandelbrot forced(64, 32, 64);
        forced.setView(1.0, 0.0, 0.0);
        CHECK(forced.set_kernel(name));
        CHECK(std::string(forced.kernel_name()) == name);
        CHECK(cv::norm(generate_mat(forced), reference, cv::NORM_INF) == 0.0);
    }
}

// The framework must route float32 renders through the float32 kernel entry
// points, and switching precision back and forth must keep both coordinate
// arrays intact.
void test_float32_rendering() {
    Mandelbrot mandelbrot(64, 32, 64);
    mandelbrot.setView(1.0, 0.0, 0.0);
    CHECK(mandelbrot.precision() == Mandelbrot::Precision::Float64);
    const cv::Mat reference = generate_mat(mandelbrot);

    mandelbrot.set_precision(Mandelbrot::Precision::Float32);
    CHECK(mandelbrot.precision() == Mandelbrot::Precision::Float32);
    const cv::Mat single = generate_mat(mandelbrot);
    CHECK(single.at<cv::Vec3b>(16, 32) == cv::Vec3b(0, 0, 0)); // (0,0) is in the set

    Mandelbrot forced_scalar(64, 32, 64);
    forced_scalar.setView(1.0, 0.0, 0.0);
    CHECK(forced_scalar.set_kernel("scalar"));
    forced_scalar.set_precision(Mandelbrot::Precision::Float32);
    CHECK(cv::norm(generate_mat(forced_scalar), single, cv::NORM_INF) == 0.0);

    for (const char* name : {"avx512", "avx2", "neon"}) {
        if (find_kernel(name).function_f32 == nullptr) {
            continue;
        }
        Mandelbrot forced(64, 32, 64);
        forced.setView(1.0, 0.0, 0.0);
        CHECK(forced.set_kernel(name));
        forced.set_precision(Mandelbrot::Precision::Float32);
        CHECK(cv::norm(generate_mat(forced), single, cv::NORM_INF) == 0.0);
    }

    mandelbrot.set_precision(Mandelbrot::Precision::Float64);
    CHECK(cv::norm(generate_mat(mandelbrot), reference, cv::NORM_INF) == 0.0);
}

// A failed backend must fall back to CPU, report the error, and stay disabled
// until it is selected again (avoiding a GPU attempt on every frame).
struct FailingBackend final : RenderBackend {
    int render_calls = 0;
    auto render(const FrameJob&) -> bool override {
        ++render_calls;
        return false;
    }
    [[nodiscard]] auto name() const -> const char* override { return "failing"; }
    [[nodiscard]] auto last_error() const -> const char* override { return "simulated device lost"; }
};

void test_backend_failure_fallback() {
    Mandelbrot reference(64, 32, 64);
    reference.setView(1.0, -0.5, 0.0);
    const cv::Mat expected = generate_mat(reference);

    FailingBackend failing;
    Mandelbrot mandelbrot(64, 32, 64);
    mandelbrot.setView(1.0, -0.5, 0.0);
    mandelbrot.set_backend(&failing);
    CHECK(!mandelbrot.backend_failed());

    const cv::Mat first = generate_mat(mandelbrot);
    CHECK(failing.render_calls == 1);
    CHECK(mandelbrot.backend_failed());
    CHECK(std::string(mandelbrot.backend_error()) == "simulated device lost");
    CHECK(cv::norm(first, expected, cv::NORM_INF) == 0.0);

    const cv::Mat second = generate_mat(mandelbrot);
    CHECK(failing.render_calls == 1); // disabled after the failure
    CHECK(cv::norm(second, expected, cv::NORM_INF) == 0.0);

    mandelbrot.set_backend(&failing);
    CHECK(!mandelbrot.backend_failed());
    static_cast<void>(generate_mat(mandelbrot));
    CHECK(failing.render_calls == 2);

    mandelbrot.set_backend(nullptr);
    CHECK(!mandelbrot.backend_failed());
    CHECK(std::string(mandelbrot.backend_error()).empty());
    CHECK(cv::norm(generate_mat(mandelbrot), expected, cv::NORM_INF) == 0.0);
}

// A backend that does not override the optional interface must fall back to the
// documented defaults (device name, FP64 support, ratio and error message).
struct DefaultBackend final : RenderBackend {
    int render_calls = 0;
    auto render(const FrameJob& job) -> bool override {
        ++render_calls;
        std::memset(job.color, 0x5A, static_cast<std::size_t>(job.height) * job.color_stride);
        return true;
    }
    [[nodiscard]] auto name() const -> const char* override { return "default"; }
};

void test_backend_render_paths() {
    DefaultBackend backend;
    CHECK(std::string(backend.device_name()) == "default");
    CHECK(backend.supports_fp64());
    CHECK(backend.measure_fp64_ratio() == 1.0);
    CHECK(std::string(backend.last_error()).empty());

    Mandelbrot mandelbrot(32, 16, 16);
    mandelbrot.setView(1.0, -0.5, 0.0);
    mandelbrot.set_backend(&backend);
    const std::size_t stride = static_cast<std::size_t>(mandelbrot.storage_width()) * 3;
    std::vector<std::uint8_t> storage(static_cast<std::size_t>(16) * stride, 0);
    mandelbrot.generate_into(storage.data(), stride);
    CHECK(backend.render_calls == 1);
    CHECK(!mandelbrot.backend_failed());
    CHECK(storage[0] == 0x5A);
    CHECK(storage[15 * stride + 31 * 3 + 2] == 0x5A);

    // The float32 coordinate arrays use the same backend entry point.
    mandelbrot.set_precision(Mandelbrot::Precision::Float32);
    mandelbrot.generate_into(storage.data(), stride);
    CHECK(backend.render_calls == 2);

    // A backend that fails without a message still gets a useful error string.
    struct SilentBackend final : RenderBackend {
        auto render(const FrameJob&) -> bool override { return false; }
        [[nodiscard]] auto name() const -> const char* override { return "silent"; }
    };
    SilentBackend silent;
    Mandelbrot fallback(16, 8, 8);
    fallback.set_backend(&silent);
    const cv::Mat frame = generate_mat(fallback);
    CHECK(fallback.backend_failed());
    CHECK(std::string(fallback.backend_error()) == "GPU backend failed; falling back to the CPU");
    CHECK(frame.cols == 16 && frame.rows == 8);
}

void test_backend_selection() {
    std::string error;
    CHECK(create_backend(BackendChoice::Cpu, error) == nullptr);
    CHECK(error.empty());
    CHECK(std::string(backend_choice_name(BackendChoice::Cpu)) == "cpu");
    CHECK(std::string(backend_choice_name(BackendChoice::Vulkan)) == "vulkan");
    CHECK(std::string(backend_choice_name(BackendChoice::Cuda)) == "cuda");
    CHECK(std::string(backend_choice_name(BackendChoice::Gpu)) == "gpu");
    CHECK(std::string(backend_choice_name(BackendChoice::Auto)) == "auto");

    CHECK(FailingBackend{}.device_index() == -1);
    CHECK(FailingBackend{}.tile_rows(64, 32) == 32);
    CHECK(DefaultBackend{}.device_index() == -1);
    CHECK(DefaultBackend{}.tile_rows(64, 32) == 32);
}

// A backend can ask the framework to render the frame in row bands (for
// example when a full-frame GPU allocation would exceed the VRAM budget).
struct TilingBackend final : RenderBackend {
    std::vector<int> heights;
    std::vector<const void*> i_pointers;
    auto tile_rows(int width, int height) const -> int override {
        static_cast<void>(width);
        static_cast<void>(height);
        return 4;
    }
    auto render(const FrameJob& job) -> bool override {
        heights.push_back(job.height);
        i_pointers.push_back(job.i_data);
        const std::uint8_t fill = static_cast<std::uint8_t>(heights.size());
        for (int row = 0; row < job.height; ++row) {
            std::memset(job.color + static_cast<std::size_t>(row) * job.color_stride, fill,
                        static_cast<std::size_t>(job.width) * 3);
            if (job.iterations != nullptr) {
                std::fill_n(job.iterations + static_cast<std::size_t>(row) *
                                                 (job.iterations_stride / sizeof(std::int32_t)),
                            job.width, static_cast<std::int32_t>(fill));
            }
        }
        return true;
    }
    [[nodiscard]] auto name() const -> const char* override { return "tiling"; }
};

void test_backend_tiling() {
    const std::size_t width = 32;
    TilingBackend backend;
    Mandelbrot mandelbrot(32, 16, 16);
    mandelbrot.setView(1.0, -0.5, 0.0);
    mandelbrot.set_backend(&backend);
    std::vector<std::uint8_t> storage(16 * width * 3, 0);
    std::vector<std::int32_t> iterations(16 * width, 0);
    mandelbrot.generate_frame({.bgr=storage.data(), .bgr_stride=width * 3,
                               .iterations=iterations.data(),
                               .iterations_stride=width * sizeof(std::int32_t)});
    CHECK(backend.heights.size() == 4);
    for (int band = 0; band < 4; ++band) {
        CHECK(backend.heights[static_cast<std::size_t>(band)] == 4);
        const std::uint8_t fill = static_cast<std::uint8_t>(band + 1);
        CHECK(storage[static_cast<std::size_t>(band) * 4 * width * 3] == fill);
        CHECK(storage[(static_cast<std::size_t>(band) * 4 + 3) * width * 3 + 31 * 3] == fill);
        CHECK(iterations[static_cast<std::size_t>(band) * 4 * width] == fill);
    }
    const auto* first = static_cast<const double*>(backend.i_pointers[0]);
    for (int band = 0; band < 4; ++band) {
        CHECK(static_cast<const double*>(backend.i_pointers[static_cast<std::size_t>(band)]) ==
              first + band * 4);
    }

    // Float32 coordinates use the same band slicing through i_data_f.
    TilingBackend fast_backend;
    Mandelbrot fast(32, 16, 16);
    fast.set_precision(Mandelbrot::Precision::Float32);
    fast.set_backend(&fast_backend);
    std::vector<std::uint8_t> fast_storage(16 * width * 3, 0);
    fast.generate_into(fast_storage.data(), width * 3);
    CHECK(fast_backend.heights.size() == 4);
    const auto* first_float = static_cast<const float*>(fast_backend.i_pointers[0]);
    for (int band = 0; band < 4; ++band) {
        CHECK(static_cast<const float*>(fast_backend.i_pointers[static_cast<std::size_t>(band)]) ==
              first_float + band * 4);
    }
}

// A failed band disables the backend and the CPU renders the whole frame.
struct FailingBandBackend final : RenderBackend {
    int calls = 0;
    auto tile_rows(int width, int height) const -> int override {
        static_cast<void>(width);
        static_cast<void>(height);
        return 4;
    }
    auto render(const FrameJob&) -> bool override {
        ++calls;
        return calls != 2;
    }
    [[nodiscard]] auto name() const -> const char* override { return "failing-band"; }
    [[nodiscard]] auto last_error() const -> const char* override { return "band allocation failed"; }
};

void test_backend_band_failure_fallback() {
    Mandelbrot reference(32, 16, 16);
    reference.setView(1.0, -0.5, 0.0);
    const cv::Mat expected = generate_mat(reference);

    FailingBandBackend backend;
    Mandelbrot mandelbrot(32, 16, 16);
    mandelbrot.setView(1.0, -0.5, 0.0);
    mandelbrot.set_backend(&backend);
    const cv::Mat frame = generate_mat(mandelbrot);
    CHECK(backend.calls == 2);
    CHECK(mandelbrot.backend_failed());
    CHECK(std::string(mandelbrot.backend_error()) == "band allocation failed");
    CHECK(cv::norm(frame, expected, cv::NORM_INF) == 0.0);

    static_cast<void>(generate_mat(mandelbrot));
    CHECK(backend.calls == 2); // disabled after the failed band
}

// The CLI policy: AUTO silently falls back to the CPU when the device lacks
// FP64 or FP64 is much slower; explicit requests warn (or fail) but proceed.
struct PolicyBackend final : RenderBackend {
    bool fp64 = true;
    double ratio = 1.0;
    auto render(const FrameJob&) -> bool override { return true; }
    [[nodiscard]] auto name() const -> const char* override { return "policy"; }
    [[nodiscard]] auto supports_fp64() const -> bool override { return fp64; }
    auto measure_fp64_ratio() -> double override { return ratio; }
};

void test_gpu_float64_policy() {
    PolicyBackend backend;
    GpuPolicyDecision decision = evaluate_gpu_float64(backend, false, false);
    CHECK(decision.action == GpuPolicyAction::Use);
    CHECK(decision.message.empty());

    backend.fp64 = false;
    decision = evaluate_gpu_float64(backend, true, false);
    CHECK(decision.action == GpuPolicyAction::FallBack);
    CHECK(decision.message.empty());
    decision = evaluate_gpu_float64(backend, false, true);
    CHECK(decision.action == GpuPolicyAction::Unavailable);
    CHECK(decision.message.find("does not support float64") != std::string::npos);

    backend.fp64 = true;
    backend.ratio = 1.0 / 16.0;
    decision = evaluate_gpu_float64(backend, true, false);
    CHECK(decision.action == GpuPolicyAction::FallBack);
    CHECK(decision.message.find("1/16") != std::string::npos);
    decision = evaluate_gpu_float64(backend, false, true);
    CHECK(decision.action == GpuPolicyAction::Use);
    CHECK(decision.message.find("Warning") != std::string::npos);

    backend.ratio = 0.0;
    decision = evaluate_gpu_float64(backend, true, false);
    CHECK(decision.action == GpuPolicyAction::FallBack);
    CHECK(decision.message.find("Could not measure") != std::string::npos);
    decision = evaluate_gpu_float64(backend, false, true);
    CHECK(decision.action == GpuPolicyAction::Use);
    CHECK(decision.message.find("Warning") != std::string::npos);

    backend.ratio = 1.0;
    decision = evaluate_gpu_float64(backend, true, true);
    CHECK(decision.action == GpuPolicyAction::Use);
    CHECK(decision.message.empty());
}

void test_multi_reference_glitch_rebase() {
    constexpr int max_iterations = 16;
    std::vector<double> primary_real(static_cast<std::size_t>(max_iterations) + 1, 1.0);
    std::vector<double> primary_imag(static_cast<std::size_t>(max_iterations) + 1, 0.0);
    primary_real[0] = 0.0;
    mandelbrot::BlaTable table;
    table.by_start.resize(static_cast<std::size_t>(max_iterations) + 1);

    mandelbrot::SecondaryReferenceOrbit secondary;
    secondary.offset_real = -1.0;
    secondary.real.assign(static_cast<std::size_t>(max_iterations) + 1, 2.0);
    secondary.imag.assign(static_cast<std::size_t>(max_iterations) + 1, 0.0);
    secondary.real[0] = 0.0;

    PerturbationRowContext context{
        .reference_real = primary_real.data(),
        .reference_imag = primary_imag.data(),
        .reference_points = max_iterations + 1,
        .max_iterations = max_iterations,
        .width = 2,
        .height = 1,
        .row = 0,
        .delta = 1.0,
        .row_ptr = nullptr,
        .iterations = nullptr,
        .color_map = nullptr,
        .x_begin = 0,
        .x_end = 2,
        .bla = &table,
        .sa = nullptr,
    };
    std::array<std::int32_t, 2> iterations{};
    context.iterations = iterations.data();

    // Column 0 has dc = -1 and hits a glitch against the primary orbit at
    // iteration 1. Without secondary references it falls back to direct
    // double iteration; with the secondary reference it rebases and escapes at
    // iteration 1.
    render_row_perturbation_bla(context);
    CHECK(iterations[0] == max_iterations);
    CHECK(iterations[1] == max_iterations);

    context.secondary_orbits = &secondary;
    context.secondary_orbit_count = 1;
    render_row_perturbation_bla(context);
    CHECK(iterations[0] == 1);
    CHECK(iterations[1] == max_iterations);
}

void test_early_escape_secondary_reference() {
    constexpr int max_iterations = 4;
    // Primary orbit ends before max_iterations; without a usable secondary the
    // scalar perturbation row finishes with direct double iteration (4 here).
    std::vector<double> primary_real = {0.0, 1.0, 1.0, 1.0};
    std::vector<double> primary_imag(primary_real.size(), 0.0);
    mandelbrot::SecondaryReferenceOrbit secondary;
    secondary.offset_real = -1.0;
    secondary.real.assign(static_cast<std::size_t>(max_iterations) + 1, 2.0);
    secondary.imag.assign(static_cast<std::size_t>(max_iterations) + 1, 0.0);
    secondary.real[0] = 0.0;

    PerturbationRowContext context{
        .reference_real = primary_real.data(),
        .reference_imag = primary_imag.data(),
        .reference_points = static_cast<int>(primary_real.size()),
        .max_iterations = max_iterations,
        .width = 2,
        .height = 1,
        .row = 0,
        .delta = 1.0,
        .row_ptr = nullptr,
        .iterations = nullptr,
        .color_map = nullptr,
        .x_begin = 0,
        .x_end = 2,
        .bla = nullptr,
        .sa = nullptr,
    };
    std::array<std::int32_t, 2> iterations{};
    context.iterations = iterations.data();
    render_row_perturbation_scalar(context);
    CHECK(iterations[0] == max_iterations);
    CHECK(iterations[1] == max_iterations);

    // The secondary reference is tried from iter=0 and resolves both pixels.
    context.secondary_orbits = &secondary;
    context.secondary_orbit_count = 1;
    render_row_perturbation_scalar(context);
    CHECK(iterations[0] == 1);
    CHECK(iterations[1] == 1);
}

void test_auto_gpu_perturbation_policy() {
    CHECK(!auto_gpu_perturbation_preferred(0.05, 3840, 2160));
    CHECK(!auto_gpu_perturbation_preferred(0.05, 7680, 4320));
    CHECK(!auto_gpu_perturbation_preferred(0.5, 1920, 1080));
    CHECK(auto_gpu_perturbation_preferred(0.5, 3840, 2160));
    CHECK(!auto_gpu_perturbation_preferred(0.3, 3840, 2160));
    CHECK(auto_gpu_perturbation_preferred(0.3, 7680, 4320));
    CHECK(!auto_gpu_perturbation_preferred(0.0, 7680, 4320));
}

// Float32 accuracy depends on the ULP at the coordinate magnitude, not just on
// the pixel spacing: a large center swallows a small delta when rounded to
// float, so adjacent pixels can share the same coordinate.
void test_float32_coordinate_quantization() {
    Mandelbrot shallow(64, 16, 16);
    shallow.set_precision(Mandelbrot::Precision::Float32);
    shallow.setView(1.0, 0.0, 0.0);
    CHECK(shallow.float32_min_step_ulps() > 100.0);

    Mandelbrot centered(64, 16, 16);
    centered.set_precision(Mandelbrot::Precision::Float32);
    centered.setView(1.0e5, 0.0, 0.0);
    CHECK(centered.float32_min_step_ulps() > 100.0);

    Mandelbrot offset_center(64, 16, 16);
    offset_center.set_precision(Mandelbrot::Precision::Float32);
    offset_center.setView(1.0e5, 1.0e8, 0.0);
    CHECK(offset_center.float32_min_step_ulps() == 0.0);

    Mandelbrot deep(64, 16, 16);
    deep.set_precision(Mandelbrot::Precision::Float32);
    deep.setView(1.0e7, -0.743643887037158704752191506114774, 0.131825904205311970493132056385139);
    CHECK(deep.float32_min_step_ulps() == 0.0);
}

// generate_into() must render the same pixels as generate() into a
// caller-provided storage buffer, and must reject buffers the kernels would
// write past (wrong type, too few rows, narrower than the padded width).
void test_generate_into() {
    Mandelbrot mandelbrot(64, 32, 64);
    mandelbrot.setView(1.0, -0.5, 0.0);
    const cv::Mat reference = generate_mat(mandelbrot);

    cv::Mat storage(32, mandelbrot.storage_width(), CV_8UC3);
    generate_into_mat(mandelbrot, storage);
    CHECK(cv::norm(storage(cv::Rect(0, 0, 64, 32)), reference, cv::NORM_INF) == 0.0);

    cv::Mat wider(32, mandelbrot.storage_width() + 32, CV_8UC3);
    generate_into_mat(mandelbrot, wider);
    CHECK(cv::norm(wider(cv::Rect(0, 0, 64, 32)), reference, cv::NORM_INF) == 0.0);

    bool threw = false;
    try {
        cv::Mat wrong_type(32, mandelbrot.storage_width(), CV_8UC1);
        generate_into_mat(mandelbrot, wrong_type);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    threw = false;
    try {
        cv::Mat too_narrow(32, mandelbrot.storage_width() - 1, CV_8UC3);
        generate_into_mat(mandelbrot, too_narrow);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    threw = false;
    try {
        cv::Mat wrong_height(31, mandelbrot.storage_width(), CV_8UC3);
        generate_into_mat(mandelbrot, wrong_height);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

// generate_frame() can capture the iteration counts, together with or instead
// of the colors, and set_pixel_order() swaps the red and blue channels.
void test_iterations_and_pixel_order() {
    constexpr int width = 32;
    constexpr int height = 32;
    Mandelbrot mandelbrot(width, height, 64);
    mandelbrot.setView(1.0, 0.0, 0.0);

    std::vector<std::int32_t> iterations(width * height);
    mandelbrot.generate_frame({.iterations=iterations.data(),
                               .iterations_stride=width * static_cast<std::size_t>(sizeof(std::int32_t))});
    CHECK(iterations[16 * width + 16] == 64); // (0,0) is in the set
    CHECK(iterations[0] < 64);                // the corner escapes

    std::vector<std::uint8_t> colors_only(width * height * 3);
    mandelbrot.generate_frame({.bgr=colors_only.data(), .bgr_stride=width * 3});
    std::vector<std::uint8_t> colors_both(width * height * 3);
    std::vector<std::int32_t> iterations_both(width * height);
    mandelbrot.generate_frame({.bgr=colors_both.data(),
                               .bgr_stride=width * 3,
                               .iterations=iterations_both.data(),
                               .iterations_stride=width * static_cast<std::size_t>(sizeof(std::int32_t))});
    CHECK(colors_both == colors_only);
    CHECK(iterations_both == iterations);

    std::vector<std::uint8_t> rgb(width * height * 3);
    mandelbrot.set_pixel_order(Mandelbrot::PixelOrder::Rgb);
    CHECK(mandelbrot.pixel_order() == Mandelbrot::PixelOrder::Rgb);
    mandelbrot.generate_frame({.bgr=rgb.data(), .bgr_stride=width * 3});
    bool swapped = true;
    for (std::size_t i = 0; i < rgb.size(); i += 3) {
        swapped = swapped && rgb[i] == colors_only[i + 2] &&
                  rgb[i + 1] == colors_only[i + 1] &&
                  rgb[i + 2] == colors_only[i];
    }
    CHECK(swapped);
}

void test_generate_region_matches_full_frame() {
    constexpr int width = 64;
    constexpr int height = 36;
    constexpr int max_iterations = 24;
    Mandelbrot mandelbrot(width, height, max_iterations, 1);
    mandelbrot.setView(1.0, -0.5, 0.0);
    mandelbrot.set_pixel_order(Mandelbrot::PixelOrder::Rgb);
    std::vector<std::uint8_t> full(static_cast<std::size_t>(width) * height * 3);
    mandelbrot.generate_frame({.bgr=full.data(), .bgr_stride=width * 3});

    constexpr int region_x = 5;
    constexpr int region_y = 3;
    constexpr int region_w = 10;
    constexpr int region_h = 7;
    std::vector<std::uint8_t> region(static_cast<std::size_t>(region_w) * region_h * 3);
    mandelbrot.generate_region({
        .x = region_x,
        .y = region_y,
        .width = region_w,
        .height = region_h,
        .bgr = region.data(),
        .bgr_stride = region_w * 3,
    });
    bool matches = true;
    for (int row = 0; row < region_h; ++row) {
        for (int col = 0; col < region_w; ++col) {
            for (int channel = 0; channel < 3; ++channel) {
                const std::size_t dst =
                    (static_cast<std::size_t>(row) * region_w + col) * 3 + channel;
                const std::size_t src =
                    (static_cast<std::size_t>(row + region_y) * width + col + region_x) * 3 +
                    channel;
                matches = matches && region[dst] == full[src];
            }
        }
    }
    CHECK(matches);

    // Float32 direct path uses the same region geometry.
    Mandelbrot f32(width, height, max_iterations, 1);
    f32.set_precision(Mandelbrot::Precision::Float32);
    f32.setView(1.0, -0.5, 0.0);
    f32.set_pixel_order(Mandelbrot::PixelOrder::Rgb);
    std::vector<std::uint8_t> full_f32(static_cast<std::size_t>(width) * height * 3);
    f32.generate_frame({.bgr=full_f32.data(), .bgr_stride=width * 3});
    std::vector<std::uint8_t> region_f32(region.size());
    f32.generate_region({
        .x = region_x,
        .y = region_y,
        .width = region_w,
        .height = region_h,
        .bgr = region_f32.data(),
        .bgr_stride = region_w * 3,
    });
    bool matches_f32 = true;
    for (int row = 0; row < region_h; ++row) {
        for (int col = 0; col < region_w; ++col) {
            for (int channel = 0; channel < 3; ++channel) {
                const std::size_t dst =
                    (static_cast<std::size_t>(row) * region_w + col) * 3 + channel;
                const std::size_t src =
                    (static_cast<std::size_t>(row + region_y) * width + col + region_x) * 3 +
                    channel;
                matches_f32 = matches_f32 && region_f32[dst] == full_f32[src];
            }
        }
    }
    CHECK(matches_f32);
}

void test_palettes_and_cpu_double_single() {
    constexpr int width = 32;
    constexpr int height = 32;
    Mandelbrot mandelbrot(width, height, 64);
    mandelbrot.setView(1.0, 0.0, 0.0);
    mandelbrot.set_pixel_order(Mandelbrot::PixelOrder::Rgb);

    std::vector<std::uint8_t> blackbody(static_cast<std::size_t>(width) * height * 3);
    mandelbrot.generate_frame({.bgr=blackbody.data(), .bgr_stride=width * 3});
    CHECK(mandelbrot.palette() == Mandelbrot::Palette::BlackBody);

    mandelbrot.set_palette(Mandelbrot::Palette::Grayscale);
    std::vector<std::uint8_t> grayscale(blackbody.size());
    mandelbrot.generate_frame({.bgr=grayscale.data(), .bgr_stride=width * 3});
    bool is_gray = true;
    for (std::size_t index = 0; index < grayscale.size(); index += 3) {
        is_gray = is_gray && grayscale[index] == grayscale[index + 1] &&
                  grayscale[index] == grayscale[index + 2];
    }
    CHECK(is_gray);
    CHECK(grayscale != blackbody);

    mandelbrot.set_palette(Mandelbrot::Palette::Classic);
    std::vector<std::uint8_t> classic(blackbody.size());
    mandelbrot.generate_frame({.bgr=classic.data(), .bgr_stride=width * 3});
    CHECK(classic != grayscale);
    CHECK(classic != blackbody);

    // CPU double-single falls back to the float64 kernels (higher precision);
    // the GPU backend is the actual float-float path.
    Mandelbrot f64(width, height, 64, 1);
    Mandelbrot ds(width, height, 64, 1);
    f64.setView(1e9, -0.7436438870371587, 0.13182590420531197);
    ds.set_precision(Mandelbrot::Precision::DoubleSingle);
    ds.setView(1e9, -0.7436438870371587, 0.13182590420531197);
    std::vector<std::int32_t> f64_iterations(static_cast<std::size_t>(width) * height);
    std::vector<std::int32_t> ds_iterations(static_cast<std::size_t>(width) * height);
    const std::size_t stride = static_cast<std::size_t>(width) * sizeof(std::int32_t);
    f64.generate_frame({.iterations=f64_iterations.data(), .iterations_stride=stride});
    ds.generate_frame({.iterations=ds_iterations.data(), .iterations_stride=stride});
    CHECK(ds_iterations == f64_iterations);
}

// Every accepted codec name maps to the expected fourcc; unknown names are
// rejected by video_codec_known() before the writer is touched, and the fourcc
// fallback stays mp4v.
void test_video_codec_mapping() {
    for (const char* name : {"mp4v", "h264", "avc1", "h265", "hevc", "vp9", "av1", "mjpg"}) {
        CHECK(mandelbrot::video_codec_known(name));
    }
    CHECK(!mandelbrot::video_codec_known(""));
    CHECK(!mandelbrot::video_codec_known("H264"));
    CHECK(!mandelbrot::video_codec_known("bogus"));

    CHECK(mandelbrot::video_codec_fourcc("mp4v") == cv::VideoWriter::fourcc('m', 'p', '4', 'v'));
    CHECK(mandelbrot::video_codec_fourcc("bogus") == cv::VideoWriter::fourcc('m', 'p', '4', 'v'));
    CHECK(mandelbrot::video_codec_fourcc("h264") == cv::VideoWriter::fourcc('a', 'v', 'c', '1'));
    CHECK(mandelbrot::video_codec_fourcc("avc1") == cv::VideoWriter::fourcc('a', 'v', 'c', '1'));
    CHECK(mandelbrot::video_codec_fourcc("h265") == cv::VideoWriter::fourcc('h', 'e', 'v', '1'));
    CHECK(mandelbrot::video_codec_fourcc("hevc") == cv::VideoWriter::fourcc('h', 'e', 'v', '1'));
    CHECK(mandelbrot::video_codec_fourcc("vp9") == cv::VideoWriter::fourcc('v', 'p', '0', '9'));
    CHECK(mandelbrot::video_codec_fourcc("av1") == cv::VideoWriter::fourcc('a', 'v', '0', '1'));
    CHECK(mandelbrot::video_codec_fourcc("mjpg") == cv::VideoWriter::fourcc('M', 'J', 'P', 'G'));
}

// generate_frame() rejects an empty output set and buffers the kernels would
// write past; exactly minimal strides are accepted.
void test_generate_frame_validation() {
    Mandelbrot mandelbrot(32, 16, 32);
    mandelbrot.setView(1.0, -0.5, 0.0);
    const std::size_t storage_stride = static_cast<std::size_t>(mandelbrot.storage_width()) * 3;

    bool threw = false;
    try {
        mandelbrot.generate_frame({});
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    std::vector<uint8_t> colors(static_cast<std::size_t>(16) * storage_stride);
    threw = false;
    try {
        mandelbrot.generate_frame({.bgr=colors.data(), .bgr_stride=storage_stride - 1});
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    std::vector<std::int32_t> iterations(static_cast<std::size_t>(16) * mandelbrot.storage_width());
    threw = false;
    try {
        mandelbrot.generate_frame({.iterations=iterations.data(),
                                   .iterations_stride=mandelbrot.storage_width() * sizeof(std::int32_t) - 1});
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    mandelbrot.generate_frame({.bgr=colors.data(),
                               .bgr_stride=storage_stride,
                               .iterations=iterations.data(),
                               .iterations_stride=mandelbrot.storage_width() * sizeof(std::int32_t)});
}

// Cancellation is sticky until reset_cancel(); a render started while the flag
// is set leaves the buffers untouched under both schedules.
void test_cancellation() {
    constexpr int width = 32;
    constexpr int height = 16;
    Mandelbrot mandelbrot(width, height, 64);
    mandelbrot.setView(1.5, -0.5, 0.0);
    CHECK(!mandelbrot.is_cancelled());
    mandelbrot.request_cancel();
    CHECK(mandelbrot.is_cancelled());

    const auto untouched = [](const std::vector<uint8_t>& buffer) -> bool {
        return std::all_of(buffer.begin(), buffer.end(), [](uint8_t value) { return value == 0xAB; });
    };
    const std::size_t stride = static_cast<std::size_t>(mandelbrot.storage_width()) * 3;
    std::vector<uint8_t> buffer(static_cast<std::size_t>(height) * stride, 0xAB);
    mandelbrot.generate_frame({.bgr=buffer.data(), .bgr_stride=stride});
    CHECK(untouched(buffer));

    // PerRow must not even enqueue work while the flag is set.
    mandelbrot.set_schedule(Mandelbrot::Schedule::PerRow);
    mandelbrot.generate_frame({.bgr=buffer.data(), .bgr_stride=stride});
    CHECK(untouched(buffer));

    mandelbrot.set_schedule(Mandelbrot::Schedule::Tiled);
    mandelbrot.reset_cancel();
    CHECK(!mandelbrot.is_cancelled());
    mandelbrot.generate_frame({.bgr=buffer.data(), .bgr_stride=stride});
    CHECK(!untouched(buffer));
}

// Regression: GCC/Clang may contract a*b+c into an FMA in one kernel but not in
// another, which changes the rounding of a few boundary pixels. These rows come
// from the default 1280x720 view at zoom 1.0 and contain pixels that diverge
// from the scalar reference when the AVX-512 kernel is compiled with FP
// contraction enabled.
void test_kernel_rounding_ties() {
    constexpr int width = 1280;
    constexpr int height = 720;
    constexpr int max_iterations = 1000;
    constexpr double delta = 4.0 / width;
    constexpr int rows[] = {90, 93, 145, 160, 170, 172, 173, 181, 183, 184};

    const std::unique_ptr<double, AlignedDelete<double>> r_data(
        static_cast<double*>(operator new(sizeof(double) * width, std::align_val_t(32))));
    std::vector<std::array<uint8_t, 3>> color_map(max_iterations + 1);
    std::vector<uint8_t> scalar_buffer(static_cast<size_t>(width) * 3);
    std::vector<uint8_t> kernel_buffer(static_cast<size_t>(width) * 3);

    for (int col = 0; col < width; ++col) {
        r_data.get()[col] = std::fma(col - (width / 2), delta, -0.5);
    }
    for (int iter = 0; iter <= max_iterations; ++iter) {
        color_map[iter] = {static_cast<uint8_t>(iter & 0xFF),
                           static_cast<uint8_t>((iter >> 8) & 0xFF),
                           static_cast<uint8_t>((iter >> 16) & 0xFF)};
    }

    for (const int row : rows) {
        const RowContext context{.r_data=r_data.get(),
                                 .ci=std::fma(row - (height / 2), delta, 0.0),
                                 .row_ptr=scalar_buffer.data(),
                                 .x_begin=0,
                                 .x_end=width,
                                 .max_iterations=max_iterations,
                                 .color_map=color_map.data()};
        render_row_scalar(context);
        for (const char* name : {"avx512", "avx2", "neon"}) {
            const KernelSelection selection = find_kernel(name);
            if (selection.function == nullptr) {
                continue; // not compiled into this build, or unsupported by this CPU
            }
            RowContext kernel_context = context;
            kernel_context.row_ptr = kernel_buffer.data();
            selection.function(kernel_context);
            CHECK(kernel_buffer == scalar_buffer);
        }
    }
}

// Frame-to-frame reuse: every reused pixel must match a normal fresh render
// byte for byte (colors and iteration counts) for rational zoom ratios,
// padding, float32, smooth coloring, both schedules, and fallback cases.
void test_frame_reuse() {
    const double cx = mandelbrot::animation_center_x;
    const double cy = mandelbrot::animation_center_y;

    const auto configure = [](Mandelbrot& mandelbrot, bool float32, bool smooth) {
        if (float32) {
            mandelbrot.set_precision(Mandelbrot::Precision::Float32);
        }
        if (smooth) {
            mandelbrot::ColorSettings color = mandelbrot.color_settings();
            color.palette = "classic";
            color.smooth = true;
            mandelbrot.set_color_settings(color);
        }
    };

    const auto run_case = [&](int width, int height, int maxit, double z0, double z1,
                              double center_x, double center_y, bool float32,
                              bool smooth, bool with_iterations,
                              Mandelbrot::Schedule schedule,
                              const Mandelbrot::FrameReuseOptions& options,
                              bool expect_rational, int expected_p, int expected_q,
                              bool expect_active) -> Mandelbrot::FrameReuseStats {
        Mandelbrot subject(width, height, maxit, 2);
        configure(subject, float32, smooth);
        subject.set_schedule(schedule);
        const std::size_t stride = static_cast<std::size_t>(subject.storage_width()) * 3;
        const std::size_t iter_stride =
            static_cast<std::size_t>(subject.storage_width()) * sizeof(std::int32_t);
        const std::size_t color_bytes = static_cast<std::size_t>(height) * stride;
        const std::size_t iter_count =
            static_cast<std::size_t>(height) * subject.storage_width();
        std::vector<uint8_t> first(color_bytes, 0xA5);
        std::vector<uint8_t> second(color_bytes, 0x5A);
        std::vector<std::uint8_t> reference_colors(color_bytes, 0xCC);
        std::vector<std::int32_t> first_iterations;
        std::vector<std::int32_t> second_iterations;
        std::vector<std::int32_t> reference_iterations;
        if (with_iterations) {
            first_iterations.assign(iter_count, 7);
            second_iterations.assign(iter_count, 9);
            reference_iterations.assign(iter_count, 11);
        }

        subject.setView(z0, center_x, center_y);
        subject.generate_frame({
            .bgr = first.data(),
            .bgr_stride = stride,
            .iterations = with_iterations ? first_iterations.data() : nullptr,
            .iterations_stride = with_iterations ? iter_stride : 0,
        });
        subject.setView(z1, center_x, center_y);
        Mandelbrot::FrameReuseStats stats;
        subject.generate_frame_reusing({
            .bgr = second.data(),
            .bgr_stride = stride,
            .iterations = with_iterations ? second_iterations.data() : nullptr,
            .iterations_stride = with_iterations ? iter_stride : 0,
        }, {
            .bgr = first.data(),
            .bgr_stride = stride,
            .iterations = with_iterations ? first_iterations.data() : nullptr,
            .iterations_stride = with_iterations ? iter_stride : 0,
        }, &stats, options);

        Mandelbrot reference(width, height, maxit, 2);
        configure(reference, float32, smooth);
        reference.setView(z1, center_x, center_y);
        reference.generate_frame({
            .bgr = reference_colors.data(),
            .bgr_stride = stride,
            .iterations = with_iterations ? reference_iterations.data() : nullptr,
            .iterations_stride = with_iterations ? iter_stride : 0,
        });

        CHECK(second == reference_colors);
        if (with_iterations) {
            CHECK(second_iterations == reference_iterations);
        }
        CHECK(stats.attempted);
        CHECK(stats.rational == expect_rational);
        CHECK(stats.active == expect_active);
        if (expect_rational) {
            CHECK(stats.ratio_numerator == expected_p);
            CHECK(stats.ratio_denominator == expected_q);
            CHECK(stats.total_pixels ==
                  static_cast<std::int64_t>(subject.storage_width()) * height);
            CHECK(stats.reused_pixels > 0);
        } else {
            CHECK(stats.reused_pixels == 0);
            CHECK(!stats.threshold_met);
        }
        return stats;
    };

    Mandelbrot::FrameReuseOptions defaults;

    // 2x zoom-in: 25% of pixels are reusable and pass the default threshold.
    const auto stats2 = run_case(128, 96, 96, 1.0, 2.0, cx, cy, false, false, true,
                                 Mandelbrot::Schedule::Tiled, defaults, true, 2, 1, true);
    CHECK(stats2.threshold_met);
    CHECK(stats2.reuse_fraction > 0.24 && stats2.reuse_fraction < 0.26);
    CHECK(stats2.reused_pixels > 0);

    // Same pair with PerRow scheduling and without iterations output.
    run_case(128, 96, 96, 1.0, 2.0, cx, cy, false, false, false,
             Mandelbrot::Schedule::PerRow, defaults, true, 2, 1, true);

    // Non-power-of-two rational ratios (1.5x and 3x) and zoom-out (1/2, 2/3).
    run_case(128, 96, 64, 1000.0, 1500.0, cx, cy, false, false, true,
             Mandelbrot::Schedule::Tiled, defaults, true, 3, 2, true);
    run_case(128, 96, 64, 1000.0, 3000.0, cx, cy, false, false, true,
             Mandelbrot::Schedule::Tiled, defaults, true, 3, 1, true);
    run_case(128, 96, 64, 2.0, 1.0, cx, cy, false, false, true,
             Mandelbrot::Schedule::Tiled, defaults, true, 1, 2, true);
    run_case(128, 96, 64, 3.0, 2.0, cx, cy, false, false, true,
             Mandelbrot::Schedule::Tiled, defaults, true, 2, 3, true);

    // 4x zoom-in is 6.25% reusable and passes the 3% default threshold.
    run_case(128, 96, 64, 1.0, 4.0, cx, cy, false, false, true,
             Mandelbrot::Schedule::Tiled, defaults, true, 4, 1, true);

    // 8x zoom-in is only 1.5625% reusable: a rational plan is found but the
    // default threshold rejects it (normal full render); forcing a zero
    // threshold enables it and still matches the reference.
    const auto stats8 = run_case(128, 96, 64, 1.0, 8.0, cx, cy, false, false, true,
                                  Mandelbrot::Schedule::Tiled, defaults, true, 8, 1,
                                  false);
    CHECK(!stats8.threshold_met);
    CHECK(stats8.reuse_fraction > 0.014 && stats8.reuse_fraction < 0.017);
    Mandelbrot::FrameReuseOptions forced;
    forced.min_fraction = 0.0;
    run_case(128, 96, 64, 1.0, 8.0, cx, cy, false, false, true,
             Mandelbrot::Schedule::Tiled, forced, true, 8, 1, true);

    // Static view (1x ratio) reuses the complete frame.
    const auto stats_static = run_case(128, 96, 48, 1.0, 1.0, cx, cy, false, false, true,
                                       Mandelbrot::Schedule::Tiled, defaults, true, 1, 1,
                                       true);
    CHECK(stats_static.reuse_fraction == 1.0);
    CHECK(stats_static.reused_pixels == stats_static.total_pixels);

    // Irrational ratio: no rational plan, normal render.
    const auto stats_free = run_case(128, 96, 48, 1.0, 1.4142135623730951, cx, cy,
                                     false, false, false, Mandelbrot::Schedule::Tiled,
                                     defaults, false, 0, 0, false);
    CHECK(stats_free.attempted);

    // Odd requested dimensions with storage padding still match the fresh
    // render across the padded storage rows.
    run_case(131, 97, 64, 1.0, 2.0, cx, cy, false, false, true,
             Mandelbrot::Schedule::Tiled, defaults, true, 2, 1, true);

    // Float32 coordinates and smooth coloring use the same verified mapping.
    run_case(128, 96, 64, 1.0, 2.0, cx, cy, true, false, true,
             Mandelbrot::Schedule::Tiled, defaults, true, 2, 1, true);
    run_case(128, 96, 64, 1.0, 2.0, cx, cy, false, true, true,
             Mandelbrot::Schedule::Tiled, defaults, true, 2, 1, true);

    // A setting change invalidates reuse even for the same rational ratio.
    {
        Mandelbrot mandelbrot(96, 64, 48, 2);
        const std::size_t stride = static_cast<std::size_t>(mandelbrot.storage_width()) * 3;
        std::vector<uint8_t> first(static_cast<std::size_t>(64) * stride);
        std::vector<uint8_t> second(static_cast<std::size_t>(64) * stride);
        std::vector<uint8_t> reference(static_cast<std::size_t>(64) * stride);
        mandelbrot.setView(1.0, cx, cy);
        mandelbrot.generate_into(first.data(), stride);
        mandelbrot::ColorSettings changed = mandelbrot.color_settings();
        changed.palette = "grayscale";
        mandelbrot.set_color_settings(changed);
        mandelbrot.setView(2.0, cx, cy);
        Mandelbrot::FrameReuseStats stats;
        mandelbrot.generate_frame_reusing(
            {.bgr = second.data(), .bgr_stride = stride},
            {.bgr = first.data(), .bgr_stride = stride}, &stats);
        CHECK(!stats.attempted);
        CHECK(!stats.active);
        Mandelbrot fresh(96, 64, 48, 2);
        fresh.set_color_settings(changed);
        fresh.setView(2.0, cx, cy);
        fresh.generate_into(reference.data(), stride);
        CHECK(second == reference);
    }

    // Center changes and in-place target/source buffers also fall back cleanly.
    {
        Mandelbrot mandelbrot(96, 64, 48, 2);
        const std::size_t stride = static_cast<std::size_t>(mandelbrot.storage_width()) * 3;
        std::vector<uint8_t> first(static_cast<std::size_t>(64) * stride);
        std::vector<uint8_t> second(static_cast<std::size_t>(64) * stride);
        std::vector<uint8_t> reference(static_cast<std::size_t>(64) * stride);
        mandelbrot.setView(1.0, cx, cy);
        mandelbrot.generate_into(first.data(), stride);
        mandelbrot.setView(2.0, cx + 0.2, cy);
        Mandelbrot::FrameReuseStats stats;
        mandelbrot.generate_frame_reusing(
            {.bgr = second.data(), .bgr_stride = stride},
            {.bgr = first.data(), .bgr_stride = stride}, &stats);
        CHECK(!stats.attempted);
        CHECK(!stats.active);
        Mandelbrot fresh(96, 64, 48, 2);
        fresh.setView(2.0, cx + 0.2, cy);
        fresh.generate_into(reference.data(), stride);
        CHECK(second == reference);

        // Same buffer as both source and destination: reuse must be skipped
        // and the full render must overwrite it correctly.
        mandelbrot.setView(1.0, cx, cy);
        mandelbrot.generate_into(second.data(), stride);
        mandelbrot.setView(2.0, cx, cy);
        mandelbrot.generate_frame_reusing(
            {.bgr = second.data(), .bgr_stride = stride},
            {.bgr = second.data(), .bgr_stride = stride}, &stats);
        CHECK(!stats.attempted);
        CHECK(!stats.active);
        Mandelbrot fresh2(96, 64, 48, 2);
        fresh2.setView(2.0, cx, cy);
        fresh2.generate_into(reference.data(), stride);
        CHECK(second == reference);

        // generate_into_reusing() convenience wrapper works for 2x.
        std::vector<uint8_t> before(static_cast<std::size_t>(64) * stride);
        std::vector<uint8_t> after(static_cast<std::size_t>(64) * stride);
        mandelbrot.setView(1.0, cx, cy);
        mandelbrot.generate_into(before.data(), stride);
        mandelbrot.setView(2.0, cx, cy);
        Mandelbrot::FrameReuseStats wrapper_stats;
        mandelbrot.generate_into_reusing(after.data(), stride, before.data(), stride,
                                         &wrapper_stats);
        CHECK(wrapper_stats.active);
        CHECK(wrapper_stats.ratio_numerator == 2 && wrapper_stats.ratio_denominator == 1);
        CHECK(after == reference);
    }
}

void test_mandelbrot_constructor_validation() {
    bool threw = false;
    try {
        Mandelbrot invalid_max_iter(16, 16, 0);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    threw = false;
    try {
        Mandelbrot invalid_width(0, 16, 16);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    threw = false;
    try {
        Mandelbrot invalid_height(16, 0, 16);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    threw = false;
    try {
        Mandelbrot invalid_max_iter_range(16, 16, 1000001);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    threw = false;
    try {
        Mandelbrot invalid_width_range(32769, 16, 16);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    threw = false;
    try {
        Mandelbrot invalid_threads_negative(16, 16, 16, -1);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    threw = false;
    try {
        Mandelbrot invalid_threads_range(16, 16, 16, 1025);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    Mandelbrot threaded(16, 16, 16, 3);
    CHECK(threaded.thread_count() == 3);
}

} // namespace

auto main() -> int {
    test_known_point_iterations();
    test_mandelbrot_known_points();
    test_crop_to_requested_width();
    test_schedule_equivalence();
    test_thread_pool();
    test_kernel_selection();
    test_command_line_success();
    test_unified_config();
    test_command_line_high_precision_center_text();
    test_command_line_help();
    test_command_line_version();
    test_command_line_errors();
    test_command_line_boundaries_accepted();
    test_zoom_animation();
    test_color_system();
    test_smooth_color_kernels();
    test_kernel_matches_scalar();
    test_float32_kernels_match_scalar();
    test_forced_kernel_rendering();
    test_float32_rendering();
    test_float32_coordinate_quantization();
    test_backend_failure_fallback();
    test_backend_render_paths();
    test_backend_selection();
    test_backend_tiling();
    test_backend_band_failure_fallback();
    test_gpu_float64_policy();
    test_auto_gpu_perturbation_policy();
    test_multi_reference_glitch_rebase();
    test_early_escape_secondary_reference();
    test_generate_into();
    test_iterations_and_pixel_order();
    test_generate_region_matches_full_frame();
    test_palettes_and_cpu_double_single();
    test_video_codec_mapping();
    test_generate_frame_validation();
    test_frame_reuse();
    test_cancellation();
    test_kernel_rounding_ties();
    test_mandelbrot_constructor_validation();
    return 0;
}
