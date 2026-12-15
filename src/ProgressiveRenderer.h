#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>
#include "BlaTable.h"
#include "Mandelbrot.h"
#include "ReferenceOrbit.h"
#include "RenderBackend.h"
#include "RenderSettings.h"

namespace mandelbrot_preview {

// One view to render. `center_*_text` holds the full-precision decimal center
// used by the optional MPFR reference orbit; `center_x/y` are the double
// values used by direct kernels. `interactive` skips high-precision orbit
// building so panning/zooming stays responsive; `orbit_max_zoom` is the
// deepest zoom the cached orbit must cover (for example the end of an
// animation), so playback does not rebuild the orbit every frame.
struct PreviewView {
    double zoom = 1.0;
    double center_x = 0.0;
    double center_y = 0.0;
    std::string center_x_text;
    std::string center_y_text;
    double orbit_max_zoom = 1.0;
    bool interactive = false;
};

struct PreviewFrame {
    int width = 0;
    int height = 0;
    int stage_index = 0;
    int stage_count = 1;
    bool final = false;
    std::vector<std::uint8_t> rgb;
    std::uint64_t revision = 0;
    double render_ms = 0.0;
    bool used_gpu = false;
    bool used_perturbation = false;
    bool precision_limited = false;
    bool incremental = false;
    std::uint64_t rendered_pixels = 0;
    double zoom = 1.0;
    double center_x = 0.0;
    double center_y = 0.0;
    std::string center_x_text;
    std::string center_y_text;
    std::string backend_name;
    std::string device_name;
    std::string status;
};

struct PreviewStats {
    std::uint64_t revision = 0;
    std::uint64_t frames_dropped = 0;
    int stage_index = 0;
    int stage_count = 1;
    double last_render_ms = 0.0;
    double draft_render_ms = 0.0;
    bool final_frame = false;
    bool used_gpu = false;
    bool used_perturbation = false;
    bool precision_limited = false;
    std::string backend_name = "cpu";
    std::string device_name;
    std::string status;
};

// Direct-path accuracy diagnostics for a view. The coordinate spacing is
// measured against the actual double/float ULP at the local coordinate
// magnitude (same rule as Mandelbrot::float32_min_step_ulps), so center
// magnitude and resolution are accounted for.
struct ViewPrecisionInfo {
    double float64_min_step_ulps = 0.0;
    double float32_min_step_ulps = 0.0;
    bool float32_limited = false;
    bool double_single_limited = false;
    bool needs_perturbation = false; // selected precision wants the HP/deep path
    bool precision_limited = false;  // direct rendering at selected precision quantizes
};

// Double-single (~48-bit) has ~16-32 double ULPs of rounding error, so below
// this many double ULPs per pixel the direct float-float path starts losing
// visible detail and the preview settles on the CPU high-precision path.
inline constexpr double double_single_precision_threshold_ulps = 256.0;

auto compute_view_precision(const RenderSettings& settings, double zoom,
                            double center_x, double center_y) -> ViewPrecisionInfo;

// Background progressive renderer used by the preview window and tests.
// CPU views render at 1/4, 1/2 and full resolution, publishing each stage (a
// draft-only request stops after the 1/4 stage); GPU direct views render the
// full frame in one step. Only the latest revision is kept: a newer request
// cancels the active non-draft render (and skips cancellation between two
// drafts so continuous interaction cannot starve the worker), and stale frames
// are never published.
class ProgressiveRenderer {
public:
    ProgressiveRenderer();
    ~ProgressiveRenderer();
    ProgressiveRenderer(const ProgressiveRenderer&) = delete;
    auto operator=(const ProgressiveRenderer&) -> ProgressiveRenderer& = delete;

    // Queues a request, replacing any not-yet-started one. Returns its revision.
    auto set_request(const RenderSettings& settings, const PreviewView& view,
                     bool draft_only, bool animation_playing = false)
        -> std::uint64_t;
    void cancel_active();
    void reset_backend();
    void stop();

    [[nodiscard]] auto take_frame(PreviewFrame& out) -> bool;
    [[nodiscard]] auto wait_for_frame(PreviewFrame& out,
                                      std::chrono::milliseconds timeout) -> bool;
    [[nodiscard]] auto wait_for_final(std::uint64_t revision, PreviewFrame& out,
                                      std::chrono::milliseconds timeout) -> bool;
    [[nodiscard]] auto wait_idle(std::chrono::milliseconds timeout) -> bool;
    [[nodiscard]] auto busy() const -> bool;
    [[nodiscard]] auto stats() const -> PreviewStats;

private:
    struct Request {
        RenderSettings settings;
        PreviewView view;
        bool draft_only = false;
        bool animation_playing = false;
        std::uint64_t revision = 0;
    };

    struct StageCache {
        std::shared_ptr<Mandelbrot> mandelbrot;
        int width = 0;
        int height = 0;
        int max_iterations = 0;
        int threads = 0;
    };

    // Last complete full-resolution frame. It lets a pan-only request reuse
    // the old pixels (shifted) and render only newly exposed strips relative
    // to the cached reference-orbit anchor.
    struct CachedSurface {
        bool valid = false;
        int width = 0;
        int height = 0;
        double zoom = 1.0;
        double center_x = 0.0;
        double center_y = 0.0;
        std::string center_x_text;
        std::string center_y_text;
        int shift_x = 0; // cumulative content shift from the anchor view
        int shift_y = 0;
        RenderSettings settings;
        std::shared_ptr<Mandelbrot> anchor;
        std::vector<std::uint8_t> rgb;
        bool used_gpu = false;
        bool used_perturbation = false;
        bool precision_limited = false;
        std::string backend_name;
        std::string device_name;
        std::string status_base;
    };

    void worker_loop();
    void render_request(const Request& request);
    void render_pan_reuse(const Request& request, int shift_x, int shift_y,
                          int new_anchor_shift_x, int new_anchor_shift_y);
    void invalidate_cached_surface();
    auto try_pan_reuse(const Request& request) -> bool;
    auto ensure_backend(const RenderSettings& settings, std::string& status)
        -> RenderBackend*;
    void ensure_orbit(const Request& request);
    void prepare_mandelbrot(Mandelbrot& mandelbrot, const Request& request,
                            bool use_hp, RenderBackend* backend);
    void publish(PreviewFrame frame);
    [[nodiscard]] auto is_current_revision(std::uint64_t revision) const -> bool;

    mutable std::mutex request_mutex_;
    std::condition_variable request_cv_;
    bool stop_requested_ = false;
    bool has_pending_request_ = false;
    bool worker_busy_ = false;
    Request pending_request_;
    std::uint64_t next_revision_ = 0;
    std::uint64_t latest_revision_ = 0;

    std::mutex active_mutex_;
    std::shared_ptr<Mandelbrot> active_mandelbrot_;
    std::atomic<bool> active_draft_{false};

    mutable std::mutex frame_mutex_;
    std::condition_variable frame_cv_;
    std::optional<PreviewFrame> latest_frame_;
    PreviewStats stats_;
    std::thread worker_;

    std::atomic<bool> reset_backend_requested_{false};

    // Worker-thread-only cached state.
    std::unique_ptr<RenderBackend> backend_;
    std::string backend_key_;
    std::string backend_name_ = "cpu";
    std::string device_name_;
    std::string backend_status_;
    bool backend_disabled_ = false;
    bool perturbation_backend_disabled_ = false;

    std::shared_ptr<mandelbrot::ReferenceOrbitSet> orbit_set_;
    std::shared_ptr<mandelbrot::BlaTable> bla_table_;
    std::string orbit_key_;
    std::string orbit_status_;
    std::vector<StageCache> stages_;
    std::vector<std::uint8_t> render_buffer_;
    CachedSurface cached_;
};

} // namespace mandelbrot_preview
