#include "PreviewSelftest.h"
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include "PreviewConfig.h"
#include "PreviewController.h"
#include "PreviewImageExport.h"
#include "RenderSettings.h"
#include "ViewSequence.h"

namespace mandelbrot_preview {
namespace {

auto wait_final(PreviewController& controller, PreviewFrame& frame,
                std::chrono::milliseconds timeout, std::string& error) -> bool {
    if (!controller.wait_for_final(frame, timeout)) {
        error = "timed out waiting for a final preview frame";
        return false;
    }
    if (frame.rgb.size() !=
        static_cast<std::size_t>(frame.width) * static_cast<std::size_t>(frame.height) * 3) {
        error = "preview frame RGB buffer has the wrong size";
        return false;
    }
    return true;
}

auto has_color(const PreviewFrame& frame) -> bool {
    for (std::size_t index = 0; index + 2 < frame.rgb.size(); index += 3) {
        if (frame.rgb[index] != 0 || frame.rgb[index + 1] != 0 || frame.rgb[index + 2] != 0) {
            return true;
        }
    }
    return false;
}

auto check(bool condition, const char* message, std::string& error) -> bool {
    if (condition) {
        return true;
    }
    error = message;
    return false;
}

} // namespace

auto run_preview_selftest(std::string& error) -> bool {
    PreviewController controller;
    controller.set_viewport(128, 72);

    RenderSettings settings;
    settings.width = 128;
    settings.height = 72;
    settings.max_iterations = 32;
    settings.threads = 1;
    settings.backend = "cpu";
    settings.precision = "float64";
    settings.color.palette = "blackbody";
    controller.apply_settings(settings);
    controller.set_view(1.0, -0.5, 0.0, "-0.5", "0");
    controller.request_final();
    PreviewFrame frame;
    if (!wait_final(controller, frame, std::chrono::seconds(10), error)) {
        return false;
    }
    if (!check(!frame.used_gpu && !frame.used_perturbation, "CPU shallow render flags", error) ||
        !check(frame.stage_count == 3 && frame.final, "CPU progressive stage metadata", error) ||
        !check(has_color(frame), "CPU render produced an all-black frame", error)) {
        return false;
    }

    // Interaction: pan/zoom updates the view and settles into a final frame.
    const double old_center_x = controller.center_x();
    const double old_center_y = controller.center_y();
    controller.pan_by_pixels(8.0, 4.0);
    if (!check(controller.center_x() != old_center_x &&
                   controller.center_y() != old_center_y,
               "pan did not move the preview center", error)) {
        return false;
    }
    controller.zoom_at(64.0, 36.0, 2.0);
    if (!check(std::fabs(controller.zoom() - 2.0) < 1e-12,
               "zoom_at did not zoom around the center", error)) {
        return false;
    }
    controller.tick(0.2);
    controller.request_final();
    if (!wait_final(controller, frame, std::chrono::seconds(10), error)) {
        return false;
    }

    // Animation playback: seek, play/pause and frame stepping.
    mandelbrot::ZoomAnimation animation = controller.animation();
    animation.start_zoom = 1.0;
    animation.end_zoom = 16.0;
    controller.set_animation(animation, 1.0, 10.0);
    controller.seek(0.0);
    if (!check(std::fabs(controller.zoom() - 1.0) < 1e-12, "animation seek(0) zoom", error)) {
        return false;
    }
    controller.seek(1.0);
    if (!check(std::fabs(controller.zoom() - 16.0) < 1e-9, "animation seek(1) zoom", error)) {
        return false;
    }
    controller.seek(0.5);
    if (!check(controller.zoom() > 1.0 && controller.zoom() < 16.0,
               "animation seek midpoint zoom", error)) {
        return false;
    }
    controller.seek(0.0);
    controller.step_frame(1);
    if (!check(controller.zoom() > 1.0 && controller.zoom() < 16.0,
               "animation step_frame zoom", error)) {
        return false;
    }
    controller.play();
    controller.tick(0.2);
    if (!check(controller.animation_playing() && controller.animation_progress() > 0.1,
               "animation playback did not advance", error)) {
        return false;
    }
    controller.pause();
    const double paused_zoom = controller.zoom();
    controller.tick(0.2);
    if (!check(controller.zoom() == paused_zoom && !controller.animation_playing(),
               "animation was not paused", error)) {
        return false;
    }
    controller.request_final();
    if (!wait_final(controller, frame, std::chrono::seconds(10), error)) {
        return false;
    }

    // Grayscale palette in RGB output.
    controller.set_palette("grayscale");
    if (!wait_final(controller, frame, std::chrono::seconds(10), error)) {
        return false;
    }
    bool grayscale = true;
    for (std::size_t index = 0; index + 2 < frame.rgb.size(); index += 3) {
        grayscale = grayscale && frame.rgb[index] == frame.rgb[index + 1] &&
                    frame.rgb[index] == frame.rgb[index + 2];
    }
    if (!check(grayscale, "grayscale palette did not produce gray pixels", error)) {
        return false;
    }

    // GPU realtime path when available (CPU/fallback is valid too).
    controller.set_backend("auto");
    controller.set_precision("float32");
    controller.set_palette("blackbody");
    controller.set_view(1.0, -0.5, 0.0, "-0.5", "0");
    controller.request_final();
    if (!wait_final(controller, frame, std::chrono::seconds(15), error)) {
        return false;
    }
    if (!check(frame.final &&
                   (frame.status.find("GPU realtime") != std::string::npos ||
                    frame.status.find("CPU") != std::string::npos),
               "unexpected backend status", error)) {
        return false;
    }

    // Deep view: settled frames use the CPU HP path when built, otherwise show
    // the precision-limited warning and still return a frame.
    controller.set_viewport(64, 36);
    controller.set_backend("cpu");
    controller.set_precision("double-single");
    controller.set_max_iterations(32);
    controller.set_view(1e16, mandelbrot::animation_center_x, mandelbrot::animation_center_y,
                        mandelbrot::animation_center_x_text,
                        mandelbrot::animation_center_y_text);
    controller.request_final();
    if (!wait_final(controller, frame, std::chrono::seconds(30), error)) {
        return false;
    }
#ifdef MANDELBROT_EXPLORER_WITH_HP
    if (!check(frame.used_perturbation && !frame.precision_limited,
               "deep preview did not use the HP perturbation path", error)) {
        return false;
    }
#else
    if (!check(!frame.used_perturbation && frame.precision_limited,
               "deep preview without HP did not flag precision limits", error)) {
        return false;
    }
#endif

    // Built-in presets, image export and config persistence are available to
    // the headless selftest in both video-enabled and video-free GUI builds.
    if (!check(!builtin_preview_presets().empty(), "no built-in preview presets", error)) {
        return false;
    }
    constexpr int image_width = 4;
    constexpr int image_height = 3;
    std::vector<std::uint8_t> rgb(static_cast<std::size_t>(image_width) * image_height * 3u,
                                  0x55);
    const std::string image_path = "preview_selftest_frame.png";
    std::remove(image_path.c_str());
    std::string image_error;
    if (!write_preview_frame_image(image_path, rgb.data(), image_width, image_height,
                                   static_cast<std::size_t>(image_width) * 3u,
                                   image_error)) {
        error = "selftest PNG export failed: " + image_error;
        return false;
    }
    std::remove(image_path.c_str());

    PreviewConfig config;
    config.settings = settings;
    config.zoom = 2.0;
    config.animation_duration = 1.5;
    config.animation_fps = 24.0;
    config.language = "zh";
    config.export_settings.frame_output = "selftest_frame.bmp";
    config.export_settings.quality = 70;
    config.bookmarks.push_back({"Selftest", 2.0, -0.5, 0.0, "-0.5", "0"});
    const std::string config_path = "preview_selftest_config.toml";
    std::remove(config_path.c_str());
    std::string config_error;
    if (!save_preview_config(config_path, config, config_error)) {
        error = "selftest config save failed: " + config_error;
        return false;
    }
    PreviewConfig loaded;
    if (!load_preview_config(config_path, loaded, config_error)) {
        error = "selftest config load failed: " + config_error;
        return false;
    }
    std::remove(config_path.c_str());
    if (!check(loaded.zoom == 2.0 && loaded.bookmarks.size() == 1 &&
                   loaded.bookmarks[0].name == "Selftest" &&
                   loaded.export_settings.quality == 70 && loaded.language == "zh",
               "selftest config roundtrip mismatch", error)) {
        return false;
    }
    controller.stop();
    return true;
}

} // namespace mandelbrot_preview
