#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <numeric>

namespace mandelbrot {

// Exact frame-to-frame reuse is possible when the zoom ratio between two
// consecutive frames is a small rational p/q: a new pixel offset that is a
// multiple of p lands exactly on an integer pixel offset of the previous
// frame (old offset = new offset * q / p). The coordinates are still compared
// bit for bit; the rational search only narrows down the candidates.
//
// Minimum fraction of frame pixels that must be reusable before the planner
// enables reuse. Benchmarks on the CPU direct path put the break-even near
// 2-4% once the frame has meaningful iteration work: 5x zoom (4%) and the
// partial matches of shallow 1.5x/3x (~4-5%) were positive at typical maxiter,
// 6x (2.78%) was neutral, and 8x (1.56%) was near neutral or slightly slower
// on cheap frames. 3% leaves margin above break-even and admits ratios with
// max(p, q) <= 5 (for example 2x, 1.5x, 3x, 4x, 5x, 1/2, 2/3, 3/4, 4/3) while
// rejecting 6x/8x unless the threshold is overridden. The fraction is measured
// from the actual bit-verified reusable pixels, so a rational ratio whose
// floating-point deltas do not align still falls back to a full render.
inline constexpr double default_frame_reuse_min_fraction = 0.03;

// Largest numerator or denominator considered by the rational ratio search.
inline constexpr int frame_reuse_max_ratio_term = 32;

struct FrameReusePolicy {
    bool enabled = true;
    double min_fraction = default_frame_reuse_min_fraction;
};

// Diagnostic overrides shared by the CLI, preview video export and C ABI
// video export. MB_FRAME_REUSE=0/off disables reuse; MB_FRAME_REUSE=1/on
// keeps reuse enabled (the threshold still applies unless overridden).
// MB_FRAME_REUSE_THRESHOLD in [0, 1] overrides the minimum reusable-pixel
// fraction (0 forces any verified rational match for benchmarking).
[[nodiscard]] inline auto frame_reuse_policy_from_environment() -> FrameReusePolicy {
    FrameReusePolicy policy;
    if (const char* value = std::getenv("MB_FRAME_REUSE")) {
        if (std::strcmp(value, "0") == 0 || std::strcmp(value, "off") == 0 ||
            std::strcmp(value, "false") == 0) {
            policy.enabled = false;
        } else if (std::strcmp(value, "1") == 0 || std::strcmp(value, "on") == 0 ||
                   std::strcmp(value, "true") == 0 ||
                   std::strcmp(value, "auto") == 0) {
            policy.enabled = true;
        }
    }
    if (const char* value = std::getenv("MB_FRAME_REUSE_THRESHOLD")) {
        char* end = nullptr;
        const double parsed = std::strtod(value, &end);
        if (end != value && *end == '\0' && std::isfinite(parsed) &&
            parsed >= 0.0 && parsed <= 1.0) {
            policy.min_fraction = parsed;
        }
    }
    return policy;
}

struct FrameReuseRatio {
    int numerator = 0;   // p: zoom_new / zoom_old = p / q
    int denominator = 0; // q
};

// Finds the simplest positive rational p/q (smallest max(p, q)) close to
// `ratio`, with p and q coprime and <= max_term. Relative tolerance is loose
// enough for pow()-derived animations; the pixel planner verifies every
// candidate coordinate bit for bit, so a false match cannot change output.
[[nodiscard]] inline auto find_frame_reuse_ratio(
    double ratio, FrameReuseRatio& result, int max_term = frame_reuse_max_ratio_term)
    -> bool {
    if (!std::isfinite(ratio) || ratio <= 0.0 || max_term < 1) {
        return false;
    }
    const double tolerance =
        1e-9 * std::max(1.0, std::fabs(ratio));
    int best_numerator = 0;
    int best_denominator = 0;
    int best_term = std::numeric_limits<int>::max();
    int best_sum = std::numeric_limits<int>::max();
    for (int numerator = 1; numerator <= max_term; ++numerator) {
        for (int denominator = 1; denominator <= max_term; ++denominator) {
            if (std::gcd(numerator, denominator) != 1) {
                continue;
            }
            const double candidate =
                static_cast<double>(numerator) / static_cast<double>(denominator);
            if (std::fabs(ratio - candidate) > tolerance) {
                continue;
            }
            const int term = std::max(numerator, denominator);
            const int sum = numerator + denominator;
            if (term < best_term || (term == best_term && sum < best_sum)) {
                best_term = term;
                best_sum = sum;
                best_numerator = numerator;
                best_denominator = denominator;
            }
        }
    }
    if (best_numerator == 0) {
        return false;
    }
    result.numerator = best_numerator;
    result.denominator = best_denominator;
    return true;
}

} // namespace mandelbrot
