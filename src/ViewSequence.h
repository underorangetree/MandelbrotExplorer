#pragma once
#include <algorithm>
#include <cmath>
#include <string_view>

// The zoom animation shared by the application, the benchmark and the video
// API: an easing curve over an exponential zoom between a start and an end
// zoom around a fixed center. The default smoothstep matches cubic-bezier(0.33,
// 0, 0.67, 1); linear uses a constant per-frame zoom ratio. Keep this the single
// source of truth so the exported videos cannot drift apart.
namespace mandelbrot {

inline constexpr double animation_center_x = -0.743643887037158704752191506114774;
inline constexpr double animation_center_y = 0.131825904205311970493132056385139;
// The same center as a decimal string: double literals only keep ~16 digits,
// which is not enough for the high-precision reference orbit at deep zooms.
inline constexpr const char* animation_center_x_text = "-0.743643887037158704752191506114774";
inline constexpr const char* animation_center_y_text = "0.131825904205311970493132056385139";
inline constexpr double animation_start_zoom = 0.8;
inline constexpr double animation_rate = 1.05;
inline constexpr double animation_exponent = 280.0;

inline auto smoothstep(double low, double high, double t, double t0) -> double {
    const double x = t / t0;
    const double weight = x * x * (3.0 - (2.0 * x));
    return low + ((high - low) * weight);
}

enum class ZoomEasing {
    Smoothstep,
    Linear,
};

inline auto zoom_easing_name(ZoomEasing easing) -> const char* {
    return easing == ZoomEasing::Linear ? "linear" : "smoothstep";
}

inline auto zoom_easing_from_name(std::string_view name, ZoomEasing& easing) -> bool {
    if (name == "smoothstep") {
        easing = ZoomEasing::Smoothstep;
        return true;
    }
    if (name == "linear") {
        easing = ZoomEasing::Linear;
        return true;
    }
    return false;
}

// One zoom animation. end_zoom <= 0 keeps the historical depth factor
// (start_zoom * rate^exponent), so the defaults reproduce the original
// animation; start_zoom == end_zoom yields a static view.
struct ZoomAnimation {
    double center_x = animation_center_x;
    double center_y = animation_center_y;
    double start_zoom = animation_start_zoom;
    double end_zoom = 0.0;
    ZoomEasing easing = ZoomEasing::Smoothstep;
};

inline auto default_end_zoom(double start_zoom) -> double {
    return start_zoom * std::pow(animation_rate, animation_exponent);
}

// Zoom of frame `frame` (0-based) in a sequence of `frame_count` frames. The
// per-frame ratio (the base of the exponential) is derived from the frame
// count, so the last frame reaches exactly end_zoom; a single-frame sequence
// stays at start_zoom. frame_count must be at least 1.
inline auto animation_zoom(double frame, double frame_count, const ZoomAnimation& animation = {}) -> double {
    const double start_zoom = animation.start_zoom;
    if (frame <= 0.0 || frame_count <= 1.0) {
        return start_zoom;
    }
    const double end_zoom = animation.end_zoom > 0.0 ? animation.end_zoom : default_end_zoom(start_zoom);
    const double progress = std::min(frame / (frame_count - 1.0), 1.0);
    const double eased = animation.easing == ZoomEasing::Linear
                             ? progress
                             : smoothstep(0.0, 1.0, progress, 1.0);
    // Preserve the historical expression for ordinary zooms (it is exact for
    // start_zoom == end_zoom and matches the documented cache/Bezier curve).
    // Fall back to log-space interpolation only when the direct ratio would
    // overflow/underflow for very deep zooms (up to 1e300).
    const double ratio = end_zoom / start_zoom;
    if (std::isfinite(ratio) && ratio > 0.0) {
        const double factor = std::pow(ratio, eased);
        const double result = start_zoom * factor;
        if (std::isfinite(result) && result > 0.0) {
            return result;
        }
    }
    return std::exp(std::log(start_zoom) + ((std::log(end_zoom) - std::log(start_zoom)) * eased));
}

} // namespace mandelbrot
