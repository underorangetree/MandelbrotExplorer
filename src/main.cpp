#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <fstream>
#include <format>
#include <iostream>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <opencv2/core.hpp>
#include <opencv2/videoio.hpp>
#include "ExitStatus.h"
#include "CommandLine.h"
#include "GpuPolicy.h"
#include "Mandelbrot.h"
#include "VideoCodec.h"
#include "ViewSequence.h"
#ifdef MANDELBROT_EXPLORER_WITH_HP
#include "HighPrecision.h"
#endif
#ifdef MANDELBROT_EXPLORER_WITH_GPU
#include "VulkanBackend.h"
#endif
#ifdef MANDELBROT_EXPLORER_WITH_CUDA
#include "CudaBackend.h"
#endif

using TimePoint = std::chrono::time_point<std::chrono::steady_clock>;

volatile std::sig_atomic_t sigint_flag = 0;

constexpr int default_terminal_width = 100;
#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
#include <windows.h>
    static auto get_terminal_width() -> int {
        HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
        CONSOLE_SCREEN_BUFFER_INFO csbi;
        if (GetConsoleScreenBufferInfo(handle, &csbi) != 0) {
            return csbi.srWindow.Right - csbi.srWindow.Left + 1;
        }
        return default_terminal_width;
    }
#else
    #include <sys/ioctl.h>
    #include <unistd.h>
    static auto get_terminal_width() -> int {
        struct winsize w;
        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &w) == 0) {
            return w.ws_col;
        }
        char* cols = getenv("COLUMNS");
        if (cols) return atoi(cols);
        return default_terminal_width;
    }
#endif

static auto progress(double progress) -> void {
    constexpr int min_bar_width = 70;
    int bar_width = std::max(0, get_terminal_width() - min_bar_width);
    if (bar_width <= 0) {
        return;
    }
    std::cout << "\r[";
    int pos = static_cast<int>(bar_width * progress);
    for (int i = 0; i < pos; ++i) {
        std::cout << "=";
    }
    if (pos < bar_width) {
        std::cout << ">";
    }
    for (int i = pos + 1; i < bar_width; ++i) {
        std::cout << " ";
    }
    std::cout << std::format("] {:>3} % ", static_cast<int>(progress * 100.0));
}

static void sigint_handler(int) {
    sigint_flag = 1;
}

// Tries CUDA first for "gpu"/"auto" (NVIDIA-only), then Vulkan. Explicit
// "cuda"/"vulkan" requests do not fall through to the other backend.
static auto create_requested_backend(const std::string& requested,
                                     [[maybe_unused]] int device_index,
                                     std::string& error) -> std::unique_ptr<RenderBackend> {
#ifdef MANDELBROT_EXPLORER_WITH_CUDA
    if (requested == "cuda" || requested == "gpu" || requested == "auto") {
        std::string cuda_error;
        if (auto cuda = CudaBackend::create_with_error(device_index, cuda_error)) {
            return cuda;
        }
        if (requested == "cuda") {
            error = cuda_error;
            return nullptr;
        }
        error = cuda_error;
    }
#endif
#ifdef MANDELBROT_EXPLORER_WITH_GPU
    if (requested == "vulkan" || requested == "gpu" || requested == "auto") {
        std::string vulkan_error;
        if (auto vulkan = VulkanBackend::create_with_error(device_index, vulkan_error)) {
            return vulkan;
        }
        error = vulkan_error;
        return nullptr;
    }
#endif
    if (requested == "cuda") {
        if (error.empty()) {
            error = "the CUDA backend was not built (configure with -DMANDELBROT_EXPLORER_WITH_CUDA=ON)";
        }
    } else if (requested == "vulkan" || requested == "gpu") {
        if (error.empty()) {
            error = "the Vulkan backend was not built (configure with -DMANDELBROT_EXPLORER_WITH_GPU=ON)";
        }
    } else {
        error = "no GPU backend is available";
    }
    return nullptr;
}

static auto run(const RenderConfig& config, double progress_update_interval) -> int {
    std::signal(SIGINT, sigint_handler);
    Mandelbrot mandelbrot(config.width, config.height, config.max_iterations, config.threads);
    bool gpu_bla_enabled = config.gpu_bla;
    bool gpu_bla_auto = !config.gpu_bla;
    if (const char* value = std::getenv("MB_GPU_BLA")) {
        if (std::strcmp(value, "1") == 0 || std::strcmp(value, "on") == 0 ||
            std::strcmp(value, "true") == 0) {
            gpu_bla_enabled = true;
            gpu_bla_auto = false;
        } else if (std::strcmp(value, "0") == 0 || std::strcmp(value, "off") == 0 ||
                   std::strcmp(value, "false") == 0) {
            gpu_bla_enabled = false;
            gpu_bla_auto = false;
        } else if (std::strcmp(value, "auto") == 0) {
            gpu_bla_enabled = false;
            gpu_bla_auto = true;
        }
    }
    mandelbrot.set_gpu_perturbation_enabled(gpu_bla_enabled);
    mandelbrot.set_gpu_perturbation_auto(gpu_bla_auto);
    if (config.kernel != "auto" && !mandelbrot.set_kernel(config.kernel.c_str())) {
        std::cerr << "Requested kernel '" << config.kernel << "' is not available on this CPU/build.\n";
        return static_cast<int>(ExitStatus::InvalidArgument);
    }
    if (config.precision == "float32") {
        mandelbrot.set_precision(Mandelbrot::Precision::Float32);
    } else if (config.precision == "double-single") {
        mandelbrot.set_precision(Mandelbrot::Precision::DoubleSingle);
    }
    mandelbrot.set_color_settings(config.color);
    std::string backend_description = "cpu";
    const bool gpu_auto = config.backend == "auto";
    const bool gpu_requested = config.backend != "cpu" && !gpu_auto;
    std::unique_ptr<RenderBackend> gpu_backend;
    if (config.backend != "cpu") {
        std::string gpu_error;
        gpu_backend = create_requested_backend(config.backend, config.device, gpu_error);
        if (!gpu_backend) {
            if (gpu_requested) {
                std::cerr << "Could not initialize the " << config.backend << " backend: " << gpu_error << "\n";
                return static_cast<int>(ExitStatus::GpuUnavailable);
            }
        } else if (config.precision == "float64") {
            const GpuPolicyDecision decision =
                evaluate_gpu_float64(*gpu_backend, gpu_auto, gpu_requested);
            if (!decision.message.empty()) {
                std::cerr << decision.message << "\n";
            }
            if (decision.action == GpuPolicyAction::Unavailable) {
                return static_cast<int>(ExitStatus::GpuUnavailable);
            }
            if (decision.action == GpuPolicyAction::FallBack) {
                gpu_backend.reset();
            }
        }
        if (gpu_backend != nullptr) {
            mandelbrot.set_backend(gpu_backend.get());
            backend_description = std::string(gpu_backend->name()) + " (" + gpu_backend->device_name() + ")";
        } else if (config.precision == "double-single") {
            std::cerr << "Note: double-single is a GPU direct path; using float64 on the CPU.\n";
        }
    }

    const double total_frames = config.fps * config.duration_seconds;
    const double last_frame = std::max(0.0, std::ceil(total_frames) - 1.0);
    const double start_zoom = mandelbrot::animation_zoom(0.0, total_frames, config.animation);
    const double end_zoom = mandelbrot::animation_zoom(last_frame, total_frames, config.animation);
    const double deepest_zoom = std::max(start_zoom, end_zoom);
    mandelbrot.setView(deepest_zoom, config.animation.center_x, config.animation.center_y);
    const double f64_min_step = mandelbrot.float64_min_step_ulps();
    bool has_hp_orbit = false;
    if (!config.force_direct && f64_min_step < config.perturbation_threshold_ulps) {
#ifdef MANDELBROT_EXPLORER_WITH_HP
        try {
            const auto bits = mandelbrot::high_precision_bits(
                deepest_zoom,
                std::max(std::fabs(config.animation.center_x), std::fabs(config.animation.center_y)));
            const char* const multi_env = std::getenv("MB_MULTI_REFERENCE");
            const bool multi_disabled =
                multi_env != nullptr &&
                (std::strcmp(multi_env, "0") == 0 || std::strcmp(multi_env, "off") == 0 ||
                 std::strcmp(multi_env, "false") == 0);
            std::vector<std::pair<double, double>> secondary_offsets;
            if (!multi_disabled) {
                const double delta =
                    4.0 / std::max(config.width, config.height) / deepest_zoom;
                const double offset_x = 0.5 * config.width * delta;
                const double offset_y = 0.5 * config.height * delta;
                secondary_offsets = {
                    {-offset_x, -offset_y},
                    {offset_x, -offset_y},
                    {-offset_x, offset_y},
                    {offset_x, offset_y},
                };
            }
            auto orbit_set = std::make_shared<mandelbrot::ReferenceOrbitSet>(
                mandelbrot::compute_reference_orbit_set_in_view(
                    {config.center_x_text, config.center_y_text}, config.max_iterations,
                    bits, secondary_offsets, deepest_zoom, config.width, config.height));
            auto orbit = std::shared_ptr<mandelbrot::ReferenceOrbit>(
                orbit_set, &orbit_set->primary);
            const std::size_t points = orbit->size();
            const bool escaped = orbit->escaped;
            const char* const requested_kernel = std::getenv("MB_PERTURBATION_KERNEL");
            const bool explicit_bla =
                requested_kernel != nullptr &&
                (std::strcmp(requested_kernel, "bla") == 0 ||
                 std::strcmp(requested_kernel, "bla-scalar") == 0 ||
                 std::strcmp(requested_kernel, "bla-avx2") == 0 ||
                 std::strcmp(requested_kernel, "bla-avx512") == 0 ||
                 std::strcmp(requested_kernel, "bla-neon") == 0);
            const bool auto_bla = requested_kernel == nullptr && !escaped &&
                                  config.max_iterations >= 256 &&
                                  points > static_cast<std::size_t>(config.max_iterations);
            bool bla_enabled = false;
            if ((explicit_bla || auto_bla) && !escaped &&
                points > static_cast<std::size_t>(config.max_iterations)) {
                auto table = mandelbrot::build_bla_table(*orbit, 3.0 / deepest_zoom, 1e-4);
                if (table != nullptr && table->max_length > 1) {
                    mandelbrot.set_bla_table(std::move(table));
                    bla_enabled = mandelbrot.set_perturbation_kernel(
                        explicit_bla ? requested_kernel : "bla");
                    if (bla_enabled) {
                        std::cout << "Perturbation kernel: BLA (max skip "
                                  << mandelbrot.bla_table()->max_length << ").\n";
                    }
                }
            }
            if (requested_kernel != nullptr && !explicit_bla) {
                if (!mandelbrot.set_perturbation_kernel(requested_kernel)) {
                    std::cerr << "Unknown perturbation kernel: " << requested_kernel << "\n";
                    return static_cast<int>(ExitStatus::InvalidArgument);
                }
            } else if (explicit_bla && !bla_enabled) {
                if (!mandelbrot.set_perturbation_kernel(requested_kernel)) {
                    std::cerr << "Unknown perturbation kernel: " << requested_kernel << "\n";
                    return static_cast<int>(ExitStatus::InvalidArgument);
                }
                std::cerr << "BLA is not available for this view; using scalar perturbation.\n";
            }
            const char* const sa_env = std::getenv("MB_SERIES_APPROX");
            const bool sa_disabled =
                sa_env != nullptr &&
                (std::strcmp(sa_env, "0") == 0 || std::strcmp(sa_env, "off") == 0 ||
                 std::strcmp(sa_env, "false") == 0);
            if (!sa_disabled && bla_enabled) {
                double epsilon = 1e-8;
                if (const char* value = std::getenv("MB_SERIES_APPROX_EPS")) {
                    const double parsed = std::atof(value);
                    if (parsed > 0.0) {
                        epsilon = parsed;
                    }
                }
                int min_terms = 4;
                int max_terms = mandelbrot::max_series_terms;
                if (const char* value = std::getenv("MB_SERIES_APPROX_TERMS")) {
                    const int terms =
                        std::clamp(std::atoi(value), 1, mandelbrot::max_series_terms);
                    min_terms = terms;
                    max_terms = terms;
                }
                mandelbrot.set_auto_series_approximation(true, epsilon, min_terms, max_terms);
                std::cout << "Series approximation: auto (terms " << min_terms << ".."
                          << max_terms << ", epsilon " << epsilon << ").\n";
            }
            mandelbrot.set_reference_orbits(std::move(orbit_set));
            has_hp_orbit = true;
            std::cout << "High-precision reference orbit: " << points << " points at " << bits
                      << " bits";
            if (!secondary_offsets.empty()) {
                std::cout << " (+" << secondary_offsets.size() << " secondary references)";
            }
            if (escaped) {
                std::cout << " (escaped early; deeper pixels fall back to double).";
            }
            std::cout << "\n";
        } catch (const std::bad_alloc&) {
            throw;
        } catch (const std::exception& error) {
            std::cerr << "High-precision center/reference orbit failed: " << error.what() << "\n";
            return static_cast<int>(ExitStatus::InvalidArgument);
        }
#else
        std::cerr << "This view needs high-precision rendering, but this build has no "
                     "high-precision support. Rebuild with -DMANDELBROT_EXPLORER_WITH_HP=ON "
                     "(Boost.Multiprecision mpfr_float + MPFR/GMP) or reduce --end-zoom.\n";
        return static_cast<int>(ExitStatus::InvalidArgument);
#endif
    }

    const int fourcc = mandelbrot::video_codec_fourcc(config.codec);
    cv::VideoWriter writer(config.output_file, fourcc, config.fps, cv::Size(config.width, config.height));
    if (!writer.isOpened()) {
        std::cerr << "Could not open the output video file for write (codec: " << config.codec << ").\n";
        return static_cast<int>(ExitStatus::VideoWriterError);
    }
    if (config.quality >= 0 && !writer.set(cv::VIDEOWRITER_PROP_QUALITY, static_cast<double>(config.quality))) {
        std::cerr << "Warning: the " << config.codec << " encoder does not support --quality.\n";
    }

    std::ofstream frame_times;
    if (!config.frame_times_file.empty()) {
        frame_times.open(config.frame_times_file);
        if (!frame_times) {
            std::cerr << "Could not open the frame-times file for write: "
                      << config.frame_times_file << "\n";
            return static_cast<int>(ExitStatus::InvalidArgument);
        }
        frame_times << "frame,zoom,render_ms\n";
    }
    const std::string kernel_description =
        gpu_backend != nullptr ? std::string(gpu_backend->name()) + " compute" : mandelbrot.kernel_name();
    std::cout << std::format("Video will be saved to {}. Using {} threads. Backend: {}. Kernel: {}. Precision: {}. Codec: {}.\n", config.output_file, mandelbrot.thread_count(), backend_description, kernel_description, config.precision, config.codec);

    // Render and encode form a producer/consumer pipeline: the main thread
    // renders frame N+1 into a free buffer while the writer thread encodes frame
    // N. A few buffers are enough to keep the encoder busy; the queue bounds how
    // many frames can be in flight, so memory stays flat if the encoder is slow.
    constexpr std::size_t frame_buffer_count = 3;
    struct FrameBuffer {
        cv::Mat storage;  // padded width, written by the kernels
        cv::Mat view;     // cropped to the requested width, handed to the encoder
    };
    std::vector<FrameBuffer> frame_buffers;
    frame_buffers.reserve(frame_buffer_count);
    std::deque<int> free_indices;
    for (std::size_t index = 0; index < frame_buffer_count; ++index) {
        FrameBuffer buffer;
        buffer.storage = cv::Mat(config.height, mandelbrot.storage_width(), CV_8UC3);
        buffer.view = buffer.storage(cv::Rect(0, 0, config.width, config.height));
        frame_buffers.push_back(std::move(buffer));
        free_indices.push_back(static_cast<int>(index));
    }

    std::mutex queue_mutex;
    std::condition_variable free_cv;
    std::condition_variable ready_cv;
    std::deque<int> ready_indices;
    bool pipeline_done = false;
    std::exception_ptr writer_error;

    // The writer is the only thread that touches the VideoWriter. It encodes
    // every queued frame before exiting and reports failures back to run().
    std::thread writer_thread([&] {
        for (;;) {
            int index = -1;
            {
                std::unique_lock<std::mutex> lock(queue_mutex);
                ready_cv.wait(lock, [&] { return !ready_indices.empty() || pipeline_done; });
                if (ready_indices.empty()) {
                    return;
                }
                index = ready_indices.front();
                ready_indices.pop_front();
            }
            try {
                writer.write(frame_buffers[static_cast<std::size_t>(index)].view);
            } catch (...) {
                {
                    std::lock_guard<std::mutex> lock(queue_mutex);
                    writer_error = std::current_exception();
                    pipeline_done = true;
                }
                free_cv.notify_all();
                ready_cv.notify_all();
                return;
            }
            {
                std::lock_guard<std::mutex> lock(queue_mutex);
                free_indices.push_back(index);
            }
            free_cv.notify_one();
        }
    });

    if (config.precision == "float32" && !has_hp_orbit) {
        // The hard limit is the float ULP at the coordinate magnitude, not an
        // absolute pixel spacing: adding a tiny delta to a large center loses
        // low bits when rounding to float. Check the actual float32 coordinate
        // arrays at both ends of the animation (the tightest zoom is one of
        // them) instead of using a fixed zoom threshold.
        mandelbrot.setView(start_zoom, config.animation.center_x, config.animation.center_y);
        double min_step = mandelbrot.float32_min_step_ulps();
        mandelbrot.setView(end_zoom, config.animation.center_x, config.animation.center_y);
        min_step = std::min(min_step, mandelbrot.float32_min_step_ulps());
        if (min_step <= 0.0) {
            std::cerr << "Warning: float32 coordinates collapse at this view "
                         "(adjacent pixels map to the same float); use --precision float64 "
                         "or reduce --end-zoom to avoid blocky output.\n";
        } else if (min_step < 2.0) {
            std::cerr << std::format(
                "Warning: float32 pixel spacing is only {:.2f} ULP at the deepest view; "
                "expect visible quantization/blockiness. Use --precision float64 or reduce --end-zoom.\n",
                min_step);
        }
    }
    const mandelbrot::FrameReusePolicy reuse_policy =
        mandelbrot::frame_reuse_policy_from_environment();
    const Mandelbrot::FrameReuseOptions reuse_options{
        .enabled = reuse_policy.enabled,
        .min_fraction = reuse_policy.min_fraction,
    };
    double zoom = NAN;
    double render_speed = 0.0;
    double progress_update_elapsed = 0;
    int frame = 0;
    int previous_frame_index = -1;
    int reported_reuse_numerator = 0;
    int reported_reuse_denominator = 0;
    bool backend_failure_reported = false;
    bool perturbation_backend_failure_reported = false;
    auto render_start_time = std::chrono::steady_clock::now();
    try {
        for (; frame < total_frames; ++frame) {
            if (sigint_flag != 0) {
                break;
            }
            int index = -1;
            {
                std::unique_lock<std::mutex> lock(queue_mutex);
                free_cv.wait(lock, [&] { return !free_indices.empty() || pipeline_done; });
                if (free_indices.empty()) {
                    break; // the writer thread reported an error
                }
                index = free_indices.front();
                free_indices.pop_front();
            }
            zoom = mandelbrot::animation_zoom(frame, total_frames, config.animation);
            mandelbrot.setView(zoom, config.animation.center_x, config.animation.center_y);
            if (has_hp_orbit) {
                const double frame_min_step = config.precision == "float32"
                    ? mandelbrot.float32_min_step_ulps()
                    : mandelbrot.float64_min_step_ulps();
                mandelbrot.set_perturbation_enabled(frame_min_step < config.perturbation_threshold_ulps);
            }
            TimePoint start = std::chrono::steady_clock::now();
            Mandelbrot::FrameReuseStats reuse_stats;
            if (previous_frame_index >= 0 && reuse_options.enabled) {
                mandelbrot.generate_into_reusing(
                    frame_buffers[static_cast<std::size_t>(index)].storage.data,
                    frame_buffers[static_cast<std::size_t>(index)].storage.step,
                    frame_buffers[static_cast<std::size_t>(previous_frame_index)].storage.data,
                    frame_buffers[static_cast<std::size_t>(previous_frame_index)].storage.step,
                    &reuse_stats, reuse_options);
            } else {
                mandelbrot.generate_into(
                    frame_buffers[static_cast<std::size_t>(index)].storage.data,
                    frame_buffers[static_cast<std::size_t>(index)].storage.step);
            }
            if (reuse_stats.active &&
                (reuse_stats.ratio_numerator != reported_reuse_numerator ||
                 reuse_stats.ratio_denominator != reported_reuse_denominator)) {
                reported_reuse_numerator = reuse_stats.ratio_numerator;
                reported_reuse_denominator = reuse_stats.ratio_denominator;
                std::cout << std::format(
                    "Frame reuse: {}x zoom ratio ({}%), {} of {} pixels reused.\n",
                    static_cast<double>(reuse_stats.ratio_numerator) /
                        static_cast<double>(reuse_stats.ratio_denominator),
                    reuse_stats.reuse_fraction * 100.0, reuse_stats.reused_pixels,
                    reuse_stats.total_pixels);
            }
            previous_frame_index = index;
            if (!backend_failure_reported && mandelbrot.backend_failed()) {
                std::cerr << "Warning: " << mandelbrot.backend_error()
                          << "; continuing on the CPU.\n";
                backend_failure_reported = true;
            }
            if (!perturbation_backend_failure_reported &&
                mandelbrot.perturbation_backend_failed()) {
                std::cerr << "Warning: " << mandelbrot.backend_error()
                          << "; continuing with CPU BLA.\n";
                perturbation_backend_failure_reported = true;
            }
            TimePoint end = std::chrono::steady_clock::now();
            double elapsed = static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(end - start).count()) / 1'000'000.0;
            if (frame_times) {
                frame_times << std::format("{},{:.17g},{:.6f}\n", frame, zoom, elapsed * 1000.0);
            }
            progress_update_elapsed += elapsed;
            if (elapsed > 0.0) {
                render_speed = (0.63 * render_speed) + (0.37 / elapsed);
            }
            if (progress_update_elapsed > progress_update_interval) {
                progress(static_cast<double>(frame) / total_frames);
                std::cout << std::format("Frame {:>3} rendered in {:#.4g} ms. Approximate speed {:#.4g} FPS.", frame, elapsed * 1000, render_speed) << std::flush;
                progress_update_elapsed = 0;
            }
            {
                std::lock_guard<std::mutex> lock(queue_mutex);
                ready_indices.push_back(index);
            }
            ready_cv.notify_one();
        }
    } catch (...) {
        {
            std::lock_guard<std::mutex> lock(queue_mutex);
            pipeline_done = true;
        }
        ready_cv.notify_all();
        writer_thread.join();
        throw;
    }
    {
        std::lock_guard<std::mutex> lock(queue_mutex);
        pipeline_done = true;
    }
    ready_cv.notify_all();
    writer_thread.join();
    if (writer_error != nullptr) {
        std::rethrow_exception(writer_error);
    }
    std::cout << "\r\033[2K";
    if (sigint_flag != 0) {
        std::cout << "Interrupt signal received. Exiting...\n";
    } else {
        progress(1.0);
    }
    writer.release();
    auto render_end_time = std::chrono::steady_clock::now();
    auto total_elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(render_end_time - render_start_time).count();
    const double average_fps = (total_elapsed > 0)
        ? static_cast<double>(frame) / (static_cast<double>(total_elapsed) / 1000.0)
        : 0.0;
    std::cout << std::format("\nTotal rendering time: {} ms. Average speed: {:.4g} FPS\n", total_elapsed, average_fps);
    return 0;
}

auto main(int argc, char* argv[]) -> int {
    RenderConfig config;
    constexpr double progress_update_interval = 0.5;
    try {
        if (auto result = parse_command_line({argv, static_cast<size_t>(argc)}, config)) {
            return static_cast<int>(*result);
        }
        if (!config.export_config_file.empty()) {
            const mandelbrot::RenderJobConfig job = render_job_from_render_config(config);
            std::string error;
            if (!mandelbrot::save_render_job_config(config.export_config_file, job, error)) {
                std::cerr << "Could not export config: " << error << "\n";
                return static_cast<int>(ExitStatus::InvalidArgument);
            }
            std::cout << "Exported config to " << config.export_config_file << "\n";
            return static_cast<int>(ExitStatus::Success);
        }
        return run(config, progress_update_interval);
    } catch (const std::invalid_argument& error) {
        std::cerr << "Invalid argument: " << error.what() << "\n";
        return static_cast<int>(ExitStatus::InvalidArgument);
    } catch (const cv::Exception& error) {
        std::cerr << "OpenCV error: " << error.what() << "\n";
        return static_cast<int>(ExitStatus::RuntimeError);
    } catch (const std::bad_alloc&) {
        std::cerr << "Memory allocation failed.\n";
        return static_cast<int>(ExitStatus::MemoryAllocationError);
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << "\n";
        return static_cast<int>(ExitStatus::RuntimeError);
    }
}
