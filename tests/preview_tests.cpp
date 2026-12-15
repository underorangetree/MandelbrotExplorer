#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "PreviewController.h"
#include "PreviewSelftest.h"
#include "ProgressiveRenderer.h"
#include "RenderSettings.h"

#define CHECK(condition)                                                                        \
    do {                                                                                        \
        if (!(condition)) {                                                                     \
            std::fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__); \
            std::abort();                                                                       \
        }                                                                                       \
    } while (false)

namespace {

using namespace mandelbrot_preview;
using namespace std::chrono_literals;

auto make_cpu_settings(int width, int height, int max_iterations) -> RenderSettings {
    RenderSettings settings;
    settings.width = width;
    settings.height = height;
    settings.max_iterations = max_iterations;
    settings.threads = 1;
    settings.backend = "cpu";
    settings.precision = "float64";
    settings.palette = "blackbody";
    return settings;
}

void test_view_precision_policy() {
    RenderSettings settings = make_cpu_settings(1920, 1080, 64);
    const auto shallow = compute_view_precision(settings, 1.0, -0.5, 0.0);
    CHECK(shallow.float64_min_step_ulps > 4.0);
    CHECK(shallow.float32_min_step_ulps > 2.0);
    CHECK(!shallow.needs_perturbation);
    CHECK(!shallow.precision_limited);
    CHECK(!shallow.double_single_limited);

    const auto deep = compute_view_precision(settings, 1e16, -0.5, 0.0);
    CHECK(deep.float64_min_step_ulps < 4.0);
    CHECK(deep.needs_perturbation);
    CHECK(deep.precision_limited);

    settings.precision = "float32";
    const auto fp32 = compute_view_precision(settings, 1e6, -0.5, 0.0);
    CHECK(fp32.float32_limited);
    CHECK(fp32.precision_limited);
    CHECK(fp32.needs_perturbation);

    settings.precision = "double-single";
    const auto ds_ok = compute_view_precision(settings, 1e9, -0.5, 0.0);
    CHECK(!ds_ok.double_single_limited);
    CHECK(!ds_ok.needs_perturbation);
    CHECK(!ds_ok.precision_limited);
    const auto ds_deep = compute_view_precision(settings, 1e12, -0.5, 0.0);
    CHECK(ds_deep.double_single_limited);
    CHECK(ds_deep.needs_perturbation);
    CHECK(ds_deep.precision_limited);
}

void test_progressive_stages() {
    const RenderSettings settings = make_cpu_settings(64, 36, 24);
    PreviewView view;
    view.zoom = 1.0;
    view.center_x = -0.5;
    view.center_y = 0.0;
    view.center_x_text = "-0.5";
    view.center_y_text = "0";
    view.orbit_max_zoom = 1.0;
    ProgressiveRenderer renderer;
    const std::uint64_t revision = renderer.set_request(settings, view, false);
    CHECK(revision != 0);

    std::vector<int> stage_indices;
    PreviewFrame frame;
    bool saw_final = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        if (!renderer.wait_for_frame(frame, 100ms)) {
            continue;
        }
        CHECK(frame.revision == revision);
        CHECK(frame.width > 0 && frame.height > 0);
        CHECK(frame.rgb.size() ==
              static_cast<std::size_t>(frame.width) * static_cast<std::size_t>(frame.height) * 3);
        stage_indices.push_back(frame.stage_index);
        if (frame.final) {
            saw_final = true;
            CHECK(frame.stage_count == 3);
            CHECK(frame.stage_index == 2);
            break;
        }
    }
    CHECK(saw_final);
    CHECK(stage_indices.size() >= 3);
    CHECK(stage_indices.front() == 0);
    CHECK(std::find(stage_indices.begin(), stage_indices.end(), 1) != stage_indices.end());
    CHECK(stage_indices.back() == 2);
    CHECK(renderer.wait_idle(5s));

    // Prefix stages: stage 0 is 1/4 resolution, stage 1 is 1/2, stage 2 full.
    const std::uint64_t draft_revision = renderer.set_request(settings, view, true);
    CHECK(renderer.wait_for_frame(frame, 5s));
    CHECK(frame.revision == draft_revision);
    CHECK(frame.stage_index == 0);
    CHECK(frame.stage_count == 3);
    CHECK(!frame.final);
    CHECK(frame.width == 64 / 4 && frame.height == 36 / 4);
    CHECK(renderer.wait_idle(5s));
}

void test_latest_wins_and_cancel() {
    const RenderSettings settings = make_cpu_settings(96, 54, 64);
    PreviewView view;
    view.zoom = 1.0;
    view.center_x = -0.5;
    view.center_y = 0.0;
    view.center_x_text = "-0.5";
    view.center_y_text = "0";
    ProgressiveRenderer renderer;

    for (int index = 0; index < 6; ++index) {
        view.center_x = -0.5 + index * 0.01;
        view.zoom = 1.0 + index;
        renderer.set_request(settings, view, true);
    }
    const std::uint64_t final_revision = renderer.set_request(settings, view, false);
    PreviewFrame frame;
    CHECK(renderer.wait_for_final(final_revision, frame, 10s));
    CHECK(frame.final);
    CHECK(frame.revision == final_revision);
    CHECK(frame.width == 96 && frame.height == 54);
    CHECK(frame.rgb.size() == static_cast<std::size_t>(96) * 54 * 3);
    CHECK(renderer.wait_idle(5s));
}

void test_preview_controller() {
    PreviewController controller;
    controller.set_viewport(64, 36);
    RenderSettings settings = make_cpu_settings(64, 36, 16);
    controller.apply_settings(settings);
    controller.set_view(1.0, -0.5, 0.0, "-0.5", "0");
    controller.request_final();
    PreviewFrame frame;
    CHECK(controller.wait_for_final(frame, 10s));
    CHECK(!frame.used_gpu);
    CHECK(!frame.used_perturbation);
    CHECK(frame.stage_count == 3);
    CHECK(frame.final);
    CHECK(controller.hud().final_frame);

    const double before_x = controller.center_x();
    const double before_y = controller.center_y();
    controller.pan_by_pixels(8.0, 4.0);
    CHECK(controller.center_x() < before_x);
    CHECK(controller.center_y() < before_y);
    const double before_zoom = controller.zoom();
    controller.zoom_at(32.0, 18.0, 2.0);
    CHECK(std::fabs(controller.zoom() - before_zoom * 2.0) < 1e-12);
    // Slewing the settle timer requests a final frame automatically.
    controller.tick(0.05);
    controller.tick(0.10);
    controller.request_final();
    CHECK(controller.wait_for_final(frame, 10s));
    CHECK(frame.final);

    mandelbrot::ZoomAnimation animation = controller.animation();
    animation.start_zoom = 1.0;
    animation.end_zoom = 8.0;
    controller.set_animation(animation, 1.0, 10.0);
    controller.seek(0.0);
    CHECK(std::fabs(controller.zoom() - 1.0) < 1e-12);
    controller.seek(1.0);
    CHECK(std::fabs(controller.zoom() - 8.0) < 1e-9);
    controller.seek(0.5);
    CHECK(controller.zoom() > 1.0 && controller.zoom() < 8.0);
    controller.seek(0.0);
    controller.step_frame(1);
    CHECK(controller.zoom() > 1.0 && controller.animation_progress() > 0.0);
    controller.step_frame(-1);
    CHECK(std::fabs(controller.animation_progress()) < 1e-12);
    controller.play();
    controller.tick(0.1);
    CHECK(controller.animation_playing());
    CHECK(controller.animation_progress() > 0.05);
    controller.pause();
    const double paused_zoom = controller.zoom();
    controller.tick(0.2);
    CHECK(controller.zoom() == paused_zoom);
    controller.request_final();
    CHECK(controller.wait_for_final(frame, 10s));

    controller.set_palette("grayscale");
    CHECK(controller.wait_for_final(frame, 10s));
    bool gray = true;
    for (std::size_t index = 0; index + 2 < frame.rgb.size(); index += 3) {
        gray = gray && frame.rgb[index] == frame.rgb[index + 1] &&
               frame.rgb[index] == frame.rgb[index + 2];
    }
    CHECK(gray);
    controller.set_palette("blackbody");

    controller.set_precision("double-single");
    controller.request_final();
    CHECK(controller.wait_for_final(frame, 10s));
    CHECK(frame.final);

    controller.set_view(1e16, mandelbrot::animation_center_x, mandelbrot::animation_center_y,
                        mandelbrot::animation_center_x_text,
                        mandelbrot::animation_center_y_text);
    controller.request_final();
    CHECK(controller.wait_for_final(frame, 30s));
#ifdef MANDELBROT_EXPLORER_WITH_HP
    CHECK(frame.used_perturbation);
    CHECK(!frame.precision_limited);
    CHECK(frame.status.find("CPU HP") != std::string::npos);
#else
    CHECK(!frame.used_perturbation);
    CHECK(frame.precision_limited);
    CHECK(frame.status.find("precision limited") != std::string::npos);
#endif
    controller.stop();
}

void test_preview_selftest() {
    std::string error;
    if (!run_preview_selftest(error)) {
        std::fprintf(stderr, "preview selftest failed: %s\n", error.c_str());
        std::abort();
    }
}

} // namespace

auto main() -> int {
    test_view_precision_policy();
    test_progressive_stages();
    test_latest_wins_and_cancel();
    test_preview_controller();
    test_preview_selftest();
    std::puts("preview tests passed");
    return 0;
}
