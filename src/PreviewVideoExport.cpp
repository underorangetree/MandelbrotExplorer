#include "PreviewVideoExport.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <opencv2/core.hpp>
#include <opencv2/videoio.hpp>
#include "BackendSelection.h"
#include "BlaTable.h"
#include "GpuPolicy.h"
#include "Mandelbrot.h"
#include "MandelbrotLimits.h"
#include "ProgressiveRenderer.h"
#include "ReferenceOrbit.h"
#include "VideoCodec.h"
#include "ViewSequence.h"
#ifdef MANDELBROT_EXPLORER_WITH_HP
#include "HighPrecision.h"
#endif

namespace mandelbrot_preview {
namespace {

auto parse_backend_choice(const std::string& name) -> BackendChoice {
    if (name == "cpu") return BackendChoice::Cpu;
    if (name == "vulkan") return BackendChoice::Vulkan;
    if (name == "cuda") return BackendChoice::Cuda;
    if (name == "gpu") return BackendChoice::Gpu;
    return BackendChoice::Auto;
}

#ifdef MANDELBROT_EXPLORER_WITH_HP
auto format_double(double value) -> std::string {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.17g", value);
    return buffer;
}
#endif

auto temporary_video_path(const std::string& output_path) -> std::string {
    const std::size_t slash = output_path.find_last_of("/\\");
    const std::size_t dot = output_path.find_last_of('.');
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
        return output_path.substr(0, dot) + ".part" + output_path.substr(dot);
    }
    return output_path + ".part";
}

auto remove_file(const std::string& path) -> void {
    if (!path.empty()) {
        std::remove(path.c_str());
    }
}

} // namespace

VideoExporter::VideoExporter() = default;

VideoExporter::~VideoExporter() {
    stop();
}

auto VideoExporter::running() const -> bool {
    return running_.load(std::memory_order_relaxed);
}

auto VideoExporter::progress() const -> VideoExportProgress {
    std::lock_guard<std::mutex> lock(progress_mutex_);
    return progress_;
}

void VideoExporter::set_progress(VideoExportProgress progress) {
    std::lock_guard<std::mutex> lock(progress_mutex_);
    progress_ = std::move(progress);
}

auto VideoExporter::start(const RenderSettings& settings, double fps,
                          double duration_seconds, const std::string& output_path,
                          const std::string& codec, int quality, std::string& error)
    -> bool {
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true)) {
        error = "an export is already running";
        return false;
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    if (output_path.empty()) {
        error = "output path must not be empty";
        running_.store(false);
        return false;
    }
    if (!std::isfinite(fps) || fps <= 0.0) {
        error = "FPS must be finite and positive";
        running_.store(false);
        return false;
    }
    if (!std::isfinite(duration_seconds) || duration_seconds <= 0.0) {
        error = "duration must be finite and positive";
        running_.store(false);
        return false;
    }
    if (fps * duration_seconds < 1.0) {
        error = "FPS * duration must be at least one frame";
        running_.store(false);
        return false;
    }
    if (!mandelbrot::video_codec_known(codec)) {
        error = "unknown codec: " + codec;
        running_.store(false);
        return false;
    }
    if (quality < -1 || quality > 100) {
        error = "quality must be -1 (encoder default) or between 0 and 100";
        running_.store(false);
        return false;
    }
    RenderSettings export_settings = settings;
    export_settings.width &= ~1;
    export_settings.height &= ~1;
    if (export_settings.width < mandelbrot::min_dimension ||
        export_settings.height < mandelbrot::min_dimension ||
        export_settings.width > mandelbrot::max_dimension ||
        export_settings.height > mandelbrot::max_dimension) {
        error = "invalid export resolution";
        running_.store(false);
        return false;
    }
    if (export_settings.max_iterations < mandelbrot::min_iteration_count ||
        export_settings.max_iterations > mandelbrot::max_iteration_count) {
        error = "invalid max iterations";
        running_.store(false);
        return false;
    }
    if (export_settings.threads < 0 ||
        export_settings.threads > mandelbrot::max_thread_count) {
        error = "invalid thread count";
        running_.store(false);
        return false;
    }
    const double frame_count = fps * duration_seconds;
    cancel_requested_.store(false);
    {
        std::lock_guard<std::mutex> lock(progress_mutex_);
        progress_ = {};
        progress_.state = VideoExportState::Running;
        progress_.total_frames = static_cast<int>(std::ceil(frame_count - 1e-9));
        progress_.output_path = output_path;
        progress_.message = "Preparing export...";
    }
    worker_ = std::thread([this, export_settings, fps, frame_count, output_path,
                           codec, quality]() mutable {
        run(std::move(export_settings), fps, frame_count, output_path, codec, quality);
    });
    return true;
}

void VideoExporter::cancel() {
    cancel_requested_.store(true, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(active_mutex_);
    if (active_ != nullptr) {
        active_->request_cancel();
    }
}

void VideoExporter::stop() {
    cancel();
    if (worker_.joinable()) {
        worker_.join();
    }
    running_.store(false, std::memory_order_relaxed);
}

void VideoExporter::run(RenderSettings settings, double fps, double frame_count,
                        std::string output_path, std::string codec, int quality) {
    const int total_frames = std::max(1, static_cast<int>(std::ceil(frame_count - 1e-9)));
    const auto start_time = std::chrono::steady_clock::now();
    const std::string temp_path = temporary_video_path(output_path);
    remove_file(temp_path);
    cv::VideoWriter writer;
    std::shared_ptr<Mandelbrot> mandelbrot;
    std::string status = "Preparing renderer...";
    auto report = [this, total_frames, output_path, start_time](
                      VideoExportState state, int frame, const std::string& message) {
        const auto elapsed = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - start_time);
        VideoExportProgress progress;
        progress.state = state;
        progress.frame = std::clamp(frame, 0, total_frames);
        progress.total_frames = total_frames;
        progress.fraction =
            total_frames > 0 ? static_cast<double>(progress.frame) /
                                   static_cast<double>(total_frames)
                             : 0.0;
        progress.elapsed_seconds = elapsed.count();
        progress.render_fps =
            elapsed.count() > 0.0 ? static_cast<double>(progress.frame) / elapsed.count()
                                  : 0.0;
        progress.estimated_remaining_seconds =
            progress.render_fps > 0.0
                ? static_cast<double>(total_frames - progress.frame) / progress.render_fps
                : 0.0;
        progress.output_path = output_path;
        progress.message = message;
        set_progress(std::move(progress));
    };
    try {
        mandelbrot = std::make_shared<Mandelbrot>(
            settings.width, settings.height, settings.max_iterations, settings.threads);
        {
            std::lock_guard<std::mutex> lock(active_mutex_);
            active_ = mandelbrot;
        }
        if (!settings.kernel.empty() &&
            !mandelbrot->set_kernel(settings.kernel.c_str())) {
            throw std::invalid_argument("unknown or unsupported kernel: " + settings.kernel);
        }
        if (settings.precision == "float32") {
            mandelbrot->set_precision(Mandelbrot::Precision::Float32);
        } else if (settings.precision == "double-single") {
            mandelbrot->set_precision(Mandelbrot::Precision::DoubleSingle);
        }
        mandelbrot->set_color_settings(settings.color);
        mandelbrot->set_pixel_order(Mandelbrot::PixelOrder::Bgr);

        std::unique_ptr<RenderBackend> backend;
        if (settings.backend != "cpu") {
            const BackendChoice choice = parse_backend_choice(settings.backend);
            const bool requested = settings.backend != "auto";
            std::string backend_error;
            backend = create_backend(choice, backend_error, settings.device);
            if (!backend && requested) {
                throw std::runtime_error("could not create the " + settings.backend +
                                         " backend: " + backend_error);
            }
            if (backend != nullptr && settings.precision == "float64") {
                const auto decision =
                    evaluate_gpu_float64(*backend, !requested, requested);
                if (decision.action == GpuPolicyAction::Unavailable && requested) {
                    throw std::runtime_error(decision.message);
                }
                if (decision.action == GpuPolicyAction::FallBack ||
                    decision.action == GpuPolicyAction::Unavailable) {
                    backend.reset();
                } else if (!decision.message.empty()) {
                    status = decision.message;
                }
            }
            if (backend != nullptr) {
                mandelbrot->set_backend(backend.get());
            }
        }
        if (!backend) {
            status = "Rendering on CPU";
        } else {
            status = std::string("Rendering on ") + backend->name() + " (" +
                     backend->device_name() + ")";
        }

        const double last_frame = std::max(0.0, std::ceil(frame_count) - 1.0);
        const double deepest_zoom =
            std::max(mandelbrot::animation_zoom(0.0, frame_count, settings.animation),
                     mandelbrot::animation_zoom(last_frame, frame_count, settings.animation));
        mandelbrot->setView(deepest_zoom, settings.animation.center_x,
                            settings.animation.center_y);
        const ViewPrecisionInfo deepest_precision = compute_view_precision(
            settings, deepest_zoom, settings.animation.center_x,
            settings.animation.center_y);
        bool has_hp_orbit = false;
        std::string hp_status;
#ifdef MANDELBROT_EXPLORER_WITH_HP
        if (deepest_precision.needs_perturbation) {
            status = "Computing high-precision reference orbit...";
            report(VideoExportState::Running, 0, status);
            std::string center_x_text = settings.center_x_text;
            std::string center_y_text = settings.center_y_text;
            if (center_x_text.empty()) {
                center_x_text = format_double(settings.animation.center_x);
            }
            if (center_y_text.empty()) {
                center_y_text = format_double(settings.animation.center_y);
            }
            const double magnitude =
                std::max(std::fabs(settings.animation.center_x),
                         std::fabs(settings.animation.center_y));
            const std::uint32_t bits =
                mandelbrot::high_precision_bits(deepest_zoom, magnitude);
            std::vector<std::pair<double, double>> secondary_offsets;
            if (settings.multi_reference) {
                const double delta =
                    4.0 / static_cast<double>(std::max(settings.width, settings.height)) /
                    deepest_zoom;
                const double offset_x = 0.5 * settings.width * delta;
                const double offset_y = 0.5 * settings.height * delta;
                secondary_offsets = {
                    {-offset_x, -offset_y},
                    {offset_x, -offset_y},
                    {-offset_x, offset_y},
                    {offset_x, offset_y},
                };
            }
            auto orbit_set = std::make_shared<mandelbrot::ReferenceOrbitSet>(
                mandelbrot::compute_reference_orbit_set_in_view(
                    {center_x_text, center_y_text}, settings.max_iterations, bits,
                    secondary_offsets, deepest_zoom, settings.width, settings.height));
            mandelbrot->set_reference_orbits(orbit_set);
            const auto& primary = orbit_set->primary;
            if (!primary.escaped && settings.max_iterations >= 256 &&
                primary.size() > static_cast<std::size_t>(settings.max_iterations)) {
                auto table = mandelbrot::build_bla_table(primary, 3.0 / deepest_zoom, 1e-4);
                if (table != nullptr && table->max_length > 1) {
                    mandelbrot->set_bla_table(std::move(table));
                    (void)mandelbrot->set_perturbation_kernel("bla");
                    mandelbrot->set_auto_series_approximation(true);
                }
            }
            mandelbrot->set_gpu_perturbation_enabled(settings.gpu_bla);
            mandelbrot->set_gpu_perturbation_auto(!settings.gpu_bla);
            has_hp_orbit = true;
            hp_status = "HP orbit " + std::to_string(primary.size()) + " pts";
            if (primary.escaped) {
                hp_status += " (early escape)";
            }
        }
#else
        if (deepest_precision.needs_perturbation) {
            throw std::runtime_error(
                "this animation needs high-precision support; rebuild with "
                "-DMANDELBROT_EXPLORER_WITH_HP=ON");
        }
#endif
        if (has_hp_orbit) {
            status += " | " + hp_status;
        }

        writer.open(temp_path, mandelbrot::video_codec_fourcc(codec), fps,
                    cv::Size(settings.width, settings.height));
        if (!writer.isOpened()) {
            throw std::runtime_error("could not open the output video file (codec: " +
                                     codec + ")");
        }
        if (quality >= 0 &&
            !writer.set(cv::VIDEOWRITER_PROP_QUALITY, static_cast<double>(quality))) {
            status += " (encoder ignored quality)";
        }
        const mandelbrot::FrameReusePolicy reuse_policy =
            mandelbrot::frame_reuse_policy_from_environment();
        const Mandelbrot::FrameReuseOptions reuse_options{
            .enabled = reuse_policy.enabled,
            .min_fraction = reuse_policy.min_fraction,
        };
        cv::Mat storage[2] = {
            cv::Mat(settings.height, mandelbrot->storage_width(), CV_8UC3),
            cv::Mat(settings.height, mandelbrot->storage_width(), CV_8UC3),
        };
        cv::Mat views[2] = {
            storage[0](cv::Rect(0, 0, settings.width, settings.height)),
            storage[1](cv::Rect(0, 0, settings.width, settings.height)),
        };
        int previous_slot = -1;
        bool backend_warning = false;
        int rendered = 0;
        report(VideoExportState::Running, 0, status);
        for (; rendered < total_frames; ++rendered) {
            if (cancel_requested_.load(std::memory_order_relaxed)) {
                break;
            }
            const double zoom =
                mandelbrot::animation_zoom(rendered, frame_count, settings.animation);
            mandelbrot->setView(zoom, settings.animation.center_x,
                                settings.animation.center_y);
            if (has_hp_orbit) {
                const ViewPrecisionInfo frame_precision = compute_view_precision(
                    settings, zoom, settings.animation.center_x,
                    settings.animation.center_y);
                mandelbrot->set_perturbation_enabled(frame_precision.needs_perturbation);
            }
            const int slot = rendered & 1;
            Mandelbrot::FrameReuseStats reuse_stats;
            if (previous_slot >= 0 && reuse_options.enabled) {
                mandelbrot->generate_frame_reusing(
                    {.bgr = storage[slot].data, .bgr_stride = storage[slot].step},
                    {.bgr = storage[previous_slot].data,
                     .bgr_stride = storage[previous_slot].step},
                    &reuse_stats, reuse_options);
            } else {
                mandelbrot->generate_frame(
                    {.bgr = storage[slot].data, .bgr_stride = storage[slot].step});
            }
            previous_slot = slot;
            if (cancel_requested_.load(std::memory_order_relaxed)) {
                break;
            }
            if (!backend_warning && mandelbrot->backend_failed()) {
                backend_warning = true;
                const char* const backend_error = mandelbrot->backend_error();
                status = std::string("CPU fallback (") +
                         (backend_error != nullptr && backend_error[0] != '\0'
                              ? std::string(backend_error)
                              : std::string("GPU backend failed")) +
                         ")";
            }
            writer.write(views[slot]);
            report(VideoExportState::Running, rendered + 1, status);
        }
        writer.release();
        if (cancel_requested_.load(std::memory_order_relaxed)) {
            remove_file(temp_path);
            report(VideoExportState::Cancelled, rendered,
                   "Export cancelled; partial file removed");
        } else if (rendered < total_frames) {
            remove_file(temp_path);
            report(VideoExportState::Failed, rendered, "Export stopped before completion");
        } else {
            remove_file(output_path);
            if (std::rename(temp_path.c_str(), output_path.c_str()) != 0) {
                throw std::runtime_error("could not move the finished video to " + output_path);
            }
            report(VideoExportState::Completed, total_frames,
                   "Saved " + std::to_string(total_frames) + " frames to " + output_path);
        }
    } catch (const std::exception& error) {
        writer.release();
        remove_file(temp_path);
        report(VideoExportState::Failed, 0, error.what());
    } catch (...) {
        writer.release();
        remove_file(temp_path);
        report(VideoExportState::Failed, 0, "unknown export error");
    }
    {
        std::lock_guard<std::mutex> lock(active_mutex_);
        active_.reset();
    }
    running_.store(false, std::memory_order_relaxed);
}

} // namespace mandelbrot_preview
