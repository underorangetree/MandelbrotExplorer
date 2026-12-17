#ifndef MANDELBROT_EXPLORER_BUILD
#define MANDELBROT_EXPLORER_BUILD
#endif
#include "mandelbrot_explorer/mandelbrot_explorer.h"
#include <cmath>
#include <cstddef>
#include <exception>
#include <fstream>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include "BackendSelection.h"
#include "ColorC.h"
#include "Mandelbrot.h"

#ifndef MANDELBROT_EXPLORER_VERSION
#define MANDELBROT_EXPLORER_VERSION "unknown"
#endif

struct mb_context {
    Mandelbrot impl;
    std::unique_ptr<RenderBackend> backend;
    mb_backend requested_backend = MB_BACKEND_CPU;
    mb_backend active_backend = MB_BACKEND_CPU;
    int requested_device = -1;
    int active_device = -1;
    bool backend_failed = false;
    std::string backend_error;
    mutable std::string palette_stops_cache;
    mb_context(int width, int height, int max_iterations, int threads)
        : impl(width, height, max_iterations, threads) {
    }
};

namespace {

thread_local std::string last_error;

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

auto require_context(const mb_context* ctx) -> bool {
    if (ctx == nullptr) {
        last_error = "context must not be null";
        return false;
    }
    return true;
}

template <typename Render>
auto render_and_report(mb_context* ctx, Render&& render) -> mb_status {
    ctx->impl.reset_cancel();
    const mb_status status = guard([&] { render(ctx->impl); });
    if (ctx->impl.backend_failed()) {
        ctx->active_backend = MB_BACKEND_CPU;
        ctx->backend_failed = true;
        ctx->backend_error = ctx->impl.backend_error();
    }
    if (status != MB_OK) {
        return status;
    }
    return ctx->impl.is_cancelled() ? MB_CANCELLED : MB_OK;
}

void put_u16(std::uint8_t* out, std::uint32_t value) {
    out[0] = static_cast<std::uint8_t>(value & 0xFF);
    out[1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
}

void put_u32(std::uint8_t* out, std::uint32_t value) {
    put_u16(out, value);
    put_u16(out + 2, value >> 16);
}

// Copies `width` pixels of a row from `source` (stride in bytes) into `target`
// with optional red/blue swap (used to convert between BGR and RGB).
void copy_row(const std::uint8_t* source, std::uint8_t* target, int width, bool swap_red_blue) {
    for (int x = 0; x < width; ++x) {
        target[x * 3 + 0] = swap_red_blue ? source[x * 3 + 2] : source[x * 3 + 0];
        target[x * 3 + 1] = source[x * 3 + 1];
        target[x * 3 + 2] = swap_red_blue ? source[x * 3 + 0] : source[x * 3 + 2];
    }
}

auto write_pnm(const std::uint8_t* pixels, int width, int height, std::size_t stride,
               bool swap_red_blue, const char* path) -> bool {
    std::ofstream file(path, std::ios::binary);
    if (!file) {
        return false;
    }
    file << "P6\n" << width << ' ' << height << "\n255\n";
    std::vector<std::uint8_t> row(static_cast<std::size_t>(width) * 3);
    for (int y = 0; y < height; ++y) {
        copy_row(pixels + static_cast<std::size_t>(y) * stride, row.data(), width, swap_red_blue);
        file.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
    }
    return static_cast<bool>(file);
}

auto write_bmp(const std::uint8_t* pixels, int width, int height, std::size_t stride,
               bool swap_red_blue, const char* path) -> bool {
    const int row_size = ((width * 3 + 3) / 4) * 4; // rows are padded to 4 bytes
    const std::uint32_t image_size = static_cast<std::uint32_t>(row_size) * static_cast<std::uint32_t>(height);
    std::uint8_t header[54] = {};
    header[0] = 'B';
    header[1] = 'M';
    put_u32(header + 2, 54 + image_size);
    put_u32(header + 10, 54);
    put_u32(header + 14, 40);
    put_u32(header + 18, static_cast<std::uint32_t>(width));
    put_u32(header + 22, static_cast<std::uint32_t>(height)); // positive: bottom-up
    put_u16(header + 26, 1);
    put_u16(header + 28, 24);
    put_u32(header + 34, image_size);
    put_u32(header + 38, 2835); // 72 dpi
    put_u32(header + 42, 2835);

    std::ofstream file(path, std::ios::binary);
    if (!file) {
        return false;
    }
    file.write(reinterpret_cast<const char*>(header), sizeof(header));
    std::vector<std::uint8_t> row(static_cast<std::size_t>(row_size), 0);
    for (int y = height - 1; y >= 0; --y) {
        copy_row(pixels + static_cast<std::size_t>(y) * stride, row.data(), width, swap_red_blue);
        file.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
    }
    return static_cast<bool>(file);
}

auto backend_choice_from_mb(mb_backend backend, BackendChoice& choice) -> bool {
    switch (backend) {
        case MB_BACKEND_CPU: choice = BackendChoice::Cpu; return true;
        case MB_BACKEND_GPU: choice = BackendChoice::Gpu; return true;
        case MB_BACKEND_VULKAN: choice = BackendChoice::Vulkan; return true;
        case MB_BACKEND_CUDA: choice = BackendChoice::Cuda; return true;
        case MB_BACKEND_AUTO: choice = BackendChoice::Auto; return true;
        default: return false;
    }
}

auto mb_backend_from_name(std::string_view name) -> mb_backend {
    if (name == "cuda") {
        return MB_BACKEND_CUDA;
    }
    if (name == "vulkan") {
        return MB_BACKEND_VULKAN;
    }
    return MB_BACKEND_CPU;
}

void clear_context_backend(mb_context& ctx) {
    ctx.impl.set_backend(nullptr);
    ctx.backend.reset();
    ctx.active_backend = MB_BACKEND_CPU;
    ctx.active_device = -1;
    ctx.backend_failed = false;
    ctx.backend_error.clear();
}

// Applies the backend policy to a context. AUTO falls back to CPU when no GPU
// is usable or when GPU float64 would be much slower than FP32.
auto set_context_backend(mb_context& ctx, mb_backend requested) -> mb_status {
    if (requested == MB_BACKEND_CPU) {
        clear_context_backend(ctx);
        ctx.requested_backend = MB_BACKEND_CPU;
        return MB_OK;
    }
    BackendChoice choice;
    if (!backend_choice_from_mb(requested, choice)) {
        last_error = "unknown backend";
        return MB_INVALID_ARGUMENT;
    }
    std::string error;
    std::unique_ptr<RenderBackend> created = create_backend(choice, error, ctx.requested_device);
    if (!created) {
        if (requested == MB_BACKEND_AUTO) {
            clear_context_backend(ctx);
            ctx.requested_backend = MB_BACKEND_AUTO;
            return MB_OK;
        }
        last_error = error;
        return MB_GPU_UNAVAILABLE;
    }
    if (ctx.impl.precision() == Mandelbrot::Precision::Float64) {
        if (!created->supports_fp64()) {
            if (requested == MB_BACKEND_AUTO) {
                clear_context_backend(ctx);
                ctx.requested_backend = MB_BACKEND_AUTO;
                return MB_OK;
            }
            last_error = "the selected GPU does not support float64";
            return MB_GPU_UNAVAILABLE;
        }
        if (requested == MB_BACKEND_AUTO) {
            const double ratio = created->measure_fp64_ratio();
            if (ratio <= 0.0 || ratio < 1.0 / 8.0) {
                clear_context_backend(ctx);
                ctx.requested_backend = MB_BACKEND_AUTO;
                return MB_OK;
            }
        }
    }
    ctx.impl.set_backend(created.get());
    ctx.active_backend = mb_backend_from_name(created->name());
    ctx.active_device = created->device_index();
    ctx.backend = std::move(created);
    ctx.requested_backend = requested;
    ctx.backend_failed = false;
    ctx.backend_error.clear();
    return MB_OK;
}

// One-shot equivalent: AUTO silently falls back to CPU; explicit GPU failures
// are reported as GpuUnavailableError (mapped to MB_GPU_UNAVAILABLE).
void set_render_backend(Mandelbrot& impl, mb_backend requested, int device_index,
                        std::unique_ptr<RenderBackend>& backend) {
    backend.reset();
    impl.set_backend(nullptr);
    if (requested == MB_BACKEND_CPU) {
        return;
    }
    BackendChoice choice;
    if (!backend_choice_from_mb(requested, choice)) {
        throw std::invalid_argument("unknown backend");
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
    backend = std::move(created);
    impl.set_backend(backend.get());
}

void apply_params(Mandelbrot& impl, const mb_render_params* params,
                  std::unique_ptr<RenderBackend>& backend) {
    if (!std::isfinite(params->zoom) || params->zoom <= 0.0 ||
        !std::isfinite(params->center_x) || !std::isfinite(params->center_y)) {
        throw std::invalid_argument("zoom must be finite and positive, center must be finite");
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
    if (params->kernel != nullptr && !impl.set_kernel(params->kernel)) {
        throw std::invalid_argument(std::string("unknown or unsupported kernel: ") + params->kernel);
    }
    // The precision field was appended after the initial layout: only read it
    // when the caller's struct_size covers it.
    if (params->struct_size >= offsetof(mb_render_params, precision) + sizeof(params->precision)) {
        switch (params->precision) {
            case MB_FLOAT64:
                impl.set_precision(Mandelbrot::Precision::Float64);
                break;
            case MB_FLOAT32:
                impl.set_precision(Mandelbrot::Precision::Float32);
                break;
            default:
                throw std::invalid_argument("unknown precision");
        }
    }
    if (params->struct_size >= offsetof(mb_render_params, backend) + sizeof(params->backend)) {
        const bool has_device =
            params->struct_size >= offsetof(mb_render_params, device) + sizeof(params->device);
        if (has_device && params->device < -1) {
            throw std::invalid_argument("device must be -1 or a non-negative index");
        }
        set_render_backend(impl, params->backend, has_device ? params->device : -1, backend);
    }
    const bool has_palette =
        params->struct_size >= offsetof(mb_render_params, palette) + sizeof(params->palette);
    const bool has_stops =
        params->struct_size >=
        offsetof(mb_render_params, palette_stops) + sizeof(params->palette_stops);
    const bool has_cycle =
        params->struct_size >=
        offsetof(mb_render_params, palette_cycle) + sizeof(params->palette_cycle);
    const bool has_smooth =
        params->struct_size >=
        offsetof(mb_render_params, smooth_color) + sizeof(params->smooth_color);
    const bool has_interior =
        params->struct_size >=
        offsetof(mb_render_params, interior_color) + sizeof(params->interior_color);
    if (has_palette || has_stops || has_cycle || has_smooth || has_interior) {
        mandelbrot::ColorSettings color;
        mandelbrot::apply_c_color_overrides(
            color, has_palette ? params->palette : nullptr, has_palette,
            has_stops ? params->palette_stops : nullptr, has_stops,
            has_cycle ? params->palette_cycle : 0, has_cycle,
            has_smooth ? params->smooth_color : 0, has_smooth,
            has_interior ? params->interior_color : 0u, has_interior);
        impl.set_color_settings(color);
    }
    impl.setView(params->zoom, params->center_x, params->center_y);
}

// Old callers may pass the layout before the appended precision field, but it
// must cover the original fields. `reserved0` starts right after pixel_order;
// the 0.6.0 sizeof also includes that tail padding on 64-bit, which is fine.
constexpr std::size_t min_render_params_size = offsetof(mb_render_params, reserved0);

auto require_params(const mb_render_params* params) -> bool {
    if (params == nullptr) {
        last_error = "params must not be null";
        return false;
    }
    if (params->struct_size < min_render_params_size) {
        last_error = "mb_render_params.struct_size is too small";
        return false;
    }
    return true;
}

} // namespace

extern "C" {

const char* mb_version(void) {
    return MANDELBROT_EXPLORER_VERSION;
}

const char* mb_last_error(void) {
    return last_error.c_str();
}

mb_context* mb_create(int width, int height, int max_iterations, int threads) {
    mb_context* ctx = nullptr;
    const mb_status status = guard([&] { ctx = new mb_context(width, height, max_iterations, threads); });
    if (status != MB_OK) {
        return nullptr;
    }
    return ctx;
}

void mb_destroy(mb_context* ctx) {
    delete ctx;
}

int mb_width(const mb_context* ctx) {
    return ctx != nullptr ? ctx->impl.frame_width() : 0;
}

int mb_height(const mb_context* ctx) {
    return ctx != nullptr ? ctx->impl.frame_height() : 0;
}

int mb_storage_width(const mb_context* ctx) {
    return ctx != nullptr ? ctx->impl.storage_width() : 0;
}

int mb_thread_count(const mb_context* ctx) {
    return ctx != nullptr ? ctx->impl.thread_count() : 0;
}

const char* mb_kernel_name(const mb_context* ctx) {
    return ctx != nullptr ? ctx->impl.kernel_name() : nullptr;
}

mb_status mb_set_view(mb_context* ctx, double zoom, double center_x, double center_y) {
    if (!require_context(ctx)) {
        return MB_INVALID_ARGUMENT;
    }
    if (!std::isfinite(zoom) || zoom <= 0.0 || !std::isfinite(center_x) || !std::isfinite(center_y)) {
        last_error = "zoom must be finite and positive, center must be finite";
        return MB_INVALID_ARGUMENT;
    }
    ctx->impl.setView(zoom, center_x, center_y);
    return MB_OK;
}

mb_status mb_set_kernel(mb_context* ctx, const char* name) {
    if (!require_context(ctx)) {
        return MB_INVALID_ARGUMENT;
    }
    if (name == nullptr) {
        last_error = "kernel name must not be null";
        return MB_INVALID_ARGUMENT;
    }
    if (!ctx->impl.set_kernel(name)) {
        last_error = std::string("unknown or unsupported kernel: ") + name;
        return MB_INVALID_ARGUMENT;
    }
    return MB_OK;
}

mb_status mb_set_precision(mb_context* ctx, mb_precision precision) {
    if (!require_context(ctx)) {
        return MB_INVALID_ARGUMENT;
    }
    switch (precision) {
        case MB_FLOAT64:
            if (ctx->backend != nullptr) {
                if (!ctx->backend->supports_fp64()) {
                    if (ctx->requested_backend == MB_BACKEND_AUTO) {
                        clear_context_backend(*ctx);
                    } else {
                        last_error = "the active GPU does not support float64";
                        return MB_GPU_UNAVAILABLE;
                    }
                } else if (ctx->requested_backend == MB_BACKEND_AUTO) {
                    const double ratio = ctx->backend->measure_fp64_ratio();
                    if (ratio <= 0.0 || ratio < 1.0 / 8.0) {
                        clear_context_backend(*ctx);
                    }
                }
            }
            ctx->impl.set_precision(Mandelbrot::Precision::Float64);
            return MB_OK;
        case MB_FLOAT32:
            ctx->impl.set_precision(Mandelbrot::Precision::Float32);
            return MB_OK;
        default:
            last_error = "unknown precision";
            return MB_INVALID_ARGUMENT;
    }
}

int mb_get_precision(const mb_context* ctx) {
    if (ctx == nullptr) {
        return -1;
    }
    return ctx->impl.precision() == Mandelbrot::Precision::Float32 ? MB_FLOAT32 : MB_FLOAT64;
}

mb_status mb_set_backend(mb_context* ctx, mb_backend backend) {
    if (!require_context(ctx)) {
        return MB_INVALID_ARGUMENT;
    }
    return set_context_backend(*ctx, backend);
}

int mb_get_backend(const mb_context* ctx) {
    if (ctx == nullptr) {
        return -1;
    }
    return ctx->active_backend;
}

const char* mb_backend_name(const mb_context* ctx) {
    if (ctx == nullptr) {
        return nullptr;
    }
    switch (ctx->active_backend) {
        case MB_BACKEND_VULKAN: return "vulkan";
        case MB_BACKEND_CUDA: return "cuda";
        case MB_BACKEND_CPU:
        default: return "cpu";
    }
}

int mb_backend_failed(const mb_context* ctx) {
    return ctx != nullptr && ctx->backend_failed ? 1 : 0;
}

const char* mb_backend_error(const mb_context* ctx) {
    if (ctx == nullptr || !ctx->backend_failed) {
        return nullptr;
    }
    return ctx->backend_error.c_str();
}

mb_status mb_set_device(mb_context* ctx, int device_index) {
    if (!require_context(ctx)) {
        return MB_INVALID_ARGUMENT;
    }
    if (device_index < -1) {
        last_error = "device_index must be -1 or a non-negative index";
        return MB_INVALID_ARGUMENT;
    }
    if (ctx->requested_device == device_index) {
        return MB_OK;
    }
    const int previous = ctx->requested_device;
    ctx->requested_device = device_index;
    const mb_status status = set_context_backend(*ctx, ctx->requested_backend);
    if (status != MB_OK) {
        ctx->requested_device = previous;
        return status;
    }
    return MB_OK;
}

int mb_get_device(const mb_context* ctx) {
    if (ctx == nullptr) {
        return -1;
    }
    if (ctx->backend != nullptr && ctx->active_backend != MB_BACKEND_CPU && ctx->active_device >= 0) {
        return ctx->active_device;
    }
    return ctx->requested_device;
}

const char* mb_device_name(const mb_context* ctx) {
    return ctx != nullptr && !ctx->backend_failed && ctx->backend != nullptr
               ? ctx->backend->device_name()
               : nullptr;
}

int mb_supports_fp64(const mb_context* ctx) {
    if (ctx == nullptr) {
        return -1;
    }
    return (!ctx->backend_failed && ctx->backend != nullptr && !ctx->backend->supports_fp64()) ? 0 : 1;
}

double mb_fp64_ratio(const mb_context* ctx) {
    if (ctx == nullptr) {
        return 0.0;
    }
    return !ctx->backend_failed && ctx->backend != nullptr ? ctx->backend->measure_fp64_ratio() : 1.0;
}

double mb_float32_min_step_ulps(const mb_context* ctx) {
    if (ctx == nullptr) {
        return -1.0;
    }
    return ctx->impl.float32_min_step_ulps();
}

mb_status mb_set_pixel_order(mb_context* ctx, mb_pixel_order order) {
    if (!require_context(ctx)) {
        return MB_INVALID_ARGUMENT;
    }
    switch (order) {
        case MB_BGR:
            ctx->impl.set_pixel_order(Mandelbrot::PixelOrder::Bgr);
            return MB_OK;
        case MB_RGB:
            ctx->impl.set_pixel_order(Mandelbrot::PixelOrder::Rgb);
            return MB_OK;
        default:
            last_error = "unknown pixel order";
            return MB_INVALID_ARGUMENT;
    }
}

mb_status mb_set_palette(mb_context* ctx, const char* palette) {
    if (!require_context(ctx)) {
        return MB_INVALID_ARGUMENT;
    }
    if (palette == nullptr) {
        last_error = "palette must not be null";
        return MB_INVALID_ARGUMENT;
    }
    return guard([&] {
        mandelbrot::ColorSettings color = ctx->impl.color_settings();
        color.palette = palette;
        if (color.palette == "custom" && color.stops.empty()) {
            std::string parse_error;
            std::vector<mandelbrot::ColorStop> stops;
            if (!mandelbrot::parse_palette_stops(
                    "#000000@0,#1E3A8A@0.25,#F59E0B@0.75,#FFFFFF@1", stops,
                    parse_error)) {
                throw std::invalid_argument(parse_error);
            }
            color.stops = std::move(stops);
        }
        ctx->impl.set_color_settings(color);
    });
}

const char* mb_palette(const mb_context* ctx) {
    return ctx != nullptr ? ctx->impl.color_settings().palette.c_str() : nullptr;
}

mb_status mb_set_palette_stops(mb_context* ctx, const char* stops_text) {
    if (!require_context(ctx)) {
        return MB_INVALID_ARGUMENT;
    }
    if (stops_text == nullptr || stops_text[0] == '\0') {
        last_error = "palette stops must not be null or empty";
        return MB_INVALID_ARGUMENT;
    }
    return guard([&] {
        mandelbrot::ColorSettings color = ctx->impl.color_settings();
        std::string parse_error;
        if (!mandelbrot::parse_palette_stops(stops_text, color.stops, parse_error)) {
            throw std::invalid_argument(parse_error);
        }
        color.palette = "custom";
        ctx->impl.set_color_settings(color);
    });
}

const char* mb_palette_stops(const mb_context* ctx) {
    if (ctx == nullptr) {
        return nullptr;
    }
    ctx->palette_stops_cache =
        mandelbrot::format_palette_stops(ctx->impl.color_settings().stops);
    return ctx->palette_stops_cache.c_str();
}

mb_status mb_set_palette_cycle(mb_context* ctx, int cycle) {
    if (!require_context(ctx)) {
        return MB_INVALID_ARGUMENT;
    }
    if (cycle < 0 || cycle > mandelbrot::max_palette_cycle) {
        last_error = "palette_cycle is out of range";
        return MB_INVALID_ARGUMENT;
    }
    return guard([&] {
        mandelbrot::ColorSettings color = ctx->impl.color_settings();
        color.cycle = cycle;
        ctx->impl.set_color_settings(color);
    });
}

int mb_palette_cycle(const mb_context* ctx) {
    return ctx != nullptr ? ctx->impl.color_settings().cycle : -1;
}

mb_status mb_set_smooth_color(mb_context* ctx, int enabled) {
    if (!require_context(ctx)) {
        return MB_INVALID_ARGUMENT;
    }
    if (enabled != 0 && enabled != 1) {
        last_error = "smooth_color must be 0 or 1";
        return MB_INVALID_ARGUMENT;
    }
    return guard([&] {
        mandelbrot::ColorSettings color = ctx->impl.color_settings();
        color.smooth = enabled != 0;
        ctx->impl.set_color_settings(color);
    });
}

int mb_smooth_color(const mb_context* ctx) {
    return ctx != nullptr ? (ctx->impl.color_settings().smooth ? 1 : 0) : -1;
}

mb_status mb_set_interior_color(mb_context* ctx, uint32_t rgb) {
    if (!require_context(ctx)) {
        return MB_INVALID_ARGUMENT;
    }
    if ((rgb & 0xFF000000u) != 0u) {
        last_error = "interior_color must be 0xRRGGBB";
        return MB_INVALID_ARGUMENT;
    }
    return guard([&] {
        mandelbrot::ColorSettings color = ctx->impl.color_settings();
        color.interior_color = mandelbrot::interior_color_from_u32(rgb);
        ctx->impl.set_color_settings(color);
    });
}

uint32_t mb_interior_color(const mb_context* ctx) {
    return ctx != nullptr
               ? mandelbrot::interior_color_to_u32(ctx->impl.color_settings().interior_color)
               : 0u;
}

mb_status mb_render(mb_context* ctx) {
    if (!require_context(ctx)) {
        return MB_INVALID_ARGUMENT;
    }
    return render_and_report(ctx, [](Mandelbrot& impl) { static_cast<void>(impl.generate()); });
}

const unsigned char* mb_frame_data(const mb_context* ctx) {
    return ctx != nullptr ? ctx->impl.frame_data() : nullptr;
}

mb_status mb_render_into(mb_context* ctx, unsigned char* bgr, size_t stride) {
    if (!require_context(ctx)) {
        return MB_INVALID_ARGUMENT;
    }
    if (bgr == nullptr) {
        last_error = "frame buffer must not be null";
        return MB_INVALID_ARGUMENT;
    }
    return render_and_report(ctx, [bgr, stride](Mandelbrot& impl) { impl.generate_into(bgr, stride); });
}

mb_status mb_render_outputs(mb_context* ctx, unsigned char* bgr, size_t bgr_stride,
                            int32_t* iterations, size_t iterations_stride) {
    if (!require_context(ctx)) {
        return MB_INVALID_ARGUMENT;
    }
    return render_and_report(ctx, [=](Mandelbrot& impl) {
        impl.generate_frame({.bgr=bgr,
                             .bgr_stride=bgr_stride,
                             .iterations=iterations,
                             .iterations_stride=iterations_stride});
    });
}

mb_status mb_write_image(mb_context* ctx, const char* path, mb_image_format format) {
    if (!require_context(ctx)) {
        return MB_INVALID_ARGUMENT;
    }
    if (path == nullptr) {
        last_error = "path must not be null";
        return MB_INVALID_ARGUMENT;
    }
    const mb_status status = mb_render(ctx);
    if (status != MB_OK) {
        return status;
    }
    const bool bgr_order = ctx->impl.pixel_order() == Mandelbrot::PixelOrder::Bgr;
    const std::uint8_t* const pixels = ctx->impl.frame_data();
    const int width = ctx->impl.frame_width();
    const int height = ctx->impl.frame_height();
    const std::size_t stride = static_cast<std::size_t>(ctx->impl.storage_width()) * 3;
    bool ok = false;
    switch (format) {
        case MB_IMAGE_BMP:
            ok = write_bmp(pixels, width, height, stride, !bgr_order, path); // BMP stores BGR
            break;
        case MB_IMAGE_PNM:
            ok = write_pnm(pixels, width, height, stride, bgr_order, path); // PNM stores RGB
            break;
        default:
            last_error = "unknown image format";
            return MB_INVALID_ARGUMENT;
    }
    if (!ok) {
        last_error = std::string("could not write image: ") + path;
        return MB_INTERNAL_ERROR;
    }
    return MB_OK;
}

void mb_cancel(mb_context* ctx) {
    if (ctx != nullptr) {
        ctx->impl.request_cancel();
    }
}

mb_status mb_render_frame(const mb_render_params* params, unsigned char* bgr, size_t bgr_stride,
                          int32_t* iterations, size_t iterations_stride) {
    if (!require_params(params)) {
        return MB_INVALID_ARGUMENT;
    }
    return guard([&] {
        std::unique_ptr<RenderBackend> backend;
        Mandelbrot impl(params->width, params->height, params->max_iterations, params->threads);
        apply_params(impl, params, backend);
        const Mandelbrot::FrameTargets targets{
            .bgr=bgr,
            .bgr_stride=bgr_stride,
            .iterations=iterations,
            .iterations_stride=iterations_stride
        };
        impl.generate_frame(targets);
    });
}

mb_status mb_render_image(const mb_render_params* params, const char* path, mb_image_format format) {
    if (!require_params(params)) {
        return MB_INVALID_ARGUMENT;
    }
    if (path == nullptr) {
        last_error = "path must not be null";
        return MB_INVALID_ARGUMENT;
    }
    mb_context* ctx = nullptr;
    const mb_status status = guard([&] {
        ctx = new mb_context(params->width, params->height, params->max_iterations, params->threads);
        apply_params(ctx->impl, params, ctx->backend);
    });
    if (status != MB_OK) {
        delete ctx; // null-safe
        return status;
    }
    const mb_status image_status = mb_write_image(ctx, path, format);
    delete ctx;
    return image_status;
}

} // extern "C"
