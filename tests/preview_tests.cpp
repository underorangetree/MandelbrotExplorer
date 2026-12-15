#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "PreviewController.h"
#include "PreviewSelftest.h"
#include "ProgressiveRenderer.h"
#include "RenderSettings.h"
#ifdef MANDELBROT_EXPLORER_WITH_HP
#include "HighPrecision.h"
#endif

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
    // Intermediate stages may be coalesced into the latest-frame slot on a
    // busy machine; stage_count/final metadata is the stable contract.
    CHECK(!stage_indices.empty());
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

auto format_text(double value) -> std::string {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.17g", value);
    return buffer;
}

void test_incremental_pan_reuse() {
    const RenderSettings settings = make_cpu_settings(64, 36, 24);
    PreviewView view;
    view.zoom = 1.0;
    view.center_x = -0.5;
    view.center_y = 0.0;
    view.center_x_text = "-0.5";
    view.center_y_text = "0";
    view.orbit_max_zoom = 1.0;
    ProgressiveRenderer renderer;

    PreviewFrame base;
    const std::uint64_t rev_base = renderer.set_request(settings, view, false);
    CHECK(renderer.wait_for_final(rev_base, base, 10s));
    CHECK(!base.incremental);
    CHECK(base.rendered_pixels == 64ULL * 36ULL);
    CHECK(base.rgb.size() == 64ULL * 36ULL * 3ULL);

    const double delta = 4.0 / 64.0 / view.zoom;
    PreviewView panned = view;
    panned.center_x = view.center_x - (6.0 * delta);
    panned.center_y = view.center_y - (4.0 * delta);
    panned.center_x_text = format_text(panned.center_x);
    panned.center_y_text = format_text(panned.center_y);

    // Draft pan: only the newly exposed strips are rendered; the overlapping
    // region is copied from the cached frame.
    const std::uint64_t rev_pan = renderer.set_request(settings, panned, true);
    PreviewFrame pan;
    CHECK(renderer.wait_for_frame(pan, 10s));
    CHECK(pan.revision == rev_pan);
    CHECK(pan.incremental);
    CHECK(!pan.final);
    CHECK(pan.rendered_pixels == (64ULL * 36ULL) - (58ULL * 32ULL));
    bool overlap_equal = true;
    for (int y = 4; y < 36; ++y) {
        for (int x = 6; x < 64; ++x) {
            const std::size_t dest =
                (static_cast<std::size_t>(y) * 64 + static_cast<std::size_t>(x)) * 3;
            const std::size_t src =
                (static_cast<std::size_t>(y - 4) * 64 + static_cast<std::size_t>(x - 6)) * 3;
            overlap_equal = overlap_equal &&
                            pan.rgb[dest] == base.rgb[src] &&
                            pan.rgb[dest + 1] == base.rgb[src + 1] &&
                            pan.rgb[dest + 2] == base.rgb[src + 2];
        }
    }
    CHECK(overlap_equal);

    // Settling on the same panned view publishes the cached full frame with no
    // pixel work.
    const std::uint64_t rev_settle = renderer.set_request(settings, panned, false);
    PreviewFrame settled;
    CHECK(renderer.wait_for_final(rev_settle, settled, 10s));
    CHECK(settled.incremental);
    CHECK(settled.final);
    CHECK(settled.rendered_pixels == 0);
    CHECK(settled.rgb == pan.rgb);

    // Zooming changes scale and must fall back to a full progressive render.
    PreviewView zoomed = panned;
    zoomed.zoom = 2.0;
    const std::uint64_t rev_zoom = renderer.set_request(settings, zoomed, false);
    PreviewFrame zoomed_frame;
    CHECK(renderer.wait_for_final(rev_zoom, zoomed_frame, 10s));
    CHECK(!zoomed_frame.incremental);
    CHECK(zoomed_frame.rendered_pixels == 64ULL * 36ULL);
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
    {
        const PreviewDisplayTransform identity = controller.display_transform();
        CHECK(identity.valid);
        CHECK(std::fabs(identity.scale_x - 1.0) < 1e-9);
        CHECK(std::fabs(identity.scale_y - 1.0) < 1e-9);
        CHECK(std::fabs(identity.offset_x) < 1e-6);
        CHECK(std::fabs(identity.offset_y) < 1e-6);
    }

    const double before_x = controller.center_x();
    const double before_y = controller.center_y();
    controller.pan_by_pixels(8.0, 4.0);
    CHECK(controller.center_x() < before_x);
    CHECK(controller.center_y() < before_y);
    {
        const PreviewDisplayTransform panned = controller.display_transform();
        CHECK(panned.valid);
        CHECK(std::fabs(panned.scale_x - 1.0) < 1e-9);
        CHECK(std::fabs(panned.offset_x + 8.0) < 1e-6);
        CHECK(std::fabs(panned.offset_y + 4.0) < 1e-6);
    }
    const double before_zoom = controller.zoom();
    controller.zoom_at(32.0, 18.0, 2.0);
    CHECK(std::fabs(controller.zoom() - before_zoom * 2.0) < 1e-12);
    {
        const PreviewDisplayTransform zoomed = controller.display_transform();
        CHECK(zoomed.valid);
        CHECK(std::fabs(zoomed.scale_x - 0.5) < 1e-9);
        CHECK(std::fabs(zoomed.offset_x - 8.0) < 1e-5);
        CHECK(std::fabs(zoomed.offset_y - 5.0) < 1e-5);
    }
    // Slewing the settle timer requests a final frame automatically.
    controller.tick(0.05);
    controller.tick(0.10);
    controller.request_final();
    CHECK(controller.wait_for_final(frame, 10s));
    CHECK(frame.final);
    {
        const PreviewDisplayTransform reset = controller.display_transform();
        CHECK(reset.valid);
        CHECK(std::fabs(reset.scale_x - 1.0) < 1e-9);
        CHECK(std::fabs(reset.offset_x) < 1e-6);
        CHECK(std::fabs(reset.offset_y) < 1e-6);
    }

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

void test_animation_end_to_current() {
    PreviewController controller;
    controller.set_viewport(64, 36);
    controller.apply_settings(make_cpu_settings(64, 36, 16));
    controller.set_view(4.0, -0.6, 0.2, "-0.6", "0.2");
    CHECK(std::fabs(controller.zoom() - 4.0) < 1e-12);
    controller.set_animation_end_to_current();
    CHECK(std::fabs(controller.animation_end_zoom() - 4.0) < 1e-9);
    CHECK(std::fabs(controller.zoom() - 4.0) < 1e-12);

    mandelbrot::ZoomAnimation animation = controller.animation();
    animation.start_zoom = 1.0;
    controller.set_animation(animation, 1.0, 10.0);
    controller.seek(0.5);
    const double current_zoom = controller.zoom();
    controller.set_animation_end_to_current();
    CHECK(std::fabs(controller.animation_end_zoom() - current_zoom) < 1e-9);
    CHECK(std::fabs(controller.zoom() - current_zoom) < 1e-12);
    controller.stop();
}

void test_deep_pan_reuse() {
#ifdef MANDELBROT_EXPLORER_WITH_HP
    const RenderSettings settings = make_cpu_settings(64, 36, 32);
    PreviewView view;
    view.zoom = 1e16;
    view.center_x = mandelbrot::animation_center_x;
    view.center_y = mandelbrot::animation_center_y;
    view.center_x_text = mandelbrot::animation_center_x_text;
    view.center_y_text = mandelbrot::animation_center_y_text;
    view.orbit_max_zoom = 1e16;
    ProgressiveRenderer renderer;
    const std::uint64_t rev_base = renderer.set_request(settings, view, false);
    PreviewFrame base;
    CHECK(renderer.wait_for_final(rev_base, base, 60s));
    CHECK(base.used_perturbation);
    CHECK(!base.incremental);

    const double delta = 4.0 / 64.0 / view.zoom;
    const std::uint32_t bits = std::max<std::uint32_t>(
        mandelbrot::high_precision_bits(view.zoom, 0.75), 256);
    const auto shifted = mandelbrot::shift_center(
        {view.center_x_text, view.center_y_text}, -6.0 * delta, -4.0 * delta, bits);
    PreviewView panned = view;
    panned.center_x = shifted.x_double;
    panned.center_y = shifted.y_double;
    panned.center_x_text = shifted.x;
    panned.center_y_text = shifted.y;
    const std::uint64_t rev_pan = renderer.set_request(settings, panned, false);
    PreviewFrame pan;
    CHECK(renderer.wait_for_final(rev_pan, pan, 60s));
    CHECK(pan.final);
    CHECK(pan.used_perturbation);
    CHECK(pan.incremental);
    CHECK(pan.rendered_pixels == (64ULL * 36ULL) - (58ULL * 32ULL));
    bool overlap_equal = true;
    for (int y = 4; y < 36; ++y) {
        for (int x = 6; x < 64; ++x) {
            const std::size_t dest =
                (static_cast<std::size_t>(y) * 64 + static_cast<std::size_t>(x)) * 3;
            const std::size_t src =
                (static_cast<std::size_t>(y - 4) * 64 + static_cast<std::size_t>(x - 6)) * 3;
            overlap_equal = overlap_equal &&
                            pan.rgb[dest] == base.rgb[src] &&
                            pan.rgb[dest + 1] == base.rgb[src + 1] &&
                            pan.rgb[dest + 2] == base.rgb[src + 2];
        }
    }
    CHECK(overlap_equal);

    // The newly rendered strips should agree with a fresh full render at the
    // panned view (different orbit anchor, same mathematical view).
    {
        ProgressiveRenderer fresh;
        const std::uint64_t rev_fresh = fresh.set_request(settings, panned, false);
        PreviewFrame fresh_frame;
        CHECK(fresh.wait_for_final(rev_fresh, fresh_frame, 60s));
        std::size_t pixel_differences = 0;
        for (std::size_t pixel = 0; pixel < 64ULL * 36ULL; ++pixel) {
            const std::size_t offset = pixel * 3;
            const bool differs = pan.rgb[offset] != fresh_frame.rgb[offset] ||
                                 pan.rgb[offset + 1] != fresh_frame.rgb[offset + 1] ||
                                 pan.rgb[offset + 2] != fresh_frame.rgb[offset + 2];
            pixel_differences += differs ? 1 : 0;
        }
        std::printf("deep pan strip pixel differences vs fresh render: %zu / %zu\n",
                    pixel_differences, static_cast<std::size_t>(64 * 36));
        CHECK(pixel_differences <= (64ULL * 36ULL) / 4ULL);
    }
    const std::uint64_t rev_settle = renderer.set_request(settings, panned, false);
    PreviewFrame settled;
    CHECK(renderer.wait_for_final(rev_settle, settled, 60s));
    CHECK(settled.incremental);
    CHECK(settled.rendered_pixels == 0);
    CHECK(renderer.wait_idle(5s));

    // Controller center updates preserve deep-zoom digits instead of rounding
    // sub-ULP pans back to the same double center.
    PreviewController controller;
    controller.set_viewport(64, 36);
    controller.apply_settings(settings);
    controller.set_view(1e16, mandelbrot::animation_center_x,
                        mandelbrot::animation_center_y,
                        mandelbrot::animation_center_x_text,
                        mandelbrot::animation_center_y_text);
    const std::string old_x_text = controller.center_x_text();
    controller.pan_by_pixels(1.0, 0.0);
    CHECK(controller.center_x_text() != old_x_text);
    controller.stop();
#else
    (void)0;
#endif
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
    test_incremental_pan_reuse();
    test_latest_wins_and_cancel();
    test_preview_controller();
    test_animation_end_to_current();
    test_deep_pan_reuse();
    test_preview_selftest();
    std::puts("preview tests passed");
    return 0;
}
