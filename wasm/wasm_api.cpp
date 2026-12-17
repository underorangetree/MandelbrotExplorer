#include "Mandelbrot.h"
#include <emscripten/emscripten.h>
#include <cmath>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "ColorPalette.h"
#include "ViewSequence.h"

// Small C ABI consumed by the static web frontend through Emscripten. Keep
// this layer free of OpenCV/GUI/MPFR/GPU dependencies: the WASM module only
// renders CPU direct frames/tiles and shares ColorPalette/ViewSequence with
// the native application.
struct WasmContext {
    int width = 0;
    int height = 0;
    int max_iterations = 0;
    Mandelbrot mandelbrot;
    mandelbrot::ColorSettings pending_color;
    std::vector<std::uint8_t> region;
    int region_width = 0;
    int region_height = 0;
    std::string error;

    WasmContext(int w, int h, int maxit, int precision)
        : width(w),
          height(h),
          max_iterations(maxit),
          mandelbrot(w, h, maxit, 1) {
        mandelbrot.set_pixel_order(Mandelbrot::PixelOrder::Rgb);
        if (precision == 1) {
            mandelbrot.set_precision(Mandelbrot::Precision::Float32);
        }
        pending_color = mandelbrot.color_settings();
    }

    auto set_error(std::string message) -> void { error = std::move(message); }
};

namespace {

auto palette_name(int palette) -> const char* {
    switch (palette) {
        case 1: return "grayscale";
        case 2: return "classic";
        case 3: return "custom";
        default: return "blackbody";
    }
}

auto fail(WasmContext* ctx, const std::string& message) -> int {
    if (ctx != nullptr) {
        ctx->set_error(message);
    }
    return 1;
}

} // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE WasmContext* mbw_create(int width, int height, int max_iterations, int precision) {
    try {
        return new WasmContext(width, height, max_iterations, precision);
    } catch (...) {
        return nullptr;
    }
}

EMSCRIPTEN_KEEPALIVE void mbw_destroy(WasmContext* ctx) {
    delete ctx;
}

EMSCRIPTEN_KEEPALIVE const char* mbw_last_error(WasmContext* ctx) {
    return ctx != nullptr ? ctx->error.c_str() : "";
}

EMSCRIPTEN_KEEPALIVE int mbw_set_view(WasmContext* ctx, double zoom, double center_x, double center_y) {
    if (ctx == nullptr) {
        return 1;
    }
    ctx->error.clear();
    if (!std::isfinite(zoom) || zoom <= 0.0 || !std::isfinite(center_x) ||
        !std::isfinite(center_y)) {
        return fail(ctx, "invalid view");
    }
    try {
        ctx->mandelbrot.setView(zoom, center_x, center_y);
        return 0;
    } catch (const std::exception& error) {
        return fail(ctx, error.what());
    }
}

EMSCRIPTEN_KEEPALIVE void mbw_color_reset(WasmContext* ctx) {
    if (ctx == nullptr) {
        return;
    }
    ctx->pending_color = mandelbrot::ColorSettings{};
}

EMSCRIPTEN_KEEPALIVE void mbw_color_set_palette(WasmContext* ctx, int palette) {
    if (ctx != nullptr) {
        ctx->pending_color.palette = palette_name(palette);
    }
}

EMSCRIPTEN_KEEPALIVE void mbw_color_set_cycle(WasmContext* ctx, int cycle) {
    if (ctx != nullptr) {
        ctx->pending_color.cycle = cycle;
    }
}

EMSCRIPTEN_KEEPALIVE void mbw_color_set_smooth(WasmContext* ctx, int smooth) {
    if (ctx != nullptr) {
        ctx->pending_color.smooth = smooth != 0;
    }
}

EMSCRIPTEN_KEEPALIVE void mbw_color_set_interior(WasmContext* ctx, int red, int green, int blue) {
    if (ctx != nullptr) {
        ctx->pending_color.interior_color = {
            static_cast<std::uint8_t>(red & 0xFF),
            static_cast<std::uint8_t>(green & 0xFF),
            static_cast<std::uint8_t>(blue & 0xFF),
        };
    }
}

EMSCRIPTEN_KEEPALIVE int mbw_color_add_stop(WasmContext* ctx, int red, int green, int blue,
                                            double position) {
    if (ctx == nullptr) {
        return 1;
    }
    ctx->error.clear();
    if (ctx->pending_color.stops.size() >=
        static_cast<std::size_t>(mandelbrot::max_palette_stops)) {
        return fail(ctx, "too many palette stops");
    }
    ctx->pending_color.stops.push_back({
        {static_cast<std::uint8_t>(red & 0xFF),
         static_cast<std::uint8_t>(green & 0xFF),
         static_cast<std::uint8_t>(blue & 0xFF)},
        position,
    });
    return 0;
}

EMSCRIPTEN_KEEPALIVE int mbw_color_commit(WasmContext* ctx) {
    if (ctx == nullptr) {
        return 1;
    }
    ctx->error.clear();
    try {
        ctx->mandelbrot.set_color_settings(ctx->pending_color);
        return 0;
    } catch (const std::exception& error) {
        return fail(ctx, error.what());
    }
}

EMSCRIPTEN_KEEPALIVE int mbw_render_region(WasmContext* ctx, int x, int y, int width, int height) {
    if (ctx == nullptr) {
        return 1;
    }
    ctx->error.clear();
    if (width <= 0 || height <= 0 || x < 0 || y < 0 || x + width > ctx->width ||
        y + height > ctx->height) {
        return fail(ctx, "invalid render region");
    }
    try {
        ctx->region_width = width;
        ctx->region_height = height;
        ctx->region.resize(static_cast<std::size_t>(width) *
                           static_cast<std::size_t>(height) * 3);
        ctx->mandelbrot.generate_region({
            .x = x,
            .y = y,
            .width = width,
            .height = height,
            .bgr = ctx->region.data(),
            .bgr_stride = static_cast<std::size_t>(width) * 3,
        });
        return 0;
    } catch (const std::exception& error) {
        return fail(ctx, error.what());
    }
}

EMSCRIPTEN_KEEPALIVE const std::uint8_t* mbw_region_data(WasmContext* ctx) {
    return ctx != nullptr && !ctx->region.empty() ? ctx->region.data() : nullptr;
}

EMSCRIPTEN_KEEPALIVE double mbw_float64_min_step_ulps(WasmContext* ctx) {
    if (ctx == nullptr) {
        return 0.0;
    }
    return ctx->mandelbrot.float64_min_step_ulps();
}

EMSCRIPTEN_KEEPALIVE double mbw_float32_min_step_ulps(WasmContext* ctx) {
    if (ctx == nullptr) {
        return 0.0;
    }
    return ctx->mandelbrot.float32_min_step_ulps();
}

EMSCRIPTEN_KEEPALIVE double mbw_animation_zoom(double frame, double frame_count,
                                               double start_zoom, double end_zoom,
                                               int easing_linear) {
    mandelbrot::ZoomAnimation animation;
    animation.start_zoom = start_zoom;
    animation.end_zoom = end_zoom;
    animation.easing = easing_linear != 0 ? mandelbrot::ZoomEasing::Linear
                                          : mandelbrot::ZoomEasing::Smoothstep;
    return mandelbrot::animation_zoom(frame, frame_count, animation);
}

} // extern "C"

// Emscripten modularized runtime calls main() during module initialization.
int main() {
    return 0;
}
