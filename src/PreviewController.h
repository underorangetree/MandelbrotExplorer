#pragma once
#include <chrono>
#include <cstdint>
#include <string>
#include "ProgressiveRenderer.h"
#include "RenderSettings.h"
#include "ViewSequence.h"

namespace mandelbrot_preview {

// Maps current viewport pixels to pixels of the last received frame texture:
//   frame_x = scale_x * viewport_x + offset_x
//   frame_y = scale_y * viewport_y + offset_y
// The window draws the old frame transformed by this until a new frame for
// the current view arrives (so pan moves immediately and zoom reuses the
// previous image while rendering).
struct PreviewDisplayTransform {
    bool valid = false;
    double scale_x = 1.0;
    double scale_y = 1.0;
    double offset_x = 0.0;
    double offset_y = 0.0;
    int frame_width = 0;
    int frame_height = 0;
};

// Snapshot of the data shown in the preview HUD.
struct PreviewHud {
    double fps = 0.0;
    double frame_ms = 0.0;
    double draft_ms = 0.0;
    int stage_index = 0;
    int stage_count = 1;
    bool final_frame = false;
    std::uint64_t revision = 0;
    std::uint64_t frames_dropped = 0;
    bool used_gpu = false;
    bool used_perturbation = false;
    bool precision_limited = false;
    std::string backend_name = "cpu";
    std::string device_name;
    std::string status;
    bool animation_playing = false;
};

// UI-agnostic state and interaction controller for the preview window. The
// GLFW/ImGui front end only translates input into these calls and uploads the
// RGB frames polled from the controller, so the interaction/animation logic is
// testable without a display (see PreviewSelftest and preview_tests).
class PreviewController {
public:
    PreviewController();
    ~PreviewController();
    PreviewController(const PreviewController&) = delete;
    auto operator=(const PreviewController&) -> PreviewController& = delete;

    // Configuration and viewport.
    void set_viewport(int width, int height);
    void apply_settings(const RenderSettings& settings);
    [[nodiscard]] auto settings() const -> const RenderSettings&;
    void set_backend(const std::string& backend);
    void set_precision(const std::string& precision);
    void set_palette(const std::string& palette);
    void set_color_settings(const mandelbrot::ColorSettings& color);
    void set_max_iterations(int max_iterations);
    void set_device(int device);
    void set_kernel(const std::string& kernel);
    void set_threads(int threads);
    void set_gpu_bla(bool enabled);
    void set_multi_reference(bool enabled);
    void retry_backend();

    // View and interaction.
    void set_view(double zoom, double center_x, double center_y,
                  const std::string& center_x_text = {},
                  const std::string& center_y_text = {});
    void reset_view();
    void pan_by_pixels(double dx, double dy);
    void zoom_at(double pixel_x, double pixel_y, double factor);
    void finish_interaction();
    [[nodiscard]] auto zoom() const -> double;
    [[nodiscard]] auto center_x() const -> double;
    [[nodiscard]] auto center_y() const -> double;
    [[nodiscard]] auto center_x_text() const -> const std::string&;
    [[nodiscard]] auto center_y_text() const -> const std::string&;
    [[nodiscard]] auto viewport_width() const -> int;
    [[nodiscard]] auto viewport_height() const -> int;

    // Animation playback.
    void set_animation(const mandelbrot::ZoomAnimation& animation,
                       double duration_seconds, double fps);
    [[nodiscard]] auto animation() const -> const mandelbrot::ZoomAnimation&;
    [[nodiscard]] auto animation_start_zoom() const -> double;
    [[nodiscard]] auto animation_end_zoom() const -> double;
    [[nodiscard]] auto animation_duration() const -> double;
    [[nodiscard]] auto animation_fps() const -> double;
    [[nodiscard]] auto animation_position() const -> double;
    [[nodiscard]] auto animation_progress() const -> double;
    [[nodiscard]] auto animation_playing() const -> bool;
    void play();
    void pause();
    void toggle_play();
    void seek(double progress01);
    // Steps by whole animation frames. draft_only keeps the worker busy with
    // cheap preview frames (used while an arrow key is held); call
    // request_final() when the hold ends to refine the current frame.
    void step_frame(int delta_frames, bool draft_only = false);
    // Uses the current view (center/zoom) as the animation endpoint without
    // moving the current view.
    void set_animation_end_to_current();

    // Frame pump and HUD.
    void tick(double delta_seconds);
    auto poll_frame(PreviewFrame& out) -> bool;
    [[nodiscard]] auto display_transform() const -> PreviewDisplayTransform;
    [[nodiscard]] auto hud() const -> PreviewHud;
    [[nodiscard]] auto current_revision() const -> std::uint64_t;
    void request_final();
    auto wait_for_final(PreviewFrame& out, std::chrono::milliseconds timeout) -> bool;
    void stop();

private:
    void request_render(bool interactive, bool draft_only);
    void note_interaction();
    void update_view_from_animation();
    void settings_changed();
    void shift_view_center(double offset_real, double offset_imag);
    void sync_display_transform();
    void capture_frame_metadata(const PreviewFrame& frame);
    [[nodiscard]] auto animation_end_zoom_value() const -> double;
    [[nodiscard]] auto animation_max_zoom() const -> double;

    RenderSettings settings_;
    double zoom_ = mandelbrot::animation_start_zoom;
    bool animation_driving_ = true;
    bool animation_playing_ = false;
    double animation_position_ = 0.0;
    double animation_duration_ = 10.0;
    double animation_fps_ = 60.0;
    bool pending_settle_ = false;
    bool scrub_draft_pending_ = false;
    double settle_delay_ = 0.0;
    double fps_smoothed_ = 0.0;
    std::uint64_t requested_revision_ = 0;
    bool frame_meta_valid_ = false;
    int frame_meta_width_ = 0;
    int frame_meta_height_ = 0;
    double frame_meta_zoom_ = 1.0;
    double frame_meta_center_x_ = 0.0;
    double frame_meta_center_y_ = 0.0;
    std::string frame_meta_center_x_text_;
    std::string frame_meta_center_y_text_;
    PreviewDisplayTransform display_transform_;
    ProgressiveRenderer renderer_;
};

} // namespace mandelbrot_preview
