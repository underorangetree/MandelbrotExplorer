#include "PreviewController.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include "MandelbrotLimits.h"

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

} // namespace

PreviewController::PreviewController() {
    settings_.width = 960;
    settings_.height = 540;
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
    if (settings_.palette == palette) {
        return;
    }
    settings_.palette = palette;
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

void PreviewController::set_center(double x, double y, bool force_format_text) {
    const double old_x = settings_.animation.center_x;
    const double old_y = settings_.animation.center_y;
    settings_.animation.center_x = x;
    settings_.animation.center_y = y;
    if (force_format_text || x != old_x || y != old_y) {
        settings_.center_x_text = format_double(x);
        settings_.center_y_text = format_double(y);
    }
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
    const double new_x = settings_.animation.center_x - (dx * delta);
    const double new_y = settings_.animation.center_y - (dy * delta);
    set_center(new_x, new_y, true);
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
    const double cursor_x = settings_.animation.center_x + (dx * old_delta);
    const double cursor_y = settings_.animation.center_y + (dy * old_delta);
    const double new_x = cursor_x - (dx * new_delta);
    const double new_y = cursor_y - (dy * new_delta);
    set_center(new_x, new_y, false);
    zoom_ = new_zoom;
    animation_driving_ = false;
    animation_playing_ = false;
    note_interaction();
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

void PreviewController::request_render(bool interactive, bool draft_only) {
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

void PreviewController::step_frame(int delta_frames) {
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
    request_render(false, false);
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
            request_render(false, true);
        }
        return;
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
    return renderer_.take_frame(out);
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
    return renderer_.wait_for_final(requested_revision_, out, timeout);
}

} // namespace mandelbrot_preview
