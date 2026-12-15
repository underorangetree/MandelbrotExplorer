#include "ProgressiveRenderer.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <limits>
#include <string>
#include <utility>
#include "BackendSelection.h"
#include "GpuPolicy.h"
#ifdef MANDELBROT_EXPLORER_WITH_HP
#include "HighPrecision.h"
#endif

namespace mandelbrot_preview {
namespace {

auto parse_backend_choice(const std::string& name) -> BackendChoice {
    if (name == "cpu") {
        return BackendChoice::Cpu;
    }
    if (name == "vulkan") {
        return BackendChoice::Vulkan;
    }
    if (name == "cuda") {
        return BackendChoice::Cuda;
    }
    if (name == "gpu") {
        return BackendChoice::Gpu;
    }
    return BackendChoice::Auto;
}

auto palette_from_name(const std::string& name) -> Mandelbrot::Palette {
    if (name == "grayscale") {
        return Mandelbrot::Palette::Grayscale;
    }
    if (name == "classic") {
        return Mandelbrot::Palette::Classic;
    }
    return Mandelbrot::Palette::BlackBody;
}

auto precision_from_name(const std::string& name) -> Mandelbrot::Precision {
    if (name == "float32") {
        return Mandelbrot::Precision::Float32;
    }
    if (name == "double-single") {
        return Mandelbrot::Precision::DoubleSingle;
    }
    return Mandelbrot::Precision::Float64;
}

#ifdef MANDELBROT_EXPLORER_WITH_HP
auto format_double(double value) -> std::string {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.17g", value);
    return buffer;
}
#endif

auto scan_double_min_step(double center, int count, double delta, double& minimum) -> void {
    if (count < 2 || minimum == 0.0) {
        return;
    }
    double previous = std::fma(static_cast<double>(0 - (count / 2)), delta, center);
    for (int index = 1; index < count; ++index) {
        const double current =
            std::fma(static_cast<double>(index - (count / 2)), delta, center);
        if (previous == current) {
            minimum = 0.0;
            return;
        }
        double low = previous;
        double high = current;
        if (high < low) {
            std::swap(low, high);
        }
        const double next = std::nextafter(low, std::numeric_limits<double>::infinity());
        const double ulp = next - low;
        if (ulp > 0.0) {
            minimum = std::min(minimum, (high - low) / ulp);
        }
        previous = current;
    }
}

auto same_pan_settings(const RenderSettings& a, const RenderSettings& b) -> bool {
    return a.width == b.width && a.height == b.height &&
           a.max_iterations == b.max_iterations && a.threads == b.threads &&
           a.kernel == b.kernel && a.precision == b.precision &&
           a.backend == b.backend && a.device == b.device && a.palette == b.palette &&
           a.perturbation_threshold_ulps == b.perturbation_threshold_ulps &&
           a.gpu_bla == b.gpu_bla && a.multi_reference == b.multi_reference;
}

auto scan_float_min_step(double center, int count, double delta, double& minimum) -> void {
    if (count < 2 || minimum == 0.0) {
        return;
    }
    float previous = static_cast<float>(
        std::fma(static_cast<double>(0 - (count / 2)), delta, center));
    for (int index = 1; index < count; ++index) {
        const float current = static_cast<float>(
            std::fma(static_cast<double>(index - (count / 2)), delta, center));
        if (previous == current) {
            minimum = 0.0;
            return;
        }
        float low = previous;
        float high = current;
        if (high < low) {
            std::swap(low, high);
        }
        const float next = std::nextafterf(low, std::numeric_limits<float>::infinity());
        const double ulp = static_cast<double>(next) - static_cast<double>(low);
        if (ulp > 0.0) {
            minimum = std::min(minimum,
                               (static_cast<double>(high) - static_cast<double>(low)) / ulp);
        }
        previous = current;
    }
}

} // namespace

auto compute_view_precision(const RenderSettings& settings, double zoom,
                            double center_x, double center_y) -> ViewPrecisionInfo {
    ViewPrecisionInfo info;
    const int width = std::max(1, settings.width);
    const int height = std::max(1, settings.height);
    if (!(zoom > 0.0) || !std::isfinite(zoom)) {
        return info;
    }
    const double delta = 4.0 / static_cast<double>(std::max(width, height)) / zoom;
    double f64 = std::numeric_limits<double>::infinity();
    double f32 = std::numeric_limits<double>::infinity();
    scan_double_min_step(center_x, width, delta, f64);
    scan_double_min_step(center_y, height, delta, f64);
    scan_float_min_step(center_x, width, delta, f32);
    scan_float_min_step(center_y, height, delta, f32);
    info.float64_min_step_ulps = f64;
    info.float32_min_step_ulps = f32;
    info.float32_limited = f32 < 2.0;
    info.double_single_limited = f64 < double_single_precision_threshold_ulps;
    const double threshold = std::max(0.0, settings.perturbation_threshold_ulps);
    if (settings.precision == "float32") {
        info.needs_perturbation = (f32 < threshold) || info.float32_limited;
        info.precision_limited = info.float32_limited;
    } else if (settings.precision == "double-single") {
        info.needs_perturbation = info.double_single_limited;
        info.precision_limited = info.double_single_limited;
    } else {
        info.needs_perturbation = f64 < threshold;
        info.precision_limited = info.needs_perturbation;
    }
    return info;
}

ProgressiveRenderer::ProgressiveRenderer()
    : worker_([this]() { worker_loop(); }) {}

ProgressiveRenderer::~ProgressiveRenderer() {
    stop();
}

void ProgressiveRenderer::stop() {
    {
        std::lock_guard<std::mutex> lock(request_mutex_);
        if (stop_requested_) {
            return;
        }
        stop_requested_ = true;
    }
    cancel_active();
    request_cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

auto ProgressiveRenderer::set_request(const RenderSettings& settings, const PreviewView& view,
                                      bool draft_only, bool animation_playing)
    -> std::uint64_t {
    std::uint64_t revision = 0;
    bool should_cancel = true;
    {
        std::lock_guard<std::mutex> lock(request_mutex_);
        if (stop_requested_) {
            return 0;
        }
        revision = ++next_revision_;
        pending_request_.settings = settings;
        pending_request_.view = view;
        pending_request_.draft_only = draft_only;
        pending_request_.animation_playing = animation_playing;
        pending_request_.revision = revision;
        latest_revision_ = revision;
        has_pending_request_ = true;
        // Let an active draft finish so continuous pan/zoom or playback cannot
        // starve the worker; it is discarded as stale when a newer draft is
        // already queued, and the next request starts immediately after it.
        should_cancel =
            !(draft_only && worker_busy_ && active_draft_.load(std::memory_order_relaxed));
    }
    if (should_cancel) {
        cancel_active();
    }
    request_cv_.notify_one();
    return revision;
}

void ProgressiveRenderer::cancel_active() {
    std::lock_guard<std::mutex> lock(active_mutex_);
    if (active_mandelbrot_ != nullptr) {
        active_mandelbrot_->request_cancel();
    }
}

void ProgressiveRenderer::reset_backend() {
    reset_backend_requested_.store(true, std::memory_order_relaxed);
}

auto ProgressiveRenderer::is_current_revision(std::uint64_t revision) const -> bool {
    std::lock_guard<std::mutex> lock(request_mutex_);
    return latest_revision_ == revision;
}

auto ProgressiveRenderer::take_frame(PreviewFrame& out) -> bool {
    std::lock_guard<std::mutex> lock(frame_mutex_);
    if (!latest_frame_.has_value()) {
        return false;
    }
    out = std::move(*latest_frame_);
    latest_frame_.reset();
    return true;
}

auto ProgressiveRenderer::wait_for_frame(PreviewFrame& out,
                                         std::chrono::milliseconds timeout) -> bool {
    std::unique_lock<std::mutex> lock(frame_mutex_);
    if (!frame_cv_.wait_for(lock, timeout, [this]() { return latest_frame_.has_value(); })) {
        return false;
    }
    out = std::move(*latest_frame_);
    latest_frame_.reset();
    return true;
}

auto ProgressiveRenderer::wait_for_final(std::uint64_t revision, PreviewFrame& out,
                                         std::chrono::milliseconds timeout) -> bool {
    std::unique_lock<std::mutex> lock(frame_mutex_);
    const bool ready = frame_cv_.wait_for(lock, timeout, [this, revision]() {
        return latest_frame_.has_value() && latest_frame_->revision == revision &&
               latest_frame_->final;
    });
    if (!ready) {
        return false;
    }
    out = std::move(*latest_frame_);
    latest_frame_.reset();
    return true;
}

auto ProgressiveRenderer::wait_idle(std::chrono::milliseconds timeout) -> bool {
    std::unique_lock<std::mutex> lock(request_mutex_);
    return request_cv_.wait_for(lock, timeout, [this]() {
        return !has_pending_request_ && !worker_busy_;
    });
}

auto ProgressiveRenderer::busy() const -> bool {
    std::lock_guard<std::mutex> lock(request_mutex_);
    return has_pending_request_ || worker_busy_;
}

auto ProgressiveRenderer::stats() const -> PreviewStats {
    std::lock_guard<std::mutex> lock(frame_mutex_);
    return stats_;
}

void ProgressiveRenderer::invalidate_cached_surface() {
    cached_.valid = false;
    cached_.anchor.reset();
}

auto ProgressiveRenderer::try_pan_reuse(const Request& request) -> bool {
    if (!cached_.valid || cached_.anchor == nullptr) {
        return false;
    }
    const RenderSettings& settings = request.settings;
    const PreviewView& view = request.view;
    if (!same_pan_settings(cached_.settings, settings) ||
        cached_.width != settings.width || cached_.height != settings.height ||
        cached_.width <= 0 || cached_.height <= 0 || !(cached_.zoom > 0.0) ||
        view.zoom != cached_.zoom) {
        return false;
    }
    const double delta = 4.0 / static_cast<double>(std::max(cached_.width, cached_.height)) /
                         cached_.zoom;
    double dx_pixels = 0.0;
    double dy_pixels = 0.0;
    bool have_exact_shift = false;
#ifdef MANDELBROT_EXPLORER_WITH_HP
    if (!cached_.center_x_text.empty() && !cached_.center_y_text.empty() &&
        !view.center_x_text.empty() && !view.center_y_text.empty()) {
        try {
            const double magnitude =
                std::max({std::fabs(cached_.center_x), std::fabs(cached_.center_y),
                          std::fabs(view.center_x), std::fabs(view.center_y)});
            const std::uint32_t bits = std::max<std::uint32_t>(
                mandelbrot::high_precision_bits(std::max(1.0, cached_.zoom), magnitude),
                256);
            const auto shift = mandelbrot::center_shift_pixels(
                {cached_.center_x_text, cached_.center_y_text},
                {view.center_x_text, view.center_y_text}, delta, bits);
            dx_pixels = shift.first;
            dy_pixels = shift.second;
            have_exact_shift = true;
        } catch (const std::exception&) {
            have_exact_shift = false;
        }
    }
#endif
    if (!have_exact_shift) {
        dx_pixels = (cached_.center_x - view.center_x) / delta;
        dy_pixels = (cached_.center_y - view.center_y) / delta;
    }
    const int shift_x = static_cast<int>(std::llround(dx_pixels));
    const int shift_y = static_cast<int>(std::llround(dy_pixels));
    if (std::fabs(dx_pixels - static_cast<double>(shift_x)) > 1e-3 ||
        std::fabs(dy_pixels - static_cast<double>(shift_y)) > 1e-3) {
        return false;
    }
    if (std::abs(shift_x) >= cached_.width || std::abs(shift_y) >= cached_.height) {
        return false;
    }
    const int new_shift_x = cached_.shift_x + shift_x;
    const int new_shift_y = cached_.shift_y + shift_y;
    const int max_dimension = std::max(cached_.width, cached_.height);
    if (std::abs(new_shift_x) > max_dimension * 4 ||
        std::abs(new_shift_y) > max_dimension * 4) {
        return false;
    }
    if (shift_x == 0 && shift_y == 0 && request.draft_only) {
        return false;
    }
    render_pan_reuse(request, shift_x, shift_y, new_shift_x, new_shift_y);
    return true;
}

void ProgressiveRenderer::render_pan_reuse(const Request& request, int shift_x, int shift_y,
                                           int new_anchor_shift_x,
                                           int new_anchor_shift_y) {
    const int width = cached_.width;
    const int height = cached_.height;
    const std::size_t row_bytes = static_cast<std::size_t>(width) * 3;
    const std::size_t full_bytes = row_bytes * static_cast<std::size_t>(height);
    const auto render_start = std::chrono::steady_clock::now();

    std::vector<std::uint8_t> new_rgb(full_bytes, 0);
    const int dest_x0 = std::max(0, shift_x);
    const int dest_x1 = std::min(width, width + shift_x);
    const int src_x0 = dest_x0 - shift_x;
    const int dest_y0 = std::max(0, shift_y);
    const int dest_y1 = std::min(height, height + shift_y);
    if (dest_x1 > dest_x0 && dest_y1 > dest_y0) {
        const std::size_t copy_bytes = static_cast<std::size_t>(dest_x1 - dest_x0) * 3;
        for (int dest_y = dest_y0; dest_y <= dest_y1 - 1; ++dest_y) {
            const int src_y = dest_y - shift_y;
            std::memcpy(new_rgb.data() + static_cast<std::size_t>(dest_y) * row_bytes +
                            static_cast<std::size_t>(dest_x0) * 3,
                        cached_.rgb.data() + static_cast<std::size_t>(src_y) * row_bytes +
                            static_cast<std::size_t>(src_x0) * 3,
                        copy_bytes);
        }
    }

    struct Rect {
        int x = 0;
        int y = 0;
        int width = 0;
        int height = 0;
    };
    std::vector<Rect> rects;
    if (shift_x > 0) {
        rects.push_back({0, 0, shift_x, height});
    } else if (shift_x < 0) {
        rects.push_back({width + shift_x, 0, -shift_x, height});
    }
    const int overlap_x0 = dest_x0;
    const int overlap_width = std::max(0, dest_x1 - dest_x0);
    if (overlap_width > 0 && shift_y > 0) {
        rects.push_back({overlap_x0, 0, overlap_width, shift_y});
    } else if (overlap_width > 0 && shift_y < 0) {
        rects.push_back({overlap_x0, height + shift_y, overlap_width, -shift_y});
    }

    std::uint64_t rendered_pixels = 0;
    bool canceled = false;
    if (!rects.empty()) {
        cached_.anchor->reset_cancel();
        {
            std::lock_guard<std::mutex> lock(active_mutex_);
            active_mandelbrot_ = cached_.anchor;
        }
        for (const Rect& rect : rects) {
            if (!is_current_revision(request.revision) ||
                cached_.anchor->is_cancelled()) {
                canceled = true;
                break;
            }
            Mandelbrot::RegionTargets targets;
            targets.x = rect.x - new_anchor_shift_x;
            targets.y = rect.y - new_anchor_shift_y;
            targets.width = rect.width;
            targets.height = rect.height;
            targets.bgr = new_rgb.data() + static_cast<std::size_t>(rect.y) * row_bytes +
                          static_cast<std::size_t>(rect.x) * 3;
            targets.bgr_stride = row_bytes;
            cached_.anchor->generate_region(targets);
            rendered_pixels += static_cast<std::uint64_t>(rect.width) *
                               static_cast<std::uint64_t>(rect.height);
        }
        {
            std::lock_guard<std::mutex> lock(active_mutex_);
            active_mandelbrot_.reset();
        }
        if (cached_.anchor->is_cancelled()) {
            canceled = true;
        }
    }
    if (canceled || !is_current_revision(request.revision)) {
        return;
    }

    if (cached_.used_gpu && cached_.anchor->backend_failed()) {
        backend_disabled_ = true;
        const char* const error = cached_.anchor->backend_error();
        const std::string fallback =
            std::string("CPU fallback (") +
            (error != nullptr && error[0] != '\0' ? std::string(error)
                                                   : std::string("GPU backend failed")) +
            ")";
        backend_status_ = fallback;
        cached_.used_gpu = false;
        cached_.backend_name = "cpu";
        cached_.device_name.clear();
        cached_.status_base = cached_.used_perturbation
                                  ? "CPU HP/BLA+SA | " + fallback
                                  : fallback;
    }
    const double elapsed_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                   render_start)
            .count();

    PreviewFrame frame;
    frame.width = width;
    frame.height = height;
    frame.stage_index = 0;
    frame.stage_count = 1;
    frame.final = !request.draft_only;
    frame.revision = request.revision;
    frame.render_ms = elapsed_ms;
    frame.used_gpu = cached_.used_gpu;
    frame.used_perturbation = cached_.used_perturbation;
    frame.precision_limited = cached_.precision_limited;
    frame.incremental = true;
    frame.rendered_pixels = rendered_pixels;
    frame.zoom = request.view.zoom;
    frame.center_x = request.view.center_x;
    frame.center_y = request.view.center_y;
    frame.center_x_text = request.view.center_x_text;
    frame.center_y_text = request.view.center_y_text;
    frame.backend_name = cached_.backend_name;
    frame.device_name = cached_.device_name;
    frame.status = cached_.status_base;
    if (rendered_pixels > 0) {
        frame.status += frame.status.empty() ? "pan reuse" : " | pan reuse";
    } else if (!frame.status.empty()) {
        frame.status += " | cached frame";
    }

    cached_.rgb = new_rgb;
    cached_.center_x = request.view.center_x;
    cached_.center_y = request.view.center_y;
    cached_.center_x_text = request.view.center_x_text;
    cached_.center_y_text = request.view.center_y_text;
    cached_.shift_x = new_anchor_shift_x;
    cached_.shift_y = new_anchor_shift_y;
    frame.rgb = std::move(new_rgb);
    publish(std::move(frame));
}

void ProgressiveRenderer::publish(PreviewFrame frame) {
    {
        std::lock_guard<std::mutex> lock(frame_mutex_);
        stats_.revision = frame.revision;
        stats_.stage_index = frame.stage_index;
        stats_.stage_count = frame.stage_count;
        stats_.last_render_ms = frame.render_ms;
        stats_.final_frame = frame.final;
        if (frame.stage_index == 0) {
            stats_.draft_render_ms = frame.render_ms;
        }
        stats_.used_gpu = frame.used_gpu;
        stats_.used_perturbation = frame.used_perturbation;
        stats_.precision_limited = frame.precision_limited;
        stats_.backend_name = frame.backend_name;
        stats_.device_name = frame.device_name;
        stats_.status = frame.status;
        latest_frame_ = std::move(frame);
    }
    frame_cv_.notify_all();
}

auto ProgressiveRenderer::ensure_backend(const RenderSettings& settings, std::string& status)
    -> RenderBackend* {
    const std::string key =
        settings.backend + "|" + std::to_string(settings.device) + "|" + settings.precision;
    if (key == backend_key_) {
        status = backend_status_;
        return backend_disabled_ ? nullptr : backend_.get();
    }
    backend_.reset();
    backend_disabled_ = false;
    perturbation_backend_disabled_ = false;
    backend_key_ = key;
    backend_name_ = "cpu";
    device_name_.clear();
    backend_status_.clear();
    if (settings.backend == "cpu" || settings.backend.empty()) {
        status.clear();
        return nullptr;
    }
    const BackendChoice choice = parse_backend_choice(settings.backend);
    std::string error;
    std::unique_ptr<RenderBackend> created = create_backend(choice, error, settings.device);
    if (!created) {
        backend_status_ = "CPU fallback (" +
                          (error.empty() ? std::string("no GPU backend available") : error) + ")";
        status = backend_status_;
        return nullptr;
    }
    if (settings.precision == "float64") {
        const bool gpu_auto = settings.backend == "auto";
        const bool gpu_requested = settings.backend != "cpu" && !gpu_auto;
        const GpuPolicyDecision decision =
            evaluate_gpu_float64(*created, gpu_auto, gpu_requested);
        if (decision.action == GpuPolicyAction::Unavailable ||
            decision.action == GpuPolicyAction::FallBack) {
            backend_status_ = "CPU fallback (" +
                              (decision.message.empty() ? std::string("GPU unavailable")
                                                        : decision.message) +
                              ")";
            status = backend_status_;
            return nullptr;
        }
        if (!decision.message.empty()) {
            backend_status_ = decision.message;
        }
    }
    backend_name_ = created->name();
    device_name_ = created->device_name();
    backend_ = std::move(created);
    status = backend_status_;
    return backend_.get();
}

void ProgressiveRenderer::ensure_orbit(const Request& request) {
#ifdef MANDELBROT_EXPLORER_WITH_HP
    const RenderSettings& settings = request.settings;
    const PreviewView& view = request.view;
    double max_zoom = std::max(view.orbit_max_zoom, view.zoom);
    if (!(max_zoom > 0.0) || !std::isfinite(max_zoom)) {
        max_zoom = 1.0;
    }
    const std::string center_x_text =
        view.center_x_text.empty() ? format_double(view.center_x) : view.center_x_text;
    const std::string center_y_text =
        view.center_y_text.empty() ? format_double(view.center_y) : view.center_y_text;
    const std::string key =
        center_x_text + "|" + center_y_text + "|" + std::to_string(settings.max_iterations) +
        "|" + format_double(max_zoom) + "|" +
        std::to_string(settings.multi_reference ? 1 : 0);
    if (key == orbit_key_) {
        return;
    }
    orbit_key_ = key;
    orbit_set_.reset();
    bla_table_.reset();
    try {
        const double magnitude = std::max(std::fabs(view.center_x), std::fabs(view.center_y));
        const std::uint32_t bits = mandelbrot::high_precision_bits(max_zoom, magnitude);
        std::vector<std::pair<double, double>> secondary_offsets;
        if (settings.multi_reference) {
            const double delta =
                4.0 / static_cast<double>(std::max(settings.width, settings.height)) / max_zoom;
            const double offset_x = 0.5 * settings.width * delta;
            const double offset_y = 0.5 * settings.height * delta;
            secondary_offsets = {
                {-offset_x, -offset_y},
                {offset_x, -offset_y},
                {-offset_x, offset_y},
                {offset_x, offset_y},
            };
        }
        orbit_set_ = std::make_shared<mandelbrot::ReferenceOrbitSet>(
            mandelbrot::compute_reference_orbit_set(
                {center_x_text, center_y_text}, settings.max_iterations, bits,
                secondary_offsets));
        const auto& primary = orbit_set_->primary;
        if (!primary.escaped && settings.max_iterations >= 256 &&
            primary.size() > static_cast<std::size_t>(settings.max_iterations)) {
            auto table = mandelbrot::build_bla_table(primary, 3.0 / max_zoom, 1e-4);
            if (table != nullptr && table->max_length > 1) {
                bla_table_ = std::move(table);
            }
        }
        orbit_status_ = "HP orbit " + std::to_string(primary.size()) + " pts";
        if (!secondary_offsets.empty()) {
            orbit_status_ += " +" + std::to_string(secondary_offsets.size()) + " sec";
        }
        if (primary.escaped) {
            orbit_status_ += " (early escape)";
        }
    } catch (const std::exception& error) {
        orbit_set_.reset();
        bla_table_.reset();
        orbit_status_ = std::string("HP unavailable: ") + error.what();
    }
#else
    (void)request;
    orbit_set_.reset();
    bla_table_.reset();
    if (!orbit_key_.empty()) {
        orbit_key_.clear();
        orbit_status_.clear();
    }
#endif
}

void ProgressiveRenderer::prepare_mandelbrot(Mandelbrot& mandelbrot, const Request& request,
                                             bool use_hp, RenderBackend* backend) {
    const RenderSettings& settings = request.settings;
    mandelbrot.set_precision(precision_from_name(settings.precision));
    if (!settings.kernel.empty()) {
        (void)mandelbrot.set_kernel(settings.kernel.c_str());
    }
    mandelbrot.set_palette(palette_from_name(settings.palette));
    mandelbrot.set_pixel_order(Mandelbrot::PixelOrder::Rgb);
    if (use_hp && orbit_set_ != nullptr) {
        mandelbrot.set_reference_orbits(orbit_set_);
        mandelbrot.set_bla_table(bla_table_);
        mandelbrot.set_auto_series_approximation(true);
        mandelbrot.set_perturbation_enabled(true);
        (void)mandelbrot.set_perturbation_kernel(bla_table_ != nullptr ? "bla" : "auto");
    } else {
        mandelbrot.set_reference_orbit(nullptr);
        mandelbrot.set_bla_table(nullptr);
        mandelbrot.set_series_approximation(nullptr);
        mandelbrot.set_auto_series_approximation(false);
        mandelbrot.set_perturbation_enabled(false);
        (void)mandelbrot.set_perturbation_kernel("auto");
    }
    mandelbrot.set_backend(backend);
    mandelbrot.set_gpu_perturbation_enabled(use_hp && backend != nullptr);
    mandelbrot.set_gpu_perturbation_auto(false);
    mandelbrot.setView(request.view.zoom, request.view.center_x, request.view.center_y);
}

void ProgressiveRenderer::render_request(const Request& request) {
    if (reset_backend_requested_.exchange(false, std::memory_order_relaxed)) {
        invalidate_cached_surface();
        backend_.reset();
        backend_key_.clear();
        backend_name_ = "cpu";
        device_name_.clear();
        backend_status_.clear();
        backend_disabled_ = false;
        perturbation_backend_disabled_ = false;
    }
    if (try_pan_reuse(request)) {
        return;
    }
    invalidate_cached_surface();
    const RenderSettings& settings = request.settings;
    const PreviewView& view = request.view;
    const bool interactive = view.interactive;

    std::string backend_status;
    RenderBackend* const backend = ensure_backend(settings, backend_status);
    const ViewPrecisionInfo precision =
        compute_view_precision(settings, view.zoom, view.center_x, view.center_y);

    bool use_hp = false;
    if (precision.needs_perturbation && !interactive) {
        ensure_orbit(request);
        use_hp = orbit_set_ != nullptr;
    }
    const bool gpu_direct = backend != nullptr && !use_hp;
    const bool gpu_perturbation =
        use_hp && backend != nullptr && settings.gpu_bla &&
        !perturbation_backend_disabled_ && backend->supports_perturbation() &&
        bla_table_ != nullptr && orbit_set_ != nullptr && !orbit_set_->primary.escaped &&
        orbit_set_->primary.size() > static_cast<std::size_t>(settings.max_iterations);
    const bool needs_deep_path = precision.needs_perturbation && !interactive;

    int stage_widths[3] = {0, 0, 0};
    int stage_heights[3] = {0, 0, 0};
    int planned_count = 0;
    if (gpu_direct) {
        stage_widths[0] = std::max(1, settings.width);
        stage_heights[0] = std::max(1, settings.height);
        planned_count = 1;
    } else {
        const int scales[3] = {4, 2, 1};
        for (const int scale : scales) {
            const int w = std::max(1, settings.width / scale);
            const int h = std::max(1, settings.height / scale);
            if (planned_count > 0 && stage_widths[planned_count - 1] == w &&
                stage_heights[planned_count - 1] == h) {
                continue;
            }
            stage_widths[planned_count] = w;
            stage_heights[planned_count] = h;
            ++planned_count;
        }
    }
    const int render_count =
        (request.draft_only && !gpu_direct) ? std::min(1, planned_count) : planned_count;
    if (stages_.size() < static_cast<std::size_t>(planned_count)) {
        stages_.resize(static_cast<std::size_t>(planned_count));
    }
    for (int index = 0; index < render_count; ++index) {
        if (!is_current_revision(request.revision)) {
            return;
        }
        StageCache& stage = stages_[static_cast<std::size_t>(index)];
        if (stage.mandelbrot == nullptr || stage.width != stage_widths[index] ||
            stage.height != stage_heights[index] ||
            stage.max_iterations != settings.max_iterations ||
            stage.threads != settings.threads) {
            stage.mandelbrot = std::make_shared<Mandelbrot>(
                stage_widths[index], stage_heights[index], settings.max_iterations,
                settings.threads);
            stage.width = stage_widths[index];
            stage.height = stage_heights[index];
            stage.max_iterations = settings.max_iterations;
            stage.threads = settings.threads;
        }
    }

    const bool precision_limited =
        !use_hp && (precision.precision_limited || needs_deep_path);
    for (int index = 0; index < render_count; ++index) {
        if (!is_current_revision(request.revision)) {
            return;
        }
        StageCache& stage = stages_[static_cast<std::size_t>(index)];
        Mandelbrot& mandelbrot = *stage.mandelbrot;
        const bool stage_gpu_perturbation =
            gpu_perturbation && !perturbation_backend_disabled_;
        prepare_mandelbrot(mandelbrot, request, use_hp,
                           (gpu_direct || stage_gpu_perturbation) ? backend : nullptr);
        mandelbrot.reset_cancel();
        {
            std::lock_guard<std::mutex> lock(active_mutex_);
            active_mandelbrot_ = stage.mandelbrot;
        }
        if (!is_current_revision(request.revision) || mandelbrot.is_cancelled()) {
            std::lock_guard<std::mutex> lock(active_mutex_);
            active_mandelbrot_.reset();
            return;
        }
        const int requested_width = stage_widths[index];
        const int height = stage_heights[index];
        const std::size_t stride = static_cast<std::size_t>(mandelbrot.storage_width()) * 3;
        render_buffer_.resize(stride * static_cast<std::size_t>(height));
        const auto render_start = std::chrono::steady_clock::now();
        try {
            mandelbrot.generate_frame({
                .bgr = render_buffer_.data(),
                .bgr_stride = stride,
            });
        } catch (...) {
            std::lock_guard<std::mutex> lock(active_mutex_);
            active_mandelbrot_.reset();
            throw;
        }
        const double elapsed_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                       render_start)
                .count();
        const bool cancelled = mandelbrot.is_cancelled();
        {
            std::lock_guard<std::mutex> lock(active_mutex_);
            active_mandelbrot_.reset();
        }
        if (cancelled || !is_current_revision(request.revision)) {
            return;
        }

        bool used_gpu = gpu_direct || stage_gpu_perturbation;
        const bool used_perturbation = use_hp;
        std::string backend_name = used_gpu ? backend_name_ : "cpu";
        std::string device_name = used_gpu ? device_name_ : std::string();
        bool stage_precision_limited = precision_limited;
        std::string fallback_note;
        if (gpu_direct && mandelbrot.backend_failed()) {
            backend_disabled_ = true;
            const char* const error = mandelbrot.backend_error();
            backend_status_ = std::string("CPU fallback (") +
                              (error != nullptr && error[0] != '\0'
                                   ? std::string(error)
                                   : std::string("GPU backend failed")) +
                              ")";
            backend_status = backend_status_;
            used_gpu = false;
            backend_name = "cpu";
            device_name.clear();
        }
        if (stage_gpu_perturbation && mandelbrot.perturbation_backend_failed()) {
            perturbation_backend_disabled_ = true;
            const char* const error = mandelbrot.backend_error();
            fallback_note = std::string("CPU BLA fallback (") +
                            (error != nullptr && error[0] != '\0'
                                 ? std::string(error)
                                 : std::string("GPU perturbation failed")) +
                            ")";
            used_gpu = false;
            backend_name = "cpu";
            device_name.clear();
        }

        std::string status;
        if (gpu_direct) {
            status = used_gpu ? "GPU realtime" : "CPU fallback";
        } else if (used_perturbation) {
            if (used_gpu) {
                status = "GPU HP/BLA+SA";
            } else {
                status = bla_table_ != nullptr ? "CPU HP/BLA+SA" : "CPU HP perturbation";
            }
        } else {
            status = request.draft_only ? "CPU draft" : "CPU progressive";
        }
        if (stage_precision_limited) {
            status += " (precision limited)";
        }
        if (!fallback_note.empty()) {
            status += " | " + fallback_note;
        }
        if (!backend_status.empty()) {
            status += " | " + backend_status;
        }
        if (!orbit_status_.empty() && (use_hp || needs_deep_path)) {
            status += " | " + orbit_status_;
        }

        const bool final_stage =
            gpu_direct ? !request.draft_only : (!request.draft_only && index == planned_count - 1);
        PreviewFrame frame;
        frame.width = requested_width;
        frame.height = height;
        frame.stage_index = index;
        frame.stage_count = planned_count;
        frame.final = final_stage;
        frame.revision = request.revision;
        frame.render_ms = elapsed_ms;
        frame.used_gpu = used_gpu;
        frame.used_perturbation = used_perturbation;
        frame.precision_limited = stage_precision_limited;
        frame.incremental = false;
        frame.rendered_pixels = static_cast<std::uint64_t>(requested_width) *
                                static_cast<std::uint64_t>(height);
        frame.zoom = request.view.zoom;
        frame.center_x = request.view.center_x;
        frame.center_y = request.view.center_y;
        frame.center_x_text = request.view.center_x_text;
        frame.center_y_text = request.view.center_y_text;
        frame.backend_name = backend_name;
        frame.device_name = device_name;
        frame.status = status;
        frame.rgb.resize(static_cast<std::size_t>(requested_width) *
                         static_cast<std::size_t>(height) * 3);
        for (int row = 0; row < height; ++row) {
            std::memcpy(frame.rgb.data() +
                            static_cast<std::size_t>(row) *
                                static_cast<std::size_t>(requested_width) * 3,
                        render_buffer_.data() + static_cast<std::size_t>(row) * stride,
                        static_cast<std::size_t>(requested_width) * 3);
        }
        if (final_stage) {
            cached_.valid = true;
            cached_.width = requested_width;
            cached_.height = height;
            cached_.zoom = request.view.zoom;
            cached_.center_x = request.view.center_x;
            cached_.center_y = request.view.center_y;
            cached_.center_x_text = request.view.center_x_text;
            cached_.center_y_text = request.view.center_y_text;
            cached_.shift_x = 0;
            cached_.shift_y = 0;
            cached_.settings = settings;
            cached_.anchor = stage.mandelbrot;
            cached_.rgb = frame.rgb;
            cached_.used_gpu = used_gpu;
            cached_.used_perturbation = used_perturbation;
            cached_.precision_limited = stage_precision_limited;
            cached_.backend_name = backend_name;
            cached_.device_name = device_name;
            cached_.status_base = status;
        }
        publish(std::move(frame));
        if (request.draft_only) {
            return;
        }
    }
}

void ProgressiveRenderer::worker_loop() {
    for (;;) {
        Request request;
        {
            std::unique_lock<std::mutex> lock(request_mutex_);
            request_cv_.wait(lock, [this]() { return stop_requested_ || has_pending_request_; });
            if (stop_requested_) {
                return;
            }
            request = pending_request_;
            has_pending_request_ = false;
            pending_request_.revision = 0;
            worker_busy_ = true;
            active_draft_.store(request.draft_only, std::memory_order_relaxed);
        }
        try {
            render_request(request);
        } catch (const std::exception& error) {
            {
                std::lock_guard<std::mutex> lock(frame_mutex_);
                stats_.status = std::string("render error: ") + error.what();
                stats_.revision = request.revision;
            }
            frame_cv_.notify_all();
        } catch (...) {
            {
                std::lock_guard<std::mutex> lock(frame_mutex_);
                stats_.status = "render error";
                stats_.revision = request.revision;
            }
            frame_cv_.notify_all();
        }
        bool dropped = false;
        {
            std::lock_guard<std::mutex> lock(request_mutex_);
            worker_busy_ = false;
            active_draft_.store(false, std::memory_order_relaxed);
            dropped = latest_revision_ != request.revision;
        }
        if (dropped) {
            std::lock_guard<std::mutex> lock(frame_mutex_);
            ++stats_.frames_dropped;
        }
        frame_cv_.notify_all();
        request_cv_.notify_all();
    }
}

} // namespace mandelbrot_preview
