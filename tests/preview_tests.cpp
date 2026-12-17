#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>
#include "PreviewConfig.h"
#include "PreviewController.h"
#include "PreviewImageExport.h"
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
    settings.color.palette = "blackbody";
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

    // Reusing the previous frame is allowed up to a 4x zoom change; beyond
    // that the old texture is discarded instead of being stretched further.
    controller.zoom_at(32.0, 18.0, 3.0);
    {
        const PreviewDisplayTransform zoomed3 = controller.display_transform();
        CHECK(zoomed3.valid);
        CHECK(std::fabs(zoomed3.scale_x - (1.0 / 3.0)) < 1e-9);
    }
    controller.zoom_at(32.0, 18.0, 2.0);
    CHECK(!controller.display_transform().valid);
    controller.request_final();
    CHECK(controller.wait_for_final(frame, 10s));
    CHECK(controller.display_transform().valid);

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

    // Holding an arrow key steps with draft-only previews and refines on
    // release via request_final().
    controller.seek(0.0);
    controller.step_frame(2, true);
    CHECK(controller.animation_progress() > 0.0);
    controller.request_final();
    CHECK(controller.wait_for_final(frame, 10s));
    CHECK(frame.final);

    // Linear easing uses a constant per-frame zoom ratio in the controller.
    mandelbrot::ZoomAnimation linear_animation = controller.animation();
    linear_animation.easing = mandelbrot::ZoomEasing::Linear;
    controller.set_animation(linear_animation, 1.0, 10.0);
    controller.seek(0.25);
    CHECK(std::fabs(controller.zoom() - std::pow(8.0, 0.25)) < 1e-9);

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

void test_unified_config_roundtrip() {
    PreviewConfig source;
    source.settings.width = 640;
    source.settings.height = 360;
    source.settings.max_iterations = 4321;
    source.settings.threads = 3;
    source.settings.backend = "cpu";
    source.settings.precision = "float32";
    source.settings.color.palette = "classic";
    source.settings.kernel = "avx2";
    source.settings.device = 1;
    source.settings.perturbation_threshold_ulps = 7.5;
    source.settings.gpu_bla = true;
    source.settings.multi_reference = false;
    source.settings.animation.start_zoom = 2.5;
    source.settings.animation.end_zoom = 1024.0;
    source.settings.animation.easing = mandelbrot::ZoomEasing::Linear;
    source.animation_duration = 3.25;
    source.animation_fps = 24.0;
    source.export_settings.video_output = "unified export.mp4";
    source.export_settings.frame_output = "keep frame.png";
    source.export_settings.codec = "h265";
    source.export_settings.quality = 77;
    source.export_settings.width = 1280;
    source.export_settings.height = 720;

    const mandelbrot::RenderJobConfig job = preview_config_to_render_job(source);
    CHECK(job.settings.width == 1280 && job.settings.height == 720);
    CHECK(job.fps == 24.0 && job.duration_seconds == 3.25);
    CHECK(job.output_file == "unified export.mp4");
    CHECK(job.codec == "h265" && job.quality == 77);
    CHECK(job.settings.animation.easing == mandelbrot::ZoomEasing::Linear);

    const std::string path = "preview_unified_config_test.toml";
    std::remove(path.c_str());
    std::string error;
    CHECK(mandelbrot::save_render_job_config(path, job, error));
    mandelbrot::RenderJobConfig loaded;
    CHECK(mandelbrot::load_render_job_config(path, loaded, error));
    CHECK(loaded.settings.width == 1280 && loaded.settings.height == 720);
    CHECK(loaded.settings.max_iterations == 4321);
    CHECK(loaded.settings.animation.start_zoom == 2.5);
    CHECK(loaded.settings.animation.end_zoom == 1024.0);
    CHECK(loaded.settings.animation.easing == mandelbrot::ZoomEasing::Linear);
    CHECK(loaded.fps == 24.0 && loaded.duration_seconds == 3.25);
    CHECK(loaded.output_file == "unified export.mp4");
    CHECK(loaded.codec == "h265" && loaded.quality == 77);

    // Applying the unified job updates render/export state but preserves the
    // preview viewport, UI settings, bookmarks and frame output path.
    PreviewConfig target;
    target.settings.width = 800;
    target.settings.height = 600;
    target.language = "en";
    target.show_sidebar = true;
    target.sidebar_width = 300.0;
    target.export_settings.frame_output = "existing frame.bmp";
    target.bookmarks = {{"Existing", 4.0, -0.6, 0.2, "-0.6", "0.2"}};
    target.zoom = 99.0;
    apply_render_job_to_preview_config(loaded, target);
    CHECK(target.settings.width == 800 && target.settings.height == 600);
    CHECK(target.settings.max_iterations == 4321);
    CHECK(target.animation_duration == 3.25 && target.animation_fps == 24.0);
    CHECK(target.export_settings.width == 1280 &&
          target.export_settings.height == 720);
    CHECK(target.export_settings.video_output == "unified export.mp4");
    CHECK(target.export_settings.codec == "h265");
    CHECK(target.export_settings.quality == 77);
    CHECK(target.zoom == 2.5);
    CHECK(target.language == "en");
    CHECK(target.show_sidebar);
    CHECK(target.sidebar_width == 300.0);
    CHECK(target.export_settings.frame_output == "existing frame.bmp");
    CHECK(target.bookmarks.size() == 1 && target.bookmarks[0].name == "Existing");

    // A preview config saved by the GUI can be imported by the CLI loader:
    // export_width/export_height and the export_* fields win over viewport data.
    const std::string preview_path = "preview_config_as_unified_test.toml";
    CHECK(save_preview_config(preview_path, source, error));
    mandelbrot::RenderJobConfig from_preview;
    CHECK(mandelbrot::load_render_job_config(preview_path, from_preview, error));
    CHECK(from_preview.settings.width == 1280 &&
          from_preview.settings.height == 720);
    CHECK(from_preview.fps == 24.0 && from_preview.duration_seconds == 3.25);
    CHECK(from_preview.output_file == "unified export.mp4");
    CHECK(from_preview.codec == "h265" && from_preview.quality == 77);
    std::remove(preview_path.c_str());

    // CLI codec aliases are canonicalized for preview persistence.
    mandelbrot::RenderJobConfig alias_job = loaded;
    alias_job.codec = "avc1";
    PreviewConfig alias_target;
    apply_render_job_to_preview_config(alias_job, alias_target);
    CHECK(alias_target.export_settings.codec == "h264");
    std::remove(path.c_str());
}

void test_preview_config_roundtrip() {
    const std::string path = "preview_config_test.toml";
    std::remove(path.c_str());
    const PreviewConfig defaults;
    CHECK(defaults.export_settings.width == 1920);
    CHECK(defaults.export_settings.height == 1080);
    CHECK(defaults.sidebar_width == 360.0);
    PreviewConfig expected;
    expected.settings.width = 640;
    expected.settings.height = 360;
    expected.settings.max_iterations = 4321;
    expected.settings.threads = 3;
    expected.settings.backend = "cpu";
    expected.settings.precision = "float32";
    expected.settings.color.palette = "custom";
    expected.settings.color.stops = {
        {{0, 0, 0}, 0.0}, {{255, 0, 0}, 0.25}, {{255, 255, 255}, 1.0}};
    expected.settings.color.cycle = 48;
    expected.settings.color.smooth = true;
    expected.settings.color.interior_color = {0x10, 0x20, 0x30};
    expected.settings.kernel = "avx2";
    expected.settings.device = 1;
    expected.settings.perturbation_threshold_ulps = 7.5;
    expected.settings.gpu_bla = true;
    expected.settings.multi_reference = false;
    expected.settings.animation.center_x = mandelbrot::animation_center_x;
    expected.settings.animation.center_y = mandelbrot::animation_center_y;
    expected.settings.animation.start_zoom = 2.5;
    expected.settings.animation.end_zoom = 1024.0;
    expected.settings.animation.easing = mandelbrot::ZoomEasing::Linear;
    expected.settings.center_x_text = mandelbrot::animation_center_x_text;
    expected.settings.center_y_text = mandelbrot::animation_center_y_text;
    expected.zoom = 42.0;
    expected.animation_duration = 3.25;
    expected.animation_fps = 24.0;
    expected.show_sidebar = false;
    expected.sidebar_width = 512.5;
    expected.language = "zh";
    expected.export_settings.video_output = "my video output.mp4";
    expected.export_settings.frame_output = "frame out.png";
    expected.export_settings.codec = "h265";
    expected.export_settings.quality = 77;
    expected.export_settings.width = 1280;
    expected.export_settings.height = 720;
    expected.bookmarks = {
        {"Home view", 4.0, -0.6, 0.2, "-0.6", "0.2"},
        {"Deep view", 1e16, mandelbrot::animation_center_x,
         mandelbrot::animation_center_y, mandelbrot::animation_center_x_text,
         mandelbrot::animation_center_y_text},
    };

    std::string error;
    CHECK(save_preview_config(path, expected, error));
    CHECK(error.empty());
    PreviewConfig loaded;
    CHECK(load_preview_config(path, loaded, error));
    CHECK(error.empty());
    CHECK(loaded.settings.width == expected.settings.width);
    CHECK(loaded.settings.height == expected.settings.height);
    CHECK(loaded.settings.max_iterations == expected.settings.max_iterations);
    CHECK(loaded.settings.threads == expected.settings.threads);
    CHECK(loaded.settings.backend == expected.settings.backend);
    CHECK(loaded.settings.precision == expected.settings.precision);
    CHECK(loaded.settings.color.palette == expected.settings.color.palette);
    CHECK(loaded.settings.color.stops.size() == expected.settings.color.stops.size());
    for (std::size_t index = 0; index < expected.settings.color.stops.size(); ++index) {
        CHECK(loaded.settings.color.stops[index].position ==
              expected.settings.color.stops[index].position);
        CHECK(loaded.settings.color.stops[index].rgb ==
              expected.settings.color.stops[index].rgb);
    }
    CHECK(loaded.settings.color.cycle == expected.settings.color.cycle);
    CHECK(loaded.settings.color.smooth == expected.settings.color.smooth);
    CHECK(loaded.settings.color.interior_color ==
          expected.settings.color.interior_color);
    CHECK(loaded.settings.kernel == expected.settings.kernel);
    CHECK(loaded.settings.device == expected.settings.device);
    CHECK(std::fabs(loaded.settings.perturbation_threshold_ulps - 7.5) < 1e-12);
    CHECK(loaded.settings.gpu_bla == expected.settings.gpu_bla);
    CHECK(loaded.settings.multi_reference == expected.settings.multi_reference);
    CHECK(loaded.settings.animation.center_x == expected.settings.animation.center_x);
    CHECK(loaded.settings.animation.center_y == expected.settings.animation.center_y);
    CHECK(loaded.settings.animation.start_zoom == expected.settings.animation.start_zoom);
    CHECK(loaded.settings.animation.end_zoom == expected.settings.animation.end_zoom);
    CHECK(loaded.settings.animation.easing == expected.settings.animation.easing);
    CHECK(loaded.settings.center_x_text == expected.settings.center_x_text);
    CHECK(loaded.settings.center_y_text == expected.settings.center_y_text);
    CHECK(loaded.zoom == expected.zoom);
    CHECK(loaded.animation_duration == expected.animation_duration);
    CHECK(loaded.animation_fps == expected.animation_fps);
    CHECK(loaded.show_sidebar == expected.show_sidebar);
    CHECK(loaded.sidebar_width == expected.sidebar_width);
    CHECK(loaded.language == expected.language);
    CHECK(loaded.export_settings.video_output == expected.export_settings.video_output);
    CHECK(loaded.export_settings.frame_output == expected.export_settings.frame_output);
    CHECK(loaded.export_settings.codec == expected.export_settings.codec);
    CHECK(loaded.export_settings.quality == expected.export_settings.quality);
    CHECK(loaded.export_settings.width == expected.export_settings.width);
    CHECK(loaded.export_settings.height == expected.export_settings.height);
    CHECK(loaded.bookmarks.size() == expected.bookmarks.size());
    for (std::size_t index = 0; index < expected.bookmarks.size(); ++index) {
        CHECK(loaded.bookmarks[index].name == expected.bookmarks[index].name);
        CHECK(loaded.bookmarks[index].zoom == expected.bookmarks[index].zoom);
        CHECK(loaded.bookmarks[index].center_x == expected.bookmarks[index].center_x);
        CHECK(loaded.bookmarks[index].center_y == expected.bookmarks[index].center_y);
        CHECK(loaded.bookmarks[index].center_x_text ==
              expected.bookmarks[index].center_x_text);
        CHECK(loaded.bookmarks[index].center_y_text ==
              expected.bookmarks[index].center_y_text);
    }

    // A missing file is not an error and leaves existing values untouched.
    PreviewConfig untouched;
    untouched.zoom = 123.0;
    error.clear();
    CHECK(load_preview_config("preview_config_missing_test.toml", untouched, error));
    CHECK(untouched.zoom == 123.0);
    CHECK(error.empty());

    // Malformed TOML values are rejected with a clear error.
    const std::string bad_path = "preview_config_bad_test.toml";
    {
        std::ofstream bad(bad_path, std::ios::binary | std::ios::trunc);
        bad << "version = 1\n[render]\nmax_iterations = \"oops\"\n";
    }
    PreviewConfig bad;
    CHECK(!load_preview_config(bad_path, bad, error));
    CHECK(!error.empty());
    std::remove(bad_path.c_str());
    {
        std::ofstream bad_language(bad_path, std::ios::binary | std::ios::trunc);
        bad_language << "version = 1\n[preview]\nlanguage = \"fr\"\n";
    }
    CHECK(!load_preview_config(bad_path, bad, error));
    CHECK(error.find("language") != std::string::npos);
    std::remove(bad_path.c_str());
    {
        std::ofstream bad_sidebar(bad_path, std::ios::binary | std::ios::trunc);
        bad_sidebar << "version = 1\n[preview]\nsidebar_width = 0\n";
    }
    CHECK(!load_preview_config(bad_path, bad, error));
    CHECK(error.find("sidebar width") != std::string::npos);
    std::remove(bad_path.c_str());

    // Missing sections keep defaults; malformed easing is rejected.
    const std::string minimal_path = "preview_config_minimal_test.toml";
    {
        std::ofstream minimal(minimal_path, std::ios::binary | std::ios::trunc);
        minimal << "version = 1\n";
    }
    PreviewConfig minimal;
    error.clear();
    CHECK(load_preview_config(minimal_path, minimal, error));
    CHECK(minimal.settings.animation.easing == mandelbrot::ZoomEasing::Smoothstep);
    CHECK(minimal.settings.color.palette == "blackbody");
    CHECK(minimal.sidebar_width == 360.0);
    std::remove(minimal_path.c_str());

    {
        std::ofstream bad_easing(bad_path, std::ios::binary | std::ios::trunc);
        bad_easing << "version = 1\n[animation]\neasing = \"bounce\"\n";
    }
    CHECK(!load_preview_config(bad_path, bad, error));
    CHECK(error.find("animation easing") != std::string::npos);
    std::remove(bad_path.c_str());

    const auto presets = builtin_preview_presets();
    CHECK(presets.size() >= 5);
    for (const PreviewBookmark& preset : presets) {
        CHECK(!preset.name.empty());
        CHECK(preset.zoom > 0.0);
        CHECK(std::isfinite(preset.center_x) && std::isfinite(preset.center_y));
        CHECK(!preset.center_x_text.empty() && !preset.center_y_text.empty());
    }
    std::remove(path.c_str());
}

auto read_bytes(const std::string& path) -> std::vector<std::uint8_t> {
    std::ifstream file(path, std::ios::binary);
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(file), {});
}

auto read_u32_be(const std::uint8_t* data) -> std::uint32_t {
    return (static_cast<std::uint32_t>(data[0]) << 24) |
           (static_cast<std::uint32_t>(data[1]) << 16) |
           (static_cast<std::uint32_t>(data[2]) << 8) |
           static_cast<std::uint32_t>(data[3]);
}

auto read_u32_le(const std::uint8_t* data) -> std::uint32_t {
    return static_cast<std::uint32_t>(data[0]) |
           (static_cast<std::uint32_t>(data[1]) << 8) |
           (static_cast<std::uint32_t>(data[2]) << 16) |
           (static_cast<std::uint32_t>(data[3]) << 24);
}

auto test_crc32(const std::uint8_t* data, std::size_t size) -> std::uint32_t {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t index = 0; index < size; ++index) {
        crc ^= data[index];
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 1u) != 0u ? (0xEDB88320u ^ (crc >> 1)) : (crc >> 1);
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

void test_preview_image_export() {
    constexpr int width = 5;
    constexpr int height = 3;
    constexpr std::size_t row_bytes = static_cast<std::size_t>(width) * 3u;
    constexpr std::size_t stride = row_bytes + 2u;
    std::vector<std::uint8_t> pixels(stride * static_cast<std::size_t>(height), 0xAA);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const std::size_t offset = static_cast<std::size_t>(y) * stride +
                                       static_cast<std::size_t>(x) * 3u;
            pixels[offset] = static_cast<std::uint8_t>(x * 40 + y * 7);
            pixels[offset + 1] = static_cast<std::uint8_t>(x * 11 + y * 50);
            pixels[offset + 2] = static_cast<std::uint8_t>(x * 23 + y * 31);
        }
    }

    std::string error;
    const std::string png_path = "preview_image_test.png";
    std::remove(png_path.c_str());
    CHECK(write_preview_frame_image(png_path, pixels.data(), width, height, stride, error));
    const std::vector<std::uint8_t> png = read_bytes(png_path);
    CHECK(png.size() > 33);
    constexpr std::uint8_t signature[8] = {0x89, 0x50, 0x4E, 0x47,
                                           0x0D, 0x0A, 0x1A, 0x0A};
    CHECK(std::memcmp(png.data(), signature, 8) == 0);
    std::vector<std::uint8_t> idat;
    bool saw_ihdr = false;
    bool saw_iend = false;
    std::size_t offset = 8;
    while (offset + 12 <= png.size()) {
        const std::uint32_t length = read_u32_be(png.data() + offset);
        CHECK(offset + 12 + length <= png.size());
        const std::uint8_t* tag = png.data() + offset + 4;
        const std::uint8_t* data = png.data() + offset + 8;
        const std::uint32_t stored_crc = read_u32_be(data + length);
        std::vector<std::uint8_t> crc_data(tag, data + length);
        CHECK(test_crc32(crc_data.data(), crc_data.size()) == stored_crc);
        if (std::memcmp(tag, "IHDR", 4) == 0) {
            saw_ihdr = true;
            CHECK(length == 13);
            CHECK(read_u32_be(data) == static_cast<std::uint32_t>(width));
            CHECK(read_u32_be(data + 4) == static_cast<std::uint32_t>(height));
            CHECK(data[8] == 8 && data[9] == 2);
        } else if (std::memcmp(tag, "IDAT", 4) == 0) {
            idat.insert(idat.end(), data, data + length);
        } else if (std::memcmp(tag, "IEND", 4) == 0) {
            saw_iend = true;
            CHECK(length == 0);
        }
        offset += 12 + length;
    }
    CHECK(saw_ihdr && saw_iend && offset == png.size());
    CHECK(idat.size() > 6 && idat[0] == 0x78 && idat[1] == 0x01);
    std::vector<std::uint8_t> raw;
    std::size_t zlib_offset = 2;
    bool final_block = false;
    while (!final_block && zlib_offset + 5 <= idat.size()) {
        const std::uint8_t header = idat[zlib_offset++];
        CHECK((header & 0x06u) == 0);
        final_block = (header & 0x01u) != 0;
        const std::uint16_t length =
            static_cast<std::uint16_t>(idat[zlib_offset] |
                                       (idat[zlib_offset + 1] << 8));
        const std::uint16_t complement =
            static_cast<std::uint16_t>(idat[zlib_offset + 2] |
                                       (idat[zlib_offset + 3] << 8));
        CHECK(static_cast<std::uint16_t>(length ^ complement) == 0xFFFFu);
        zlib_offset += 4;
        CHECK(zlib_offset + length <= idat.size());
        raw.insert(raw.end(), idat.begin() + static_cast<std::ptrdiff_t>(zlib_offset),
                   idat.begin() + static_cast<std::ptrdiff_t>(zlib_offset + length));
        zlib_offset += length;
    }
    CHECK(final_block);
    CHECK(zlib_offset + 4 == idat.size());
    CHECK(raw.size() == static_cast<std::size_t>(height) * (row_bytes + 1));
    bool pixels_equal = true;
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* raw_row =
            raw.data() + static_cast<std::size_t>(y) * (row_bytes + 1);
        pixels_equal = pixels_equal && raw_row[0] == 0;
        for (std::size_t x = 0; x < row_bytes; ++x) {
            pixels_equal = pixels_equal &&
                           raw_row[1 + x] ==
                               pixels[static_cast<std::size_t>(y) * stride + x];
        }
    }
    CHECK(pixels_equal);
    std::remove(png_path.c_str());

    const std::string bmp_path = "preview_image_test.bmp";
    std::remove(bmp_path.c_str());
    CHECK(write_preview_frame_image(bmp_path, pixels.data(), width, height, stride, error));
    const std::vector<std::uint8_t> bmp = read_bytes(bmp_path);
    const std::size_t bmp_row = (row_bytes + 3u) & ~std::size_t{3};
    CHECK(bmp.size() == 54u + bmp_row * static_cast<std::size_t>(height));
    CHECK(bmp[0] == 'B' && bmp[1] == 'M');
    CHECK(read_u32_le(bmp.data() + 2) == bmp.size());
    CHECK(read_u32_le(bmp.data() + 10) == 54u);
    CHECK(read_u32_le(bmp.data() + 18) == static_cast<std::uint32_t>(width));
    CHECK(read_u32_le(bmp.data() + 22) == static_cast<std::uint32_t>(height));
    CHECK(bmp[28] == 24);
    bool bmp_pixels_equal = true;
    for (int y = 0; y < height; ++y) {
        const std::size_t file_row =
            static_cast<std::size_t>(height - 1 - y);
        const std::uint8_t* row_data = bmp.data() + 54u + file_row * bmp_row;
        for (int x = 0; x < width; ++x) {
            const std::size_t offset = static_cast<std::size_t>(y) * stride +
                                       static_cast<std::size_t>(x) * 3u;
            bmp_pixels_equal = bmp_pixels_equal &&
                               row_data[static_cast<std::size_t>(x) * 3u] ==
                                   pixels[offset + 2] &&
                               row_data[static_cast<std::size_t>(x) * 3u + 1u] ==
                                   pixels[offset + 1] &&
                               row_data[static_cast<std::size_t>(x) * 3u + 2u] ==
                                   pixels[offset];
        }
    }
    CHECK(bmp_pixels_equal);
    std::remove(bmp_path.c_str());

    CHECK(!write_preview_frame_image("preview_image_test.jpg", pixels.data(), width, height,
                                     stride, error));
    CHECK(!error.empty());
    CHECK(!write_preview_frame_image("no_such_directory/preview_image_test.png",
                                     pixels.data(), width, height, stride, error));
    CHECK(!error.empty());
}

void test_image_exporter() {
    const RenderSettings settings = make_cpu_settings(16, 12, 16);
    ImageExporter exporter;
    std::string error;
    const std::string path = "preview_image_exporter_test.png";
    std::remove(path.c_str());
    CHECK(exporter.start(settings, 1.0, -0.5, 0.0, "-0.5", "0", path, error));
    const auto deadline = std::chrono::steady_clock::now() + 20s;
    while (exporter.running() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(10ms);
    }
    const ImageExportProgress progress = exporter.progress();
    exporter.stop();
    CHECK(progress.state == ImageExportState::Completed);
    const std::vector<std::uint8_t> png = read_bytes(path);
    CHECK(png.size() > 24);
    CHECK(read_u32_be(png.data() + 16) == static_cast<std::uint32_t>(16));
    CHECK(read_u32_be(png.data() + 20) == static_cast<std::uint32_t>(12));
    std::remove(path.c_str());

    RenderSettings invalid = settings;
    invalid.width = 0;
    CHECK(!exporter.start(invalid, 1.0, -0.5, 0.0, "-0.5", "0", path, error));
    CHECK(!error.empty());
    CHECK(!exporter.running());

    const std::string cancel_path = "preview_image_exporter_cancel.png";
    std::remove(cancel_path.c_str());
    RenderSettings large = make_cpu_settings(480, 270, 64);
    CHECK(exporter.start(large, 1.0, -0.5, 0.0, "-0.5", "0", cancel_path, error));
    exporter.cancel();
    const auto cancel_deadline = std::chrono::steady_clock::now() + 20s;
    while (exporter.running() && std::chrono::steady_clock::now() < cancel_deadline) {
        std::this_thread::sleep_for(10ms);
    }
    const ImageExportProgress cancelled = exporter.progress();
    exporter.stop();
    CHECK(cancelled.state == ImageExportState::Cancelled);
    CHECK(!std::ifstream(cancel_path).good());
    std::remove(cancel_path.c_str());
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
    test_preview_config_roundtrip();
    test_unified_config_roundtrip();
    test_preview_image_export();
    test_image_exporter();
    test_preview_selftest();
    std::puts("preview tests passed");
    return 0;
}
