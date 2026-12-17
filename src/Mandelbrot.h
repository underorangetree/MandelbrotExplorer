#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "ThreadPool.h"
#include "MandelbrotKernel.h"
#include "BlaTable.h"
#include "ColorPalette.h"
#include "FrameReuse.h"
#include "SeriesApproximation.h"
#include "ReferenceOrbit.h"
#include "RenderBackend.h"
class Mandelbrot {
public:
    // Work-splitting strategy. Tiled is the default; PerRow reproduces the old
    // one-task-per-row scheme and exists for benchmarking.
    enum class Schedule : std::uint8_t { Tiled, PerRow };
    // Arithmetic precision of the escape-time loop. Float64 is the default and
    // the only sensible choice for deep zooms; Float32 doubles the SIMD lane
    // count (often 1.3-2x throughput) but the float coordinates lose detail
    // once the view gets deeper than a few thousand times.
    enum class Precision : std::uint8_t { Float64, Float32, DoubleSingle };
    enum class Palette : std::uint8_t { BlackBody, Grayscale, Classic, Custom };
    // Channel order of the rendered color frames. Bgr matches OpenCV/FFmpeg,
    // Rgb matches numpy/PIL conventions.
    enum class PixelOrder : std::uint8_t { Bgr, Rgb };
    // Outputs of one render. At least one of bgr/iterations must be set; the
    // strides are in bytes and must cover one row (storage_width() pixels).
    struct FrameTargets {
        uint8_t* bgr = nullptr;
        std::size_t bgr_stride = 0;
        std::int32_t* iterations = nullptr;
        std::size_t iterations_stride = 0;
    };
    // Statistics for one generate_frame_reusing() call. `attempted` means the
    // previous frame was compatible enough to inspect; `rational` means the
    // zoom ratio matched a small p/q; `active` means the threshold and output
    // buffers allowed reuse for this render.
    struct FrameReuseStats {
        bool attempted = false;
        bool rational = false;
        bool threshold_met = false;
        bool active = false;
        int ratio_numerator = 0;
        int ratio_denominator = 0;
        std::int64_t reused_pixels = 0;
        std::int64_t total_pixels = 0;
        double reuse_fraction = 0.0;
    };
    // Source buffer rendered by the immediately preceding generate_frame()
    // call on this Mandelbrot object. The view/settings metadata is tracked
    // internally; only the caller-owned pixel buffers are passed here.
    struct FrameReuseSource {
        const uint8_t* bgr = nullptr;
        std::size_t bgr_stride = 0;
        const std::int32_t* iterations = nullptr;
        std::size_t iterations_stride = 0;
    };
    struct FrameReuseOptions {
        bool enabled = true;
        double min_fraction = mandelbrot::default_frame_reuse_min_fraction;
    };
    // A rectangular sub-region of the current view, in pixels relative to the
    // view center (may extend outside [0, width) for pan-strip rendering).
    // Colors only; used by the preview's incremental panning. The region is
    // rendered with the same view, reference orbit and color map as
    // generate_frame(), without recomputing pixels outside it.
    struct RegionTargets {
        int x = 0;
        int y = 0;
        int width = 0;
        int height = 0;
        uint8_t* bgr = nullptr;
        std::size_t bgr_stride = 0;
    };
private:
    template <typename T>
    struct AlignedDelete {
        void operator()(T* ptr) const noexcept {
            operator delete(ptr, std::align_val_t(32));
        }
    };
    enum class RenderPath : std::uint8_t {
        None,
        DirectCpu,
        DirectGpu,
        PerturbationCpu,
        PerturbationGpu,
    };
    struct LastRender {
        bool valid = false;
        RenderPath path = RenderPath::None;
        std::uint64_t generation = 0;
        double zoom = 0.0;
        double delta = 0.0;
        double offset_x = 0.0;
        double offset_y = 0.0;
        const uint8_t* bgr = nullptr;
        std::size_t bgr_stride = 0;
        const std::int32_t* iterations = nullptr;
        std::size_t iterations_stride = 0;
    };
    const int width;
    const int requested_width;
    const int height;
    const int max_iterations;
    double zoom = 1.0;
    double delta = 0.0;
    double offset_x = 0.0;
    double offset_y = 0.0;
    std::vector<std::array<uint8_t, 3>> color_map;
    std::unique_ptr<double, AlignedDelete<double>> r_data;
    std::unique_ptr<double, AlignedDelete<double>> i_data;
    std::unique_ptr<float, AlignedDelete<float>> r_data_f;
    std::unique_ptr<float, AlignedDelete<float>> i_data_f;
    ThreadPool thread_pool;
    std::vector<uint8_t> image; // height x width x 3, in pixel_order_
    std::vector<uint8_t> region_scratch_;
    uint8_t* color_output_ = nullptr;
    std::size_t color_step_ = 0;
    uint8_t* iteration_output_ = nullptr;
    std::size_t iteration_step_ = 0;
    std::atomic<bool> cancel_requested_{false};
    PixelOrder pixel_order_ = PixelOrder::Bgr;
    mandelbrot::ColorSettings color_settings_;
    Precision precision_ = Precision::Float64;
    RowKernel kernel_ = nullptr;
    RowKernelF kernel_f32_ = nullptr;
    PerturbationRowKernel perturbation_kernel_ = nullptr;
    const char* kernel_name_ = "unknown";
    const char* perturbation_kernel_name_ = "unknown";
    Schedule schedule_ = Schedule::Tiled;
    RenderBackend* backend_ = nullptr;
    bool backend_failed_ = false;
    bool perturbation_backend_failed_ = false;
    bool gpu_perturbation_enabled_ = false;
    bool gpu_perturbation_auto_ = false;
    std::string backend_error_;
    std::shared_ptr<const mandelbrot::ReferenceOrbit> reference_orbit_;
    std::shared_ptr<const mandelbrot::ReferenceOrbitSet> reference_orbit_set_;
    std::shared_ptr<const mandelbrot::BlaTable> bla_table_;
    std::shared_ptr<const mandelbrot::SeriesApproximation> series_approximation_;
    bool auto_series_approximation_ = false;
    double series_epsilon_ = 1e-8;
    int series_min_terms_ = 4;
    int series_max_terms_ = mandelbrot::max_series_terms;
    double auto_series_c_max_ = 0.0;
    bool auto_series_attempted_ = false;
    bool perturbation_enabled_ = false;
    LastRender last_render_;
    std::uint64_t render_generation_ = 0;
public:
    // _threads = 0 selects std::thread::hardware_concurrency() render threads.
    Mandelbrot(int _width = 1920, int _height = 1080, int _maxIterations = 2000, int _threads = 0);
    Mandelbrot(const Mandelbrot&) = delete;
    auto operator=(const Mandelbrot&) -> Mandelbrot& = delete;
    Mandelbrot(Mandelbrot&&) = delete;
    auto operator=(Mandelbrot&&) -> Mandelbrot& = delete;
    void setView(double new_zoom, double new_offset_x, double new_offset_y);
    void set_schedule(Schedule schedule) { schedule_ = schedule; }
    // Minimum spacing between adjacent float32 coordinates of the current view,
    // measured in ULPs at the local coordinate magnitude. 0 means adjacent
    // pixels map to the same float (the image becomes blocky); values below
    // about 2 indicate severe quantization. This uses the actual float32
    // coordinate arrays, so center magnitude and resolution are accounted for.
    [[nodiscard]] auto float32_min_step_ulps() const -> double;
    // Selects a non-CPU backend (for example the optional Vulkan backend) for
    // subsequent generate*() calls. A backend failing a frame falls back to the
    // CPU kernels and is disabled until set_backend() is called again. The
    // backend must outlive this object; pass nullptr to clear.
    void set_backend(RenderBackend* backend) {
        backend_ = backend;
        backend_failed_ = false;
        perturbation_backend_failed_ = false;
        backend_error_.clear();
        ++render_generation_;
    }
    [[nodiscard]] auto backend_failed() const -> bool { return backend_failed_; }
    [[nodiscard]] auto perturbation_backend_failed() const -> bool { return perturbation_backend_failed_; }
    void set_gpu_perturbation_enabled(bool enabled) {
        const bool next_auto = enabled ? false : gpu_perturbation_auto_;
        if (gpu_perturbation_enabled_ != enabled || gpu_perturbation_auto_ != next_auto) {
            ++render_generation_;
        }
        gpu_perturbation_enabled_ = enabled;
        if (enabled) {
            gpu_perturbation_auto_ = false;
        }
    }
    [[nodiscard]] auto gpu_perturbation_enabled() const -> bool { return gpu_perturbation_enabled_; }
    // Automatic GPU-vs-CPU BLA selection. Conservative cost model: requires
    // fast FP64 (>= 0.25 FP64/FP32) and a 4K/8K frame; slow consumer FP64 GPUs
    // stay on the CPU BLA kernels. Explicit set_gpu_perturbation_enabled(true)
    // always forces the backend.
    void set_gpu_perturbation_auto(bool enabled) {
        const bool next_enabled = enabled ? false : gpu_perturbation_enabled_;
        if (gpu_perturbation_auto_ != enabled || gpu_perturbation_enabled_ != next_enabled) {
            ++render_generation_;
        }
        gpu_perturbation_auto_ = enabled;
        if (enabled) {
            gpu_perturbation_enabled_ = false;
        }
    }
    [[nodiscard]] auto gpu_perturbation_auto() const -> bool { return gpu_perturbation_auto_; }
    [[nodiscard]] auto backend_error() const -> const char* { return backend_error_.c_str(); }
    // Selects the inner-loop arithmetic for subsequent renders. The default is
    // Float64; Float32 is faster but is not suitable for deep zooms.
    void set_precision(Precision precision) {
        if (precision_ != precision) {
            precision_ = precision;
            ++render_generation_;
        }
    }
    [[nodiscard]] auto precision() const -> Precision { return precision_; }
    // Rebuilds the color map with a complete color configuration (palette,
    // custom stops, smoothing and interior color). Throws invalid_argument on
    // invalid custom palette settings; affects subsequent renders.
    void set_color_settings(const mandelbrot::ColorSettings& color) {
        std::string error;
        if (!mandelbrot::validate_color_settings(color, error)) {
            throw std::invalid_argument(error);
        }
        if (mandelbrot::color_settings_equal(color_settings_, color)) {
            return;
        }
        color_settings_ = color;
        rebuild_color_map();
        ++render_generation_;
    }
    [[nodiscard]] auto color_settings() const -> const mandelbrot::ColorSettings& { return color_settings_; }
    // Rebuilds the color map with a built-in palette; affects subsequent renders.
    void set_palette(Palette palette) {
        mandelbrot::ColorSettings updated = color_settings_;
        switch (palette) {
            case Palette::Grayscale: updated.palette = "grayscale"; break;
            case Palette::Classic: updated.palette = "classic"; break;
            case Palette::Custom: updated.palette = "custom"; break;
            default: updated.palette = "blackbody"; break;
        }
        if (color_settings_.palette == updated.palette) {
            return;
        }
        std::string error;
        if (!mandelbrot::validate_color_settings(updated, error)) {
            throw std::invalid_argument(error);
        }
        color_settings_ = std::move(updated);
        rebuild_color_map();
        ++render_generation_;
    }
    [[nodiscard]] auto palette() const -> Palette {
        if (color_settings_.palette == "grayscale") {
            return Palette::Grayscale;
        }
        if (color_settings_.palette == "classic") {
            return Palette::Classic;
        }
        if (color_settings_.palette == "custom") {
            return Palette::Custom;
        }
        return Palette::BlackBody;
    }
    // Installs a high-precision reference orbit for perturbation rendering.
    // The orbit is immutable plain double data, so the core stays independent
    // of Boost/MPFR. Pass nullptr to clear it and disable perturbation.
    void set_reference_orbit(std::shared_ptr<const mandelbrot::ReferenceOrbit> orbit) {
        reference_orbit_ = std::move(orbit);
        reference_orbit_set_.reset();
        if (reference_orbit_ == nullptr || reference_orbit_->empty()) {
            perturbation_enabled_ = false;
        }
        if (auto_series_approximation_) {
            series_approximation_.reset();
            auto_series_attempted_ = false;
        }
        ++render_generation_;
    }
    // Installs a primary orbit plus secondary orbits used to rebase glitched
    // pixels in the CPU and GPU BLA kernels. The primary remains available
    // through the single-orbit APIs.
    void set_reference_orbits(std::shared_ptr<const mandelbrot::ReferenceOrbitSet> orbits) {
        reference_orbit_set_ = std::move(orbits);
        if (reference_orbit_set_ != nullptr && !reference_orbit_set_->primary.empty()) {
            reference_orbit_ = std::shared_ptr<const mandelbrot::ReferenceOrbit>(
                reference_orbit_set_, &reference_orbit_set_->primary);
        } else {
            reference_orbit_.reset();
            perturbation_enabled_ = false;
        }
        if (auto_series_approximation_) {
            series_approximation_.reset();
            auto_series_attempted_ = false;
        }
        ++render_generation_;
    }
    [[nodiscard]] auto has_reference_orbit() const -> bool {
        return reference_orbit_ != nullptr && !reference_orbit_->empty();
    }
    [[nodiscard]] auto secondary_reference_orbit_count() const -> int {
        return reference_orbit_set_ != nullptr
            ? static_cast<int>(reference_orbit_set_->secondary.size())
            : 0;
    }
    // Optional BLA table for the "bla" perturbation kernel. The table is built
    // by the caller (CLI/benchmark) because its validity radius depends on the
    // view's maximum |delta c|.
    void set_bla_table(std::shared_ptr<const mandelbrot::BlaTable> table) {
        bla_table_ = std::move(table);
        if (auto_series_approximation_) {
            series_approximation_.reset();
            auto_series_attempted_ = false;
        }
        ++render_generation_;
    }
    [[nodiscard]] auto bla_table() const -> const mandelbrot::BlaTable* { return bla_table_.get(); }
    // Optional polynomial series approximation used by the CPU BLA kernels.
    void set_series_approximation(
        std::shared_ptr<const mandelbrot::SeriesApproximation> approximation) {
        series_approximation_ = std::move(approximation);
        ++render_generation_;
    }
    [[nodiscard]] auto series_approximation() const -> const mandelbrot::SeriesApproximation* {
        return series_approximation_.get();
    }
    // Automatic series approximation: rebuilds a valid approximation for the
    // current view (c_max = 3/zoom) when needed and chooses the largest skip
    // with the fewest terms in [min_terms, max_terms] satisfying epsilon.
    void set_auto_series_approximation(bool enabled, double epsilon = 1e-8,
                                       int min_terms = 4,
                                       int max_terms = mandelbrot::max_series_terms) {
        auto_series_approximation_ = enabled && epsilon > 0.0;
        series_epsilon_ = epsilon > 0.0 ? epsilon : 1e-8;
        series_min_terms_ = std::clamp(min_terms, 1, mandelbrot::max_series_terms);
        series_max_terms_ = std::clamp(max_terms, series_min_terms_,
                                       mandelbrot::max_series_terms);
        auto_series_attempted_ = false;
        ++render_generation_;
    }
    [[nodiscard]] auto auto_series_approximation() const -> bool {
        return auto_series_approximation_;
    }
    // Enables the perturbed delta iteration for subsequent renders. It is only
    // used when a non-empty reference orbit is installed; the GPU backend is
    // bypassed for perturbed frames (deep frames fall back to the CPU).
    void set_perturbation_enabled(bool enabled) {
        const bool effective = enabled && has_reference_orbit();
        if (perturbation_enabled_ != effective) {
            perturbation_enabled_ = effective;
            ++render_generation_;
        }
    }
    [[nodiscard]] auto perturbation_enabled() const -> bool { return perturbation_enabled_; }
    // Minimum spacing between adjacent float64 coordinates of the current view,
    // measured in ULPs; 0 means adjacent pixels collapse to the same double.
    [[nodiscard]] auto float64_min_step_ulps() const -> double;
    // Renders only RegionTargets::width x height pixels starting at (x, y) in
    // the current view's pixel coordinates. Colors only. Uses the same direct
    // or perturbation path as generate_frame(); negative x/y are allowed so a
    // pan strip can be rendered relative to an older reference-orbit anchor.
    void generate_region(const RegionTargets& targets);
    [[nodiscard]] auto kernel_name() const -> const char*;
    [[nodiscard]] auto perturbation_kernel_name() const -> const char* { return perturbation_kernel_name_; }
    [[nodiscard]] auto thread_count() const -> int;
    // Overrides the runtime-selected kernel. Returns false if the name is
    // unknown or the CPU does not support it.
    auto set_kernel(const char* name) -> bool;
    // Overrides the perturbation row kernel: auto|scalar|avx2 (when compiled
    // and supported). Returns false otherwise.
    auto set_perturbation_kernel(const char* name) -> bool;
    // Cancels a render in progress: the generate*() calls return after the rows
    // that are already running, leaving a partially rendered frame. The flag is
    // sticky until reset_cancel(); request_cancel() is safe to call from any
    // thread.
    void request_cancel() noexcept { cancel_requested_.store(true, std::memory_order_relaxed); }
    void reset_cancel() noexcept { cancel_requested_.store(false, std::memory_order_relaxed); }
    [[nodiscard]] auto is_cancelled() const noexcept -> bool {
        return cancel_requested_.load(std::memory_order_relaxed);
    }
private:
    void render_tile(int row_index, int x_begin, int x_end);
    void render_perturbation_tile(int row_index, int x_begin, int x_end);
    void rebuild_color_map();
    auto generate_frame_impl(const FrameTargets& targets,
                             const FrameReuseSource* previous,
                             FrameReuseStats* stats,
                             const FrameReuseOptions& options) -> void;
    auto record_last_render(RenderPath path, const FrameTargets& targets) -> void;
public:
    // Rebuilds the color map in the requested channel order; affects subsequent
    // renders only.
    void set_pixel_order(PixelOrder order);
    [[nodiscard]] auto pixel_order() const -> PixelOrder { return pixel_order_; }
    [[nodiscard]] auto frame_width() const -> int { return requested_width; }
    [[nodiscard]] auto frame_height() const -> int { return height; }
    // Padded width of the storage a frame must provide: the kernels render whole
    // 32-column blocks, so a smaller buffer would be written past its rows.
    [[nodiscard]] auto storage_width() const -> int { return width; }
    // Renders into the internal buffer and returns its first pixel. The buffer
    // holds `height` rows of `storage_width() * 3` bytes (BGR); only the first
    // `requested_width()` columns are meaningful.
    [[nodiscard]] auto generate() -> const uint8_t*;
    // First pixel of the last rendered frame (internal buffer).
    [[nodiscard]] auto frame_data() const -> const uint8_t* { return image.data(); }
    // Renders into the internal buffer, colors only.
    auto generate_into(uint8_t* buffer, std::size_t stride) -> void;
    // Renders into the requested outputs instead of the internal buffer, so
    // several frames can be in flight without copying and the iteration counts
    // can be captured. The caller must keep the buffers untouched until the
    // call returns.
    auto generate_frame(const FrameTargets& targets) -> void;
    // Like generate_frame(), but can reuse bit-identical pixels from the frame
    // rendered by the immediately preceding generate_frame() call when the zoom
    // ratio is a small rational p/q and enough pixels pass the threshold.
    // `previous` must point at the buffers of that preceding render. Without a
    // usable previous frame this falls back to a normal full render.
    auto generate_frame_reusing(const FrameTargets& targets,
                                const FrameReuseSource& previous,
                                FrameReuseStats* stats = nullptr) -> void;
    auto generate_frame_reusing(const FrameTargets& targets,
                                const FrameReuseSource& previous,
                                FrameReuseStats* stats,
                                const FrameReuseOptions& options) -> void;
    auto generate_into_reusing(uint8_t* buffer, std::size_t stride,
                               const uint8_t* previous, std::size_t previous_stride,
                               FrameReuseStats* stats = nullptr) -> void;
    auto generate_into_reusing(uint8_t* buffer, std::size_t stride,
                               const uint8_t* previous, std::size_t previous_stride,
                               FrameReuseStats* stats,
                               const FrameReuseOptions& options) -> void;
};
