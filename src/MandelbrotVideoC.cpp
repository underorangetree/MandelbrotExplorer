#include "mandelbrot_explorer/video.h"
#include <cmath>
#include <cstddef>
#include <exception>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <opencv2/core.hpp>
#include <opencv2/videoio.hpp>
#include "BackendSelection.h"
#include "ColorC.h"
#include "Mandelbrot.h"
#include "MandelbrotOpenCV.h"
#include "VideoCodec.h"
#include "ViewSequence.h"

namespace {

thread_local std::string last_error;

// Thrown when the encoder cannot be opened; mapped to MB_VIDEO_ERROR so callers
// can distinguish "no usable video backend" from real failures.
struct VideoWriterError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

template <typename Function>
auto guard(Function&& function) -> mb_status {
    try {
        function();
        return MB_OK;
    } catch (const std::invalid_argument& error) {
        last_error = error.what();
        return MB_INVALID_ARGUMENT;
    } catch (const GpuUnavailableError& error) {
        last_error = error.what();
        return MB_GPU_UNAVAILABLE;
    } catch (const VideoWriterError& error) {
        last_error = error.what();
        return MB_VIDEO_ERROR;
    } catch (const std::bad_alloc&) {
        last_error = "memory allocation failed";
        return MB_INTERNAL_ERROR;
    } catch (const std::exception& error) {
        last_error = error.what();
        return MB_INTERNAL_ERROR;
    } catch (...) {
        last_error = "unknown error";
        return MB_INTERNAL_ERROR;
    }
}

// The original (0.6.0) layout. Newer callers may append fields and older
// callers may pass a smaller struct_size, as long as it covers this prefix.
constexpr std::size_t min_video_params_size = offsetof(mb_video_params, center_x);
// Optional field groups appended after the 0.6.0 layout.
constexpr std::size_t view_params_size = offsetof(mb_video_params, end_zoom) + sizeof(double);
constexpr std::size_t precision_params_size =
    offsetof(mb_video_params, precision) + sizeof(mb_precision);
constexpr std::size_t backend_params_size =
    offsetof(mb_video_params, backend) + sizeof(mb_backend);
constexpr std::size_t device_params_size =
    offsetof(mb_video_params, device) + sizeof(int);
constexpr std::size_t easing_params_size =
    offsetof(mb_video_params, easing) + sizeof(mb_easing);
constexpr std::size_t color_palette_params_size =
    offsetof(mb_video_params, palette) + sizeof(const char*);
constexpr std::size_t color_stops_params_size =
    offsetof(mb_video_params, palette_stops) + sizeof(const char*);
constexpr std::size_t palette_cycle_params_size =
    offsetof(mb_video_params, palette_cycle) + sizeof(int);
constexpr std::size_t smooth_color_params_size =
    offsetof(mb_video_params, smooth_color) + sizeof(int);
constexpr std::size_t interior_color_params_size =
    offsetof(mb_video_params, interior_color) + sizeof(std::uint32_t);

auto require_params(const mb_video_params* params) -> bool {
    if (params == nullptr) {
        last_error = "params must not be null";
        return false;
    }
    if (params->struct_size < min_video_params_size) {
        last_error = "mb_video_params.struct_size is too small";
        return false;
    }
    return true;
}

void apply_video_backend(Mandelbrot& impl, mb_backend requested, int device_index,
                         std::unique_ptr<RenderBackend>& holder) {
    if (requested == MB_BACKEND_CPU) {
        return;
    }
    BackendChoice choice;
    switch (requested) {
        case MB_BACKEND_GPU: choice = BackendChoice::Gpu; break;
        case MB_BACKEND_VULKAN: choice = BackendChoice::Vulkan; break;
        case MB_BACKEND_CUDA: choice = BackendChoice::Cuda; break;
        case MB_BACKEND_AUTO: choice = BackendChoice::Auto; break;
        default: throw std::invalid_argument("unknown backend");
    }
    std::string error;
    std::unique_ptr<RenderBackend> created = create_backend(choice, error, device_index);
    if (!created) {
        if (requested == MB_BACKEND_AUTO) {
            return;
        }
        throw GpuUnavailableError(error);
    }
    if (impl.precision() == Mandelbrot::Precision::Float64) {
        if (!created->supports_fp64()) {
            if (requested == MB_BACKEND_AUTO) {
                return;
            }
            throw GpuUnavailableError("the selected GPU does not support float64");
        }
        if (requested == MB_BACKEND_AUTO) {
            const double ratio = created->measure_fp64_ratio();
            if (ratio <= 0.0 || ratio < 1.0 / 8.0) {
                return;
            }
        }
    }
    holder = std::move(created);
    impl.set_backend(holder.get());
}

} // namespace

extern "C" {

const char* mb_video_last_error(void) {
    return last_error.c_str();
}

mb_status mb_write_video(const mb_video_params* params, const char* path) {
    if (!require_params(params)) {
        return MB_INVALID_ARGUMENT;
    }
    if (path == nullptr || path[0] == '\0') {
        last_error = "path must not be null or empty";
        return MB_INVALID_ARGUMENT;
    }
    if (!std::isfinite(params->fps) || params->fps <= 0.0) {
        last_error = "fps must be finite and positive";
        return MB_INVALID_ARGUMENT;
    }
    if (!std::isfinite(params->duration_seconds) || params->duration_seconds <= 0.0) {
        last_error = "duration_seconds must be finite and positive";
        return MB_INVALID_ARGUMENT;
    }
    const double total_frames = params->fps * params->duration_seconds;
    if (total_frames < 1.0) {
        last_error = "fps * duration must be at least 1 frame";
        return MB_INVALID_ARGUMENT;
    }
    const std::string codec = (params->codec != nullptr && params->codec[0] != '\0') ? params->codec : "mp4v";
    if (!mandelbrot::video_codec_known(codec)) {
        last_error = "unknown codec: " + codec;
        return MB_INVALID_ARGUMENT;
    }
    // The view fields are optional: only read them when the caller's
    // struct_size covers them, otherwise keep the default animation. A
    // start_zoom <= 0 selects the default start zoom (so a zero-initialized
    // struct works), and end_zoom <= 0 keeps the default depth factor.
    mandelbrot::ZoomAnimation animation;
    if (params->struct_size >= view_params_size) {
        if (!std::isfinite(params->center_x) || !std::isfinite(params->center_y) ||
            !std::isfinite(params->start_zoom) || !std::isfinite(params->end_zoom)) {
            last_error = "center and zoom values must be finite";
            return MB_INVALID_ARGUMENT;
        }
        animation.center_x = params->center_x;
        animation.center_y = params->center_y;
        if (params->start_zoom > 0.0) {
            animation.start_zoom = params->start_zoom;
        }
        animation.end_zoom = params->end_zoom;
    }
    const bool has_precision = params->struct_size >= precision_params_size;
    if (has_precision && params->precision != MB_FLOAT64 && params->precision != MB_FLOAT32) {
        last_error = "unknown precision";
        return MB_INVALID_ARGUMENT;
    }
    const bool has_backend = params->struct_size >= backend_params_size;
    const bool has_device = params->struct_size >= device_params_size;
    if (has_device && params->device < -1) {
        last_error = "device must be -1 or a non-negative index";
        return MB_INVALID_ARGUMENT;
    }
    const bool has_easing = params->struct_size >= easing_params_size;
    if (has_easing) {
        const int easing = static_cast<int>(params->easing);
        if (easing == MB_EASING_LINEAR) {
            animation.easing = mandelbrot::ZoomEasing::Linear;
        } else if (easing == MB_EASING_SMOOTHSTEP) {
            animation.easing = mandelbrot::ZoomEasing::Smoothstep;
        } else {
            last_error = "unknown easing";
            return MB_INVALID_ARGUMENT;
        }
    }
    const bool has_palette = params->struct_size >= color_palette_params_size;
    const bool has_stops = params->struct_size >= color_stops_params_size;
    const bool has_cycle = params->struct_size >= palette_cycle_params_size;
    const bool has_smooth = params->struct_size >= smooth_color_params_size;
    const bool has_interior = params->struct_size >= interior_color_params_size;
    mandelbrot::ColorSettings color;
    if (has_palette || has_stops || has_cycle || has_smooth || has_interior) {
        try {
            mandelbrot::apply_c_color_overrides(
                color, has_palette ? params->palette : nullptr, has_palette,
                has_stops ? params->palette_stops : nullptr, has_stops,
                has_cycle ? params->palette_cycle : 0, has_cycle,
                has_smooth ? params->smooth_color : 0, has_smooth,
                has_interior ? params->interior_color : 0u, has_interior);
        } catch (const std::invalid_argument& error) {
            last_error = error.what();
            return MB_INVALID_ARGUMENT;
        }
    }
    return guard([&] {
        std::unique_ptr<RenderBackend> backend;
        Mandelbrot impl(params->width, params->height, params->max_iterations, params->threads);
        impl.set_color_settings(color);
        if (params->kernel != nullptr && !impl.set_kernel(params->kernel)) {
            throw std::invalid_argument(std::string("unknown or unsupported kernel: ") + params->kernel);
        }
        if (has_precision) {
            impl.set_precision(params->precision == MB_FLOAT32
                                   ? Mandelbrot::Precision::Float32
                                   : Mandelbrot::Precision::Float64);
        }
        if (has_backend) {
            apply_video_backend(impl, params->backend, has_device ? params->device : -1, backend);
        }
        switch (params->pixel_order) {
            case MB_BGR:
                impl.set_pixel_order(Mandelbrot::PixelOrder::Bgr);
                break;
            case MB_RGB:
                impl.set_pixel_order(Mandelbrot::PixelOrder::Rgb);
                break;
            default:
                throw std::invalid_argument("unknown pixel order");
        }
        cv::VideoWriter writer(path,
                               mandelbrot::video_codec_fourcc(codec),
                               params->fps,
                               cv::Size(params->width, params->height));
        if (!writer.isOpened()) {
            throw VideoWriterError("could not open the output video file (codec: " + codec + ")");
        }
        if (params->quality >= 0) {
            // Backend dependent; a codec that ignores the property is not an error.
            static_cast<void>(writer.set(cv::VIDEOWRITER_PROP_QUALITY, static_cast<double>(params->quality)));
        }
        mandelbrot::FrameReusePolicy reuse_policy =
            mandelbrot::frame_reuse_policy_from_environment();
        const Mandelbrot::FrameReuseOptions reuse_options{
            .enabled = reuse_policy.enabled,
            .min_fraction = reuse_policy.min_fraction,
        };
        cv::Mat storages[2] = {
            cv::Mat(params->height, impl.storage_width(), CV_8UC3),
            cv::Mat(params->height, impl.storage_width(), CV_8UC3),
        };
        cv::Mat views[2] = {
            storages[0](cv::Rect(0, 0, params->width, params->height)),
            storages[1](cv::Rect(0, 0, params->width, params->height)),
        };
        int previous_slot = -1;
        for (int frame = 0; frame < total_frames; ++frame) {
            impl.setView(mandelbrot::animation_zoom(frame, total_frames, animation),
                         animation.center_x,
                         animation.center_y);
            const int slot = frame & 1;
            Mandelbrot::FrameReuseStats reuse_stats;
            if (previous_slot >= 0 && reuse_options.enabled) {
                impl.generate_frame_reusing(
                    {.bgr = storages[slot].data, .bgr_stride = storages[slot].step},
                    {.bgr = storages[previous_slot].data,
                     .bgr_stride = storages[previous_slot].step},
                    &reuse_stats, reuse_options);
            } else {
                impl.generate_frame(
                    {.bgr = storages[slot].data, .bgr_stride = storages[slot].step});
            }
            previous_slot = slot;
            writer.write(views[slot]);
        }
        writer.release();
    });
}

} // extern "C"
