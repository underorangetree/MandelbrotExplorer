#include "PreviewController.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include "MandelbrotLimits.h"
#ifdef MANDELBROT_EXPLORER_WITH_HP
#include "HighPrecision.h"
#endif

namespace mandelbrot_preview {
namespace {

auto format_double(double value) -> std::string {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.17g", value);
    return buffer;
}

auto clamp_zoom(double zoom) -> double {
    if (!(zoom > 0.0) || !std::isfinite(zoom)) {
        return mandelbrot::animation_start_zoom;
    }
    return std::clamp(zoom, 1e-12, 1e300);
}

// Stop reusing a previous frame once the current view is zoomed more than
// this factor away from the frame's own zoom. Beyond this the old texture is
// only a tiny, heavily magnified (or shrunken) patch and a fresh frame/loading
// placeholder is better than stretching stale pixels.
constexpr double max_reused_frame_zoom_ratio = 4.0;

} // namespace

PreviewController::PreviewController() {
    // The preview window sets the viewport to the canvas size each frame so the
    // rendered image fits the window; headless callers choose their own size.
    // Double-single gives GPU realtime frames at nearly float64 accuracy for
    // moderate depths and falls back to CPU float64 when no GPU is available;
    // deeper views settle on the CPU high-precision path.
    settings_.precision = "double-single";
    zoom_ = settings_.animation.start_zoom;
}

PreviewController::~PreviewController() {
    stop();
}

void PreviewController::stop() {
    renderer_.stop();
}

void PreviewController::set_viewport(int width, int height) {
    const int clamped_width =
        std::clamp(width, mandelbrot::min_dimension, mandelbrot::max_dimension);
    const int clamped_height =
        std::clamp(height, mandelbrot::min_dimension, mandelbrot::max_dimension);
    if (clamped_width == settings_.width && clamped_height == settings_.height &&
        requested_revision_ != 0) {
        return;
    }
    settings_.width = clamped_width;
    settings_.height = clamped_height;
    pending_settle_ = false;
    settle_delay_ = 0.0;
    request_render(false, animation_playing_);
}

void PreviewController::apply_settings(const RenderSettings& settings) {
    RenderSettings copy = settings;
    copy.width = std::clamp(copy.width, mandelbrot::min_dimension,
                            mandelbrot::max_dimension);
    copy.height = std::clamp(copy.height, mandelbrot::min_dimension,
                             mandelbrot::max_dimension);
    copy.max_iterations = std::clamp(copy.max_iterations,
                                     mandelbrot::min_iteration_count,
                                     mandelbrot::max_iteration_count);
    copy.threads = std::clamp(copy.threads, 0, mandelbrot::max_thread_count);
    if (copy.center_x_text.empty()) {
        copy.center_x_text = format_double(copy.animation.center_x);
    }
    if (copy.center_y_text.empty()) {
        copy.center_y_text = format_double(copy.animation.center_y);
    }
    settings_ = std::move(copy);
    if (animation_driving_) {
        update_view_from_animation();
    } else {
        zoom_ = clamp_zoom(zoom_);
    }
    pending_settle_ = false;
    settle_delay_ = 0.0;
    request_render(false, animation_playing_);
}

auto PreviewController::settings() const -> const RenderSettings& {
    return settings_;
}

void PreviewController::settings_changed() {
    pending_settle_ = false;
    settle_delay_ = 0.0;
    if (animation_playing_) {
        request_render(false, true);
    } else {
        request_render(false, false);
    }
}

void PreviewController::set_backend(const std::string& backend) {
    if (settings_.backend == backend) {
        return;
    }
    settings_.backend = backend;
    settings_changed();
}

void PreviewController::set_precision(const std::string& precision) {
    if (settings_.precision == precision) {
        return;
    }
    settings_.precision = precision;
    settings_changed();
}

void PreviewController::set_palette(const std::string& palette) {
    if (settings_.color.palette == palette) {
        return;
    }
    settings_.color.palette = palette;
    settings_changed();
}

void PreviewController::set_color_settings(const mandelbrot::ColorSettings& color) {
    if (mandelbrot::color_settings_equal(settings_.color, color)) {
        return;
    }
    settings_.color = color;
    settings_changed();
}

void PreviewController::set_max_iterations(int max_iterations) {
    const int clamped = std::clamp(max_iterations, mandelbrot::min_iteration_count,
                                   mandelbrot::max_iteration_count);
    if (settings_.max_iterations == clamped) {
        return;
    }
    settings_.max_iterations = clamped;
    settings_changed();
}

void PreviewController::set_device(int device) {
    if (settings_.device == device) {
        return;
    }
    settings_.device = device;
    settings_changed();
}

void PreviewController::set_kernel(const std::string& kernel) {
    if (settings_.kernel == kernel) {
        return;
    }
    settings_.kernel = kernel;
    settings_changed();
}

void PreviewController::set_threads(int threads) {
    const int clamped = std::clamp(threads, 0, mandelbrot::max_thread_count);
    if (settings_.threads == clamped) {
        return;
    }
    settings_.threads = clamped;
    settings_changed();
}

void PreviewController::set_gpu_bla(bool enabled) {
    if (settings_.gpu_bla == enabled) {
        return;
    }
    settings_.gpu_bla = enabled;
    settings_changed();
}

void PreviewController::set_multi_reference(bool enabled) {
    if (settings_.multi_reference == enabled) {
        return;
    }
    settings_.multi_reference = enabled;
    settings_changed();
}

void PreviewController::retry_backend() {
    renderer_.reset_backend();
    settings_changed();
}

void PreviewController::shift_view_center(double offset_real, double offset_imag) {
    if (offset_real == 0.0 && offset_imag == 0.0) {
        return;
    }
#ifdef MANDELBROT_EXPLORER_WITH_HP
    try {
        double max_zoom = std::max(zoom_, 1.0);
        if (animation_driving_) {
            max_zoom = std::max(max_zoom, animation_max_zoom());
        }
        const double magnitude =
            std::max(std::fabs(settings_.animation.center_x),
                     std::fabs(settings_.animation.center_y));
        const std::uint32_t bits = std::max<std::uint32_t>(
            mandelbrot::high_precision_bits(max_zoom, magnitude), 256);
        const mandelbrot::HighPrecisionCenterValue shifted = mandelbrot::shift_center(
            {settings_.center_x_text, settings_.center_y_text}, offset_real, offset_imag, bits);
        settings_.animation.center_x = shifted.x_double;
        settings_.animation.center_y = shifted.y_double;
        settings_.center_x_text = shifted.x;
        settings_.center_y_text = shifted.y;
        return;
    } catch (const std::exception&) {
        // Fall through to the double-precision update below.
    }
#endif
    settings_.animation.center_x += offset_real;
    settings_.animation.center_y += offset_imag;
    settings_.center_x_text = format_double(settings_.animation.center_x);
    settings_.center_y_text = format_double(settings_.animation.center_y);
}

void PreviewController::set_view(double zoom, double center_x, double center_y,
                                 const std::string& center_x_text,
                                 const std::string& center_y_text) {
    zoom_ = clamp_zoom(zoom);
    settings_.animation.center_x = center_x;
    settings_.animation.center_y = center_y;
    settings_.center_x_text =
        center_x_text.empty() ? format_double(center_x) : center_x_text;
    settings_.center_y_text =
        center_y_text.empty() ? format_double(center_y) : center_y_text;
    animation_driving_ = false;
    animation_playing_ = false;
    pending_settle_ = false;
    settle_delay_ = 0.0;
    request_render(false, false);
}

void PreviewController::reset_view() {
    zoom_ = clamp_zoom(settings_.animation.start_zoom);
    settings_.animation.center_x = mandelbrot::animation_center_x;
    settings_.animation.center_y = mandelbrot::animation_center_y;
    settings_.center_x_text = mandelbrot::animation_center_x_text;
    settings_.center_y_text = mandelbrot::animation_center_y_text;
    animation_driving_ = true;
    animation_playing_ = false;
    animation_position_ = 0.0;
    update_view_from_animation();
    pending_settle_ = false;
    settle_delay_ = 0.0;
    request_render(false, false);
}

void PreviewController::note_interaction() {
    pending_settle_ = true;
    settle_delay_ = 0.12;
    request_render(true, true);
}

void PreviewController::finish_interaction() {
    if (!pending_settle_) {
        return;
    }
    pending_settle_ = false;
    settle_delay_ = 0.0;
    request_render(false, false);
}

void PreviewController::pan_by_pixels(double dx, double dy) {
    if (dx == 0.0 && dy == 0.0) {
        return;
    }
    const double delta =
        4.0 / static_cast<double>(std::max(settings_.width, settings_.height)) / zoom_;
    shift_view_center(-(dx * delta), -(dy * delta));
    animation_driving_ = false;
    animation_playing_ = false;
    note_interaction();
}

void PreviewController::zoom_at(double pixel_x, double pixel_y, double factor) {
    if (!(factor > 0.0) || !std::isfinite(factor)) {
        return;
    }
    const double old_zoom = zoom_;
    const double new_zoom = clamp_zoom(old_zoom * factor);
    if (new_zoom == old_zoom) {
        return;
    }
    const double scale = 4.0 / static_cast<double>(std::max(settings_.width, settings_.height));
    const double old_delta = scale / old_zoom;
    const double new_delta = scale / new_zoom;
    const double dx = pixel_x - (0.5 * static_cast<double>(settings_.width));
    const double dy = pixel_y - (0.5 * static_cast<double>(settings_.height));
    shift_view_center(dx * (old_delta - new_delta), dy * (old_delta - new_delta));
    zoom_ = new_zoom;
    animation_driving_ = false;
    animation_playing_ = false;
    const bool deep_view =
        compute_view_precision(settings_, zoom_, settings_.animation.center_x,
                               settings_.animation.center_y)
            .needs_perturbation;
    if (frame_meta_valid_ && deep_view) {
        // At deep views a direct interactive draft would be blocky; keep the
        // previous full frame (scaled by display_transform) until the settled
        // HP/CPU refinement is computed.
        pending_settle_ = true;
        settle_delay_ = 0.12;
        sync_display_transform();
    } else {
        note_interaction();
    }
}

auto PreviewController::zoom() const -> double {
    return zoom_;
}

auto PreviewController::center_x() const -> double {
    return settings_.animation.center_x;
}

auto PreviewController::center_y() const -> double {
    return settings_.animation.center_y;
}

auto PreviewController::center_x_text() const -> const std::string& {
    return settings_.center_x_text;
}

auto PreviewController::center_y_text() const -> const std::string& {
    return settings_.center_y_text;
}

auto PreviewController::viewport_width() const -> int {
    return settings_.width;
}

auto PreviewController::viewport_height() const -> int {
    return settings_.height;
}

auto PreviewController::animation_end_zoom_value() const -> double {
    if (settings_.animation.end_zoom > 0.0) {
        return settings_.animation.end_zoom;
    }
    return mandelbrot::default_end_zoom(settings_.animation.start_zoom);
}

auto PreviewController::animation_max_zoom() const -> double {
    const double start = settings_.animation.start_zoom;
    const double end = animation_end_zoom_value();
    double result = std::max(zoom_, std::max(start, end));
    if (!(result > 0.0) || !std::isfinite(result)) {
        result = 1.0;
    }
    return result;
}

void PreviewController::update_view_from_animation() {
    const double duration = std::max(animation_duration_, 1e-9);
    const double total_frames = std::max(1.0, animation_duration_ * animation_fps_);
    const double last_frame = std::max(0.0, total_frames - 1.0);
    const double progress = std::clamp(animation_position_ / duration, 0.0, 1.0);
    const double frame = progress * last_frame;
    zoom_ = clamp_zoom(mandelbrot::animation_zoom(frame, total_frames, settings_.animation));
}

void PreviewController::capture_frame_metadata(const PreviewFrame& frame) {
    frame_meta_width_ = frame.width;
    frame_meta_height_ = frame.height;
    frame_meta_zoom_ = frame.zoom;
    frame_meta_center_x_ = frame.center_x;
    frame_meta_center_y_ = frame.center_y;
    frame_meta_center_x_text_ = frame.center_x_text;
    frame_meta_center_y_text_ = frame.center_y_text;
    frame_meta_valid_ = frame.width > 0 && frame.height > 0 && frame.zoom > 0.0;
    sync_display_transform();
}

void PreviewController::sync_display_transform() {
    display_transform_ = PreviewDisplayTransform{};
    if (!frame_meta_valid_ || frame_meta_width_ <= 0 || frame_meta_height_ <= 0 ||
        !(zoom_ > 0.0) || !std::isfinite(zoom_) || !(frame_meta_zoom_ > 0.0) ||
        !std::isfinite(frame_meta_zoom_)) {
        return;
    }
    const double view_width = static_cast<double>(std::max(1, settings_.width));
    const double view_height = static_cast<double>(std::max(1, settings_.height));
    const double frame_width = static_cast<double>(frame_meta_width_);
    const double frame_height = static_cast<double>(frame_meta_height_);
    const double zoom_ratio = zoom_ / frame_meta_zoom_;
    if (!(zoom_ratio > 0.0) || !std::isfinite(zoom_ratio) ||
        zoom_ratio > max_reused_frame_zoom_ratio ||
        zoom_ratio < (1.0 / max_reused_frame_zoom_ratio)) {
        return;
    }
    const double scale = (std::max(frame_width, frame_height) * frame_meta_zoom_) /
                         (std::max(view_width, view_height) * zoom_);
    if (!(scale > 0.0) || !std::isfinite(scale)) {
        return;
    }
    const double delta_frame =
        4.0 / std::max(frame_width, frame_height) / frame_meta_zoom_;
    double shift_x = 0.0;
    double shift_y = 0.0;
    bool have_shift = false;
#ifdef MANDELBROT_EXPLORER_WITH_HP
    if (frame_meta_center_x_text_ == settings_.center_x_text &&
        frame_meta_center_y_text_ == settings_.center_y_text) {
        have_shift = true;
    } else if (!frame_meta_center_x_text_.empty() &&
               !frame_meta_center_y_text_.empty() &&
               !settings_.center_x_text.empty() &&
               !settings_.center_y_text.empty()) {
        try {
            const double magnitude =
                std::max({std::fabs(frame_meta_center_x_), std::fabs(frame_meta_center_y_),
                          std::fabs(settings_.animation.center_x),
                          std::fabs(settings_.animation.center_y)});
            const std::uint32_t bits = std::max<std::uint32_t>(
                mandelbrot::high_precision_bits(
                    std::max({1.0, zoom_, frame_meta_zoom_}), magnitude),
                256);
            const auto shift = mandelbrot::center_shift_pixels(
                {frame_meta_center_x_text_, frame_meta_center_y_text_},
                {settings_.center_x_text, settings_.center_y_text}, delta_frame, bits);
            shift_x = shift.first;
            shift_y = shift.second;
            have_shift = true;
        } catch (const std::exception&) {
            have_shift = false;
        }
    }
#endif
    if (!have_shift) {
        shift_x = (frame_meta_center_x_ - settings_.animation.center_x) / delta_frame;
        shift_y = (frame_meta_center_y_ - settings_.animation.center_y) / delta_frame;
    }
    display_transform_.valid = true;
    display_transform_.scale_x = scale;
    display_transform_.scale_y = scale;
    display_transform_.offset_x =
        -shift_x + 0.5 * (frame_width - (scale * view_width));
    display_transform_.offset_y =
        -shift_y + 0.5 * (frame_height - (scale * view_height));
    display_transform_.frame_width = frame_meta_width_;
    display_transform_.frame_height = frame_meta_height_;
}

void PreviewController::request_render(bool interactive, bool draft_only) {
    scrub_draft_pending_ = false;
    sync_display_transform();
    PreviewView view;
    view.zoom = zoom_;
    view.center_x = settings_.animation.center_x;
    view.center_y = settings_.animation.center_y;
    view.center_x_text = settings_.center_x_text;
    view.center_y_text = settings_.center_y_text;
    view.orbit_max_zoom = animation_driving_ ? animation_max_zoom() : zoom_;
    view.interactive = interactive;
    requested_revision_ =
        renderer_.set_request(settings_, view, draft_only, animation_playing_);
}

void PreviewController::set_animation(const mandelbrot::ZoomAnimation& animation,
                                      double duration_seconds, double fps) {
    const bool center_changed =
        animation.center_x != settings_.animation.center_x ||
        animation.center_y != settings_.animation.center_y;
    settings_.animation = animation;
    if (center_changed) {
        settings_.center_x_text = format_double(animation.center_x);
        settings_.center_y_text = format_double(animation.center_y);
    }
    if (duration_seconds > 0.0 && std::isfinite(duration_seconds)) {
        animation_duration_ = duration_seconds;
    }
    if (fps > 0.0 && std::isfinite(fps)) {
        animation_fps_ = fps;
    }
    animation_position_ = std::clamp(animation_position_, 0.0, animation_duration_);
    if (animation_driving_) {
        update_view_from_animation();
        if (animation_playing_) {
            request_render(false, true);
        } else {
            pending_settle_ = false;
            settle_delay_ = 0.0;
            request_render(false, false);
        }
    } else if (center_changed) {
        pending_settle_ = false;
        settle_delay_ = 0.0;
        request_render(false, false);
    }
}

auto PreviewController::animation() const -> const mandelbrot::ZoomAnimation& {
    return settings_.animation;
}

auto PreviewController::animation_start_zoom() const -> double {
    return settings_.animation.start_zoom;
}

auto PreviewController::animation_end_zoom() const -> double {
    return animation_end_zoom_value();
}

auto PreviewController::animation_duration() const -> double {
    return animation_duration_;
}

auto PreviewController::animation_fps() const -> double {
    return animation_fps_;
}

auto PreviewController::animation_position() const -> double {
    return animation_position_;
}

auto PreviewController::animation_progress() const -> double {
    if (!(animation_duration_ > 0.0)) {
        return 0.0;
    }
    return std::clamp(animation_position_ / animation_duration_, 0.0, 1.0);
}

auto PreviewController::animation_playing() const -> bool {
    return animation_playing_;
}

void PreviewController::play() {
    pending_settle_ = false;
    settle_delay_ = 0.0;
    animation_driving_ = true;
    animation_playing_ = true;
    if (animation_duration_ > 0.0 && animation_position_ >= animation_duration_) {
        animation_position_ = 0.0;
    }
    update_view_from_animation();
    request_render(false, true);
}

void PreviewController::pause() {
    if (!animation_playing_) {
        return;
    }
    animation_playing_ = false;
    if (animation_driving_) {
        update_view_from_animation();
    }
    pending_settle_ = false;
    settle_delay_ = 0.0;
    request_render(false, false);
}

void PreviewController::toggle_play() {
    if (animation_playing_) {
        pause();
    } else {
        play();
    }
}

void PreviewController::seek(double progress01) {
    animation_driving_ = true;
    animation_position_ = std::clamp(progress01, 0.0, 1.0) * animation_duration_;
    update_view_from_animation();
    pending_settle_ = false;
    settle_delay_ = 0.0;
    if (animation_playing_) {
        request_render(false, true);
    } else {
        request_render(false, false);
    }
}

void PreviewController::set_animation_end_to_current() {
    settings_.animation.end_zoom = std::clamp(zoom_, 1e-12, 1e300);
    // Keep the current view as requested. If playback is active, the next tick
    // naturally evaluates the new end zoom; otherwise no render is needed.
    if (animation_playing_) {
        sync_display_transform();
    } else {
        pending_settle_ = false;
        settle_delay_ = 0.0;
        sync_display_transform();
    }
}

void PreviewController::step_frame(int delta_frames, bool draft_only) {
    animation_playing_ = false;
    animation_driving_ = true;
    const double total_frames = std::max(1.0, animation_duration_ * animation_fps_);
    const double last_frame = std::max(0.0, total_frames - 1.0);
    const double current_frame =
        last_frame <= 0.0 ? 0.0 : animation_progress() * last_frame;
    const double next_frame =
        std::clamp(std::round(current_frame) + static_cast<double>(delta_frames), 0.0,
                   last_frame);
    animation_position_ =
        last_frame <= 0.0 ? 0.0 : (next_frame / last_frame) * animation_duration_;
    update_view_from_animation();
    pending_settle_ = false;
    settle_delay_ = 0.0;
    if (!draft_only) {
        request_render(false, false);
        return;
    }
    // While a key is held, never queue a replacement request for a draft that
    // is still rendering: the worker publishes the active draft as current,
    // then immediately picks up the newest view. This prevents continuous
    // stepping/playback from starving the renderer on slow frames.
    sync_display_transform();
    if (renderer_.busy()) {
        scrub_draft_pending_ = true;
    } else {
        request_render(false, true);
    }
}

void PreviewController::tick(double delta_seconds) {
    if (delta_seconds > 0.0 && std::isfinite(delta_seconds)) {
        const double instant = 1.0 / delta_seconds;
        fps_smoothed_ =
            fps_smoothed_ <= 0.0 ? instant : (fps_smoothed_ * 0.9) + (instant * 0.1);
    }
    if (animation_playing_) {
        if (delta_seconds > 0.0 && std::isfinite(delta_seconds) &&
            animation_duration_ > 0.0) {
            animation_position_ += delta_seconds;
            while (animation_position_ >= animation_duration_) {
                animation_position_ -= animation_duration_;
            }
            update_view_from_animation();
            sync_display_transform();
        }
        // Request the next preview frame only when the worker is free. Issuing
        // a fresh revision every UI frame would make every in-flight draft
        // stale before it can be published whenever rendering is slower than
        // the window refresh, freezing playback on one old frame.
        if (!renderer_.busy()) {
            request_render(false, true);
        }
        return;
    }
    if (scrub_draft_pending_ && !renderer_.busy()) {
        request_render(false, true);
    }
    if (pending_settle_) {
        settle_delay_ -= std::max(0.0, delta_seconds);
        if (settle_delay_ <= 0.0) {
            pending_settle_ = false;
            settle_delay_ = 0.0;
            request_render(false, false);
        }
    }
}

auto PreviewController::poll_frame(PreviewFrame& out) -> bool {
    if (!renderer_.take_frame(out)) {
        return false;
    }
    capture_frame_metadata(out);
    return true;
}

auto PreviewController::display_transform() const -> PreviewDisplayTransform {
    return display_transform_;
}

auto PreviewController::hud() const -> PreviewHud {
    const PreviewStats stats = renderer_.stats();
    PreviewHud hud;
    hud.fps = fps_smoothed_;
    hud.frame_ms = stats.last_render_ms;
    hud.draft_ms = stats.draft_render_ms;
    hud.stage_index = stats.stage_index;
    hud.stage_count = stats.stage_count;
    hud.final_frame = stats.final_frame;
    hud.revision = stats.revision;
    hud.frames_dropped = stats.frames_dropped;
    hud.used_gpu = stats.used_gpu;
    hud.used_perturbation = stats.used_perturbation;
    hud.precision_limited = stats.precision_limited;
    hud.backend_name = stats.backend_name;
    hud.device_name = stats.device_name;
    hud.status = stats.status;
    hud.animation_playing = animation_playing_;
    return hud;
}

auto PreviewController::current_revision() const -> std::uint64_t {
    return requested_revision_;
}

void PreviewController::request_final() {
    animation_playing_ = false;
    if (animation_driving_) {
        update_view_from_animation();
    }
    pending_settle_ = false;
    settle_delay_ = 0.0;
    request_render(false, false);
}

auto PreviewController::wait_for_final(PreviewFrame& out,
                                       std::chrono::milliseconds timeout) -> bool {
    if (!renderer_.wait_for_final(requested_revision_, out, timeout)) {
        return false;
    }
    capture_frame_metadata(out);
    return true;
}

} // namespace mandelbrot_preview
