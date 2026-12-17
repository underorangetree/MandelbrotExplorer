#include "Mandelbrot.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include "GpuPolicy.h"
#include "MandelbrotLimits.h"

namespace {

auto validate_dimension(int value, const char* name) -> int {
    if (value < mandelbrot::min_dimension || value > mandelbrot::max_dimension) {
        throw std::invalid_argument(std::string(name) + " must be in [" +
                                    std::to_string(mandelbrot::min_dimension) + ", " +
                                    std::to_string(mandelbrot::max_dimension) + "], got " + std::to_string(value));
    }
    return value;
}

auto validate_max_iterations(int value) -> int {
    if (value < mandelbrot::min_iteration_count || value > mandelbrot::max_iteration_count) {
        throw std::invalid_argument("max_iterations must be in [" +
                                    std::to_string(mandelbrot::min_iteration_count) + ", " +
                                    std::to_string(mandelbrot::max_iteration_count) + "], got " + std::to_string(value));
    }
    return value;
}

auto validate_thread_count(int value) -> int {
    if (value < 0 || value > mandelbrot::max_thread_count) {
        throw std::invalid_argument("threads must be in [0, " +
                                    std::to_string(mandelbrot::max_thread_count) + "], got " + std::to_string(value));
    }
    return value;
}

auto padded_width(int value) -> int {
    return (value + 31) & ~31; // pad to a multiple of 32 so the widest (AVX-512) kernel fits
}

auto same_double_bits(double a, double b) -> bool {
    return std::memcmp(&a, &b, sizeof(double)) == 0;
}

auto same_float_bits(float a, float b) -> bool {
    return std::memcmp(&a, &b, sizeof(float)) == 0;
}

struct FrameReusePlan {
    bool attempted = false;
    bool rational = false;
    bool threshold_met = false;
    bool active = false;
    int numerator = 0;
    int denominator = 0;
    std::vector<int> col_source;   // -1 = render; otherwise source column
    std::vector<int> row_source;   // -1 = render; otherwise source row
    std::vector<int> render_columns; // columns whose pixels must be rendered
    std::int64_t total_pixels = 0;
    std::int64_t reused_pixels = 0;
    double reuse_fraction = 0.0;
};

auto row_buffers_overlap(const void* a, std::size_t a_stride,
                         const void* b, std::size_t b_stride,
                         int rows, std::size_t row_bytes) -> bool {
    if (a == nullptr || b == nullptr || rows <= 0) {
        return false;
    }
    const auto a_begin = reinterpret_cast<std::uintptr_t>(a);
    const auto b_begin = reinterpret_cast<std::uintptr_t>(b);
    const auto a_end = a_begin + static_cast<std::uintptr_t>(rows - 1) * a_stride + row_bytes;
    const auto b_end = b_begin + static_cast<std::uintptr_t>(rows - 1) * b_stride + row_bytes;
    return a_begin < b_end && b_begin < a_end;
}

} // namespace

Mandelbrot::Mandelbrot(int _width, int _height, int _maxIterations, int _threads):
    width(padded_width(validate_dimension(_width, "width"))),
    requested_width(_width),
    height(validate_dimension(_height, "height")),
    max_iterations(validate_max_iterations(_maxIterations)),
    r_data(static_cast<double*>(operator new(static_cast<size_t>(width) * sizeof(double), std::align_val_t(32)))),
    i_data(static_cast<double*>(operator new(static_cast<size_t>(height) * sizeof(double), std::align_val_t(32)))),
    r_data_f(static_cast<float*>(operator new(static_cast<size_t>(width) * sizeof(float), std::align_val_t(32)))),
    i_data_f(static_cast<float*>(operator new(static_cast<size_t>(height) * sizeof(float), std::align_val_t(32)))),
    thread_pool(height, validate_thread_count(_threads)),
    image(static_cast<size_t>(height) * width * 3) {
    color_output_ = image.data();
    color_step_ = static_cast<size_t>(width) * 3;
    const KernelSelection selection = select_kernel();
    kernel_ = selection.function;
    kernel_f32_ = selection.function_f32;
    kernel_name_ = selection.name;
    const PerturbationKernelSelection perturbation = select_perturbation_kernel();
    perturbation_kernel_ = perturbation.function;
    perturbation_kernel_name_ = perturbation.name;
    setView(zoom, offset_x, offset_y);
    rebuild_color_map();
}

void Mandelbrot::rebuild_color_map() {
    color_map = mandelbrot::build_color_map(color_settings_, max_iterations,
                                            pixel_order_ == PixelOrder::Rgb);
}

void Mandelbrot::set_pixel_order(PixelOrder order) {
    if (pixel_order_ == order) {
        return;
    }
    pixel_order_ = order;
    rebuild_color_map();
    ++render_generation_;
}

void Mandelbrot::setView(double new_zoom, double new_offset_x, double new_offset_y) {
    zoom = new_zoom;
    delta = 4.0 / std::max(requested_width, height) / zoom;
    offset_x = new_offset_x;
    offset_y = new_offset_y;
    for (int col = 0; col < width; ++col) {
        const double value = std::fma(col - (requested_width / 2), delta, offset_x);
        r_data.get()[col] = value;
        r_data_f.get()[col] = static_cast<float>(value);
    }
    for (int row = 0; row < height; ++row) {
        const double value = std::fma(row - (height / 2), delta, offset_y);
        i_data.get()[row] = value;
        i_data_f.get()[row] = static_cast<float>(value);
    }
}

auto Mandelbrot::float32_min_step_ulps() const -> double {
    double minimum = std::numeric_limits<double>::infinity();
    const auto scan = [&minimum](const float* values, int count) {
        for (int index = 1; index < count; ++index) {
            float low = values[index - 1];
            float high = values[index];
            if (low == high) {
                minimum = 0.0;
                return;
            }
            if (high < low) {
                std::swap(low, high);
            }
            const float next = std::nextafterf(low, std::numeric_limits<float>::infinity());
            const double ulp = static_cast<double>(next) - static_cast<double>(low);
            if (ulp > 0.0) {
                minimum = std::min(minimum, (static_cast<double>(high) - low) / ulp);
            }
        }
    };
    scan(r_data_f.get(), width);
    if (minimum == 0.0) {
        return 0.0;
    }
    scan(i_data_f.get(), height);
    return minimum;
}

auto Mandelbrot::float64_min_step_ulps() const -> double {
    double minimum = std::numeric_limits<double>::infinity();
    const auto scan = [&minimum](const double* values, int count) {
        for (int index = 1; index < count; ++index) {
            double low = values[index - 1];
            double high = values[index];
            if (low == high) {
                minimum = 0.0;
                return;
            }
            if (high < low) {
                std::swap(low, high);
            }
            const double next = std::nextafter(low, std::numeric_limits<double>::infinity());
            const double ulp = next - low;
            if (ulp > 0.0) {
                minimum = std::min(minimum, (high - low) / ulp);
            }
        }
    };
    scan(r_data.get(), width);
    if (minimum == 0.0) {
        return 0.0;
    }
    scan(i_data.get(), height);
    return minimum;
}

void Mandelbrot::render_perturbation_tile(int row_index, int x_begin, int x_end) {
    const mandelbrot::ReferenceOrbit& orbit = *reference_orbit_;
    uint8_t* const row_color = color_output_ != nullptr
        ? color_output_ + (static_cast<size_t>(row_index) * color_step_)
        : nullptr;
    std::int32_t* const row_iterations = iteration_output_ != nullptr
        ? reinterpret_cast<std::int32_t*>(
              iteration_output_ + (static_cast<size_t>(row_index) * iteration_step_))
        : nullptr;
    const PerturbationRowContext context{
        .reference_real = orbit.real.data(),
        .reference_imag = orbit.imag.data(),
        .reference_points = static_cast<int>(orbit.size()),
        .max_iterations = max_iterations,
        .width = requested_width,
        .height = height,
        .row = row_index,
        .delta = delta,
        .row_ptr = row_color,
        .iterations = row_iterations,
        .color_map = color_map.data(),
        .x_begin = x_begin,
        .x_end = x_end,
        .bla = bla_table_.get(),
        .sa = series_approximation_.get(),
        .secondary_orbits = reference_orbit_set_ != nullptr
            ? reference_orbit_set_->secondary.data()
            : nullptr,
        .secondary_orbit_count = secondary_reference_orbit_count(),
        .smooth_color = color_settings_.smooth,
    };
    if (perturbation_kernel_ != nullptr) {
        perturbation_kernel_(context);
    } else {
        render_row_perturbation_scalar(context);
    }
}

void Mandelbrot::render_tile(int row_index, int x_begin, int x_end) {
    if (perturbation_enabled_ && reference_orbit_ != nullptr && !reference_orbit_->empty()) {
        render_perturbation_tile(row_index, x_begin, x_end);
        return;
    }
    uint8_t* const row_color = color_output_ != nullptr
        ? color_output_ + (static_cast<size_t>(row_index) * color_step_)
        : nullptr;
    std::int32_t* const row_iterations = iteration_output_ != nullptr
        ? reinterpret_cast<std::int32_t*>(
              iteration_output_ + (static_cast<size_t>(row_index) * iteration_step_))
        : nullptr;
    if (precision_ == Precision::Float32) {
        const RowContextF context{
            r_data_f.get(),
            i_data_f.get()[row_index],
            row_color,
            x_begin,
            x_end,
            max_iterations,
            color_map.data(),
            row_iterations,
            iteration_step_,
            color_settings_.smooth
        };
        kernel_f32_(context);
    } else {
        const RowContext context{
            r_data.get(),
            i_data.get()[row_index],
            row_color,
            x_begin,
            x_end,
            max_iterations,
            color_map.data(),
            row_iterations,
            iteration_step_,
            color_settings_.smooth
        };
        kernel_(context);
    }
}

auto Mandelbrot::generate_region(const RegionTargets& targets) -> void {
    if (targets.bgr == nullptr || targets.width <= 0 || targets.height <= 0 ||
        targets.width > requested_width || targets.height > height ||
        targets.bgr_stride < static_cast<std::size_t>(targets.width) * 3) {
        throw std::invalid_argument("invalid region targets");
    }
    const int region_width = targets.width;
    const int region_height = targets.height;
    const std::size_t output_stride = targets.bgr_stride;
    const bool use_perturbation = perturbation_enabled_ && has_reference_orbit();
    const auto dispatch_rows = [&](int row_count, const auto& render_row) {
        if (schedule_ == Schedule::PerRow) {
            for (int row = 0; row < row_count && !is_cancelled(); ++row) {
                thread_pool.enqueue([&render_row, row]() { render_row(row); });
            }
            thread_pool.wait_all_idle();
            return;
        }
        std::atomic<int> next_row{0};
        const int workers = thread_pool.thread_count();
        for (int worker = 0; worker < workers; ++worker) {
            thread_pool.enqueue([&]() {
                for (;;) {
                    if (is_cancelled()) {
                        return;
                    }
                    const int row = next_row.fetch_add(1, std::memory_order_relaxed);
                    if (row >= row_count) {
                        return;
                    }
                    render_row(row);
                }
            });
        }
        thread_pool.wait_all_idle();
    };

    if (use_perturbation) {
        // The reference orbit is centered on the view center; translate the
        // region's local pixel grid with the legacy center_low offsets so a
        // pan strip can be rendered relative to an older orbit anchor.
        const double center_low_real =
            static_cast<double>(targets.x + (region_width / 2) - (requested_width / 2)) * delta;
        const double center_low_imag =
            static_cast<double>(targets.y + (region_height / 2) - (height / 2)) * delta;
        const mandelbrot::ReferenceOrbit& orbit = *reference_orbit_;
        const auto render_row = [&](int row_local) {
            if (is_cancelled()) {
                return;
            }
            const PerturbationRowContext context{
                .reference_real = orbit.real.data(),
                .reference_imag = orbit.imag.data(),
                .reference_points = static_cast<int>(orbit.size()),
                .max_iterations = max_iterations,
                .width = region_width,
                .height = region_height,
                .row = row_local,
                .delta = delta,
                .center_low_real = center_low_real,
                .center_low_imag = center_low_imag,
                .row_ptr = targets.bgr + static_cast<std::size_t>(row_local) * output_stride,
                .iterations = nullptr,
                .color_map = color_map.data(),
                .x_begin = 0,
                .x_end = region_width,
                .bla = bla_table_.get(),
                .sa = series_approximation_.get(),
                .secondary_orbits = reference_orbit_set_ != nullptr
                    ? reference_orbit_set_->secondary.data()
                    : nullptr,
                .secondary_orbit_count = secondary_reference_orbit_count(),
                .smooth_color = color_settings_.smooth,
            };
            if (perturbation_kernel_ != nullptr) {
                perturbation_kernel_(context);
            } else {
                render_row_perturbation_scalar(context);
            }
        };
        dispatch_rows(region_height, render_row);
        return;
    }

    const bool single = precision_ == Precision::Float32;
    const int padded_width = (region_width + 31) & ~31;
    const std::size_t scratch_stride = static_cast<std::size_t>(padded_width) * 3;
    region_scratch_.resize(scratch_stride * static_cast<std::size_t>(region_height));

    if (backend_ != nullptr && !backend_failed_) {
        const std::size_t coordinate_count = static_cast<std::size_t>(padded_width);
        std::unique_ptr<float, AlignedDelete<float>> r_region_f;
        std::unique_ptr<float, AlignedDelete<float>> i_region_f;
        std::unique_ptr<double, AlignedDelete<double>> r_region;
        std::unique_ptr<double, AlignedDelete<double>> i_region;
        if (single) {
            r_region_f.reset(static_cast<float*>(operator new(
                coordinate_count * sizeof(float), std::align_val_t(32))));
            i_region_f.reset(static_cast<float*>(operator new(
                static_cast<std::size_t>(region_height) * sizeof(float), std::align_val_t(32))));
            for (int col = 0; col < padded_width; ++col) {
                const double value = std::fma(
                    static_cast<double>(targets.x + col - (requested_width / 2)), delta, offset_x);
                r_region_f.get()[col] = static_cast<float>(value);
            }
            for (int row = 0; row < region_height; ++row) {
                const double value = std::fma(
                    static_cast<double>(targets.y + row - (height / 2)), delta, offset_y);
                i_region_f.get()[row] = static_cast<float>(value);
            }
        } else {
            r_region.reset(static_cast<double*>(operator new(
                coordinate_count * sizeof(double), std::align_val_t(32))));
            i_region.reset(static_cast<double*>(operator new(
                static_cast<std::size_t>(region_height) * sizeof(double), std::align_val_t(32))));
            for (int col = 0; col < padded_width; ++col) {
                r_region.get()[col] = std::fma(
                    static_cast<double>(targets.x + col - (requested_width / 2)), delta, offset_x);
            }
            for (int row = 0; row < region_height; ++row) {
                i_region.get()[row] = std::fma(
                    static_cast<double>(targets.y + row - (height / 2)), delta, offset_y);
            }
        }
        const bool double_single = precision_ == Precision::DoubleSingle;
        const int rows_per_band =
            std::clamp(backend_->tile_rows(padded_width, region_height), 1, region_height);
        bool backend_ok = true;
        for (int y = 0; y < region_height && !is_cancelled(); y += rows_per_band) {
            const int band_height = std::min(rows_per_band, region_height - y);
            const FrameJob job{
                .width = padded_width,
                .height = band_height,
                .max_iterations = max_iterations,
                .float32 = single,
                .double_single = double_single,
                .r_data = single ? static_cast<const void*>(r_region_f.get())
                                 : static_cast<const void*>(r_region.get()),
                .i_data = single
                    ? static_cast<const void*>(i_region_f.get() + y)
                    : static_cast<const void*>(i_region.get() + y),
                .color_map = color_map.data(),
                .color = region_scratch_.data() + static_cast<std::size_t>(y) * scratch_stride,
                .color_stride = scratch_stride,
                .iterations = nullptr,
                .iterations_stride = 0,
                .smooth_color = color_settings_.smooth,
                .cancelled = &cancel_requested_,
            };
            if (!backend_->render(job)) {
                backend_ok = false;
                break;
            }
        }
        if (backend_ok) {
            if (!is_cancelled()) {
                for (int row = 0; row < region_height; ++row) {
                    std::memcpy(targets.bgr + static_cast<std::size_t>(row) * output_stride,
                                region_scratch_.data() +
                                    static_cast<std::size_t>(row) * scratch_stride,
                                static_cast<std::size_t>(region_width) * 3);
                }
            }
            return;
        }
        backend_failed_ = true;
        backend_error_ = backend_->last_error();
        if (backend_error_.empty()) {
            backend_error_ = "GPU backend failed; falling back to the CPU";
        }
    }

    // CPU direct path.
    std::unique_ptr<float, AlignedDelete<float>> r_region_f;
    std::unique_ptr<float, AlignedDelete<float>> i_region_f;
    std::unique_ptr<double, AlignedDelete<double>> r_region;
    std::unique_ptr<double, AlignedDelete<double>> i_region;
    if (single) {
        r_region_f.reset(static_cast<float*>(operator new(
            static_cast<std::size_t>(padded_width) * sizeof(float), std::align_val_t(32))));
        i_region_f.reset(static_cast<float*>(operator new(
            static_cast<std::size_t>(region_height) * sizeof(float), std::align_val_t(32))));
        for (int col = 0; col < padded_width; ++col) {
            const double value = std::fma(
                static_cast<double>(targets.x + col - (requested_width / 2)), delta, offset_x);
            r_region_f.get()[col] = static_cast<float>(value);
        }
        for (int row = 0; row < region_height; ++row) {
            const double value = std::fma(
                static_cast<double>(targets.y + row - (height / 2)), delta, offset_y);
            i_region_f.get()[row] = static_cast<float>(value);
        }
    } else {
        r_region.reset(static_cast<double*>(operator new(
            static_cast<std::size_t>(padded_width) * sizeof(double), std::align_val_t(32))));
        i_region.reset(static_cast<double*>(operator new(
            static_cast<std::size_t>(region_height) * sizeof(double), std::align_val_t(32))));
        for (int col = 0; col < padded_width; ++col) {
            r_region.get()[col] = std::fma(
                static_cast<double>(targets.x + col - (requested_width / 2)), delta, offset_x);
        }
        for (int row = 0; row < region_height; ++row) {
            i_region.get()[row] = std::fma(
                static_cast<double>(targets.y + row - (height / 2)), delta, offset_y);
        }
    }
    const auto render_row = [&](int row) {
        if (is_cancelled()) {
            return;
        }
        uint8_t* const scratch_row =
            region_scratch_.data() + static_cast<std::size_t>(row) * scratch_stride;
        if (single) {
            const RowContextF context{
                r_region_f.get(),
                i_region_f.get()[row],
                scratch_row,
                0,
                padded_width,
                max_iterations,
                color_map.data(),
                nullptr,
                0,
                color_settings_.smooth,
            };
            kernel_f32_(context);
        } else {
            const RowContext context{
                r_region.get(),
                i_region.get()[row],
                scratch_row,
                0,
                padded_width,
                max_iterations,
                color_map.data(),
                nullptr,
                0,
                color_settings_.smooth,
            };
            kernel_(context);
        }
        std::memcpy(targets.bgr + static_cast<std::size_t>(row) * output_stride,
                    scratch_row, static_cast<std::size_t>(region_width) * 3);
    };
    dispatch_rows(region_height, render_row);
}

auto Mandelbrot::generate() -> const uint8_t* {
    generate_frame({.bgr=image.data(), .bgr_stride=static_cast<size_t>(width) * 3});
    return image.data();
}

auto Mandelbrot::generate_into(uint8_t* buffer, std::size_t stride) -> void {
    generate_frame({.bgr=buffer, .bgr_stride=stride});
}

auto Mandelbrot::generate_frame(const FrameTargets& targets) -> void {
    const FrameReuseOptions default_options;
    generate_frame_impl(targets, nullptr, nullptr, default_options);
}

auto Mandelbrot::generate_frame_reusing(const FrameTargets& targets,
                                        const FrameReuseSource& previous,
                                        FrameReuseStats* stats) -> void {
    const FrameReuseOptions default_options;
    generate_frame_impl(targets, &previous, stats, default_options);
}

auto Mandelbrot::generate_frame_reusing(const FrameTargets& targets,
                                        const FrameReuseSource& previous,
                                        FrameReuseStats* stats,
                                        const FrameReuseOptions& options) -> void {
    generate_frame_impl(targets, &previous, stats, options);
}

auto Mandelbrot::generate_into_reusing(uint8_t* buffer, std::size_t stride,
                                       const uint8_t* previous, std::size_t previous_stride,
                                       FrameReuseStats* stats) -> void {
    const FrameReuseOptions default_options;
    generate_into_reusing(buffer, stride, previous, previous_stride,
                          stats, default_options);
}

auto Mandelbrot::generate_into_reusing(uint8_t* buffer, std::size_t stride,
                                       const uint8_t* previous, std::size_t previous_stride,
                                       FrameReuseStats* stats,
                                       const FrameReuseOptions& options) -> void {
    const FrameReuseSource source{
        .bgr = previous,
        .bgr_stride = previous_stride,
    };
    generate_frame_impl({.bgr = buffer, .bgr_stride = stride}, &source, stats, options);
}

auto Mandelbrot::record_last_render(RenderPath path, const FrameTargets& targets) -> void {
    last_render_.valid = !is_cancelled();
    last_render_.path = path;
    last_render_.generation = render_generation_;
    last_render_.zoom = zoom;
    last_render_.delta = delta;
    last_render_.offset_x = offset_x;
    last_render_.offset_y = offset_y;
    last_render_.bgr = targets.bgr;
    last_render_.bgr_stride = targets.bgr_stride;
    last_render_.iterations = targets.iterations;
    last_render_.iterations_stride = targets.iterations_stride;
}

auto Mandelbrot::generate_frame_impl(const FrameTargets& targets,
                                     const FrameReuseSource* previous,
                                     FrameReuseStats* stats,
                                     const FrameReuseOptions& options) -> void {
    if (stats != nullptr) {
        *stats = {};
    }
    if (targets.bgr == nullptr && targets.iterations == nullptr) {
        throw std::invalid_argument("at least one output buffer is required");
    }
    if (targets.bgr != nullptr && targets.bgr_stride < static_cast<size_t>(width) * 3) {
        throw std::invalid_argument("color buffer must provide " + std::to_string(height) +
                                    " rows of at least " + std::to_string(width) + " pixels");
    }
    if (targets.iterations != nullptr &&
        targets.iterations_stride < static_cast<size_t>(width) * sizeof(std::int32_t)) {
        throw std::invalid_argument("iteration buffer must provide " + std::to_string(height) +
                                    " rows of at least " + std::to_string(width) + " int32 values");
    }
    color_output_ = targets.bgr;
    color_step_ = targets.bgr_stride;
    iteration_output_ = reinterpret_cast<uint8_t*>(targets.iterations);
    iteration_step_ = targets.iterations_stride;
    const bool use_perturbation = perturbation_enabled_ && has_reference_orbit();
    if (use_perturbation && auto_series_approximation_ && bla_table_ != nullptr &&
        std::string_view(perturbation_kernel_name_).starts_with("bla") &&
        !reference_orbit_->escaped &&
        reference_orbit_->size() > static_cast<std::size_t>(max_iterations) &&
        !bla_table_->entries.empty() && zoom > 0.0) {
        const double c_max = 3.0 / zoom;
        const bool needs_build =
            series_approximation_ == nullptr || series_approximation_->radius < c_max;
        if (needs_build &&
            (!auto_series_attempted_ || auto_series_c_max_ != c_max)) {
            auto built = mandelbrot::build_auto_series_approximation(
                *reference_orbit_, c_max, series_min_terms_, series_max_terms_,
                series_epsilon_);
            if (built != series_approximation_) {
                series_approximation_ = std::move(built);
                ++render_generation_;
            }
            auto_series_attempted_ = true;
            auto_series_c_max_ = c_max;
        }
    }

    FrameReusePlan reuse_plan;
    const auto publish_reuse_stats = [&]() {
        if (stats == nullptr) {
            return;
        }
        stats->attempted = reuse_plan.attempted;
        stats->rational = reuse_plan.rational;
        stats->threshold_met = reuse_plan.threshold_met;
        stats->active = reuse_plan.active;
        stats->ratio_numerator = reuse_plan.numerator;
        stats->ratio_denominator = reuse_plan.denominator;
        stats->reused_pixels = reuse_plan.reused_pixels;
        stats->total_pixels = reuse_plan.total_pixels;
        stats->reuse_fraction = reuse_plan.reuse_fraction;
    };
    const auto build_reuse_plan = [&]() {
        if (options.enabled == false || previous == nullptr ||
            last_render_.valid == false ||
            last_render_.generation != render_generation_ ||
            last_render_.path != RenderPath::DirectCpu ||
            use_perturbation ||
            (backend_ != nullptr && backend_failed_ == false) ||
            same_double_bits(offset_x, last_render_.offset_x) == false ||
            same_double_bits(offset_y, last_render_.offset_y) == false) {
            return;
        }
        if (targets.bgr != nullptr) {
            if (previous->bgr == nullptr || last_render_.bgr != previous->bgr ||
                last_render_.bgr_stride != previous->bgr_stride ||
                row_buffers_overlap(targets.bgr, targets.bgr_stride,
                                    previous->bgr, previous->bgr_stride,
                                    height, static_cast<std::size_t>(width) * 3)) {
                return;
            }
        }
        if (targets.iterations != nullptr) {
            if (previous->iterations == nullptr ||
                last_render_.iterations != previous->iterations ||
                last_render_.iterations_stride != previous->iterations_stride ||
                row_buffers_overlap(targets.iterations, targets.iterations_stride,
                                    previous->iterations, previous->iterations_stride,
                                    height, static_cast<std::size_t>(width) * sizeof(std::int32_t))) {
                return;
            }
        }
        if (last_render_.zoom <= 0.0 || zoom <= 0.0 ||
            std::isfinite(last_render_.zoom) == false || std::isfinite(zoom) == false) {
            return;
        }
        reuse_plan.attempted = true;
        const double ratio = zoom / last_render_.zoom;
        mandelbrot::FrameReuseRatio rational;
        if (!mandelbrot::find_frame_reuse_ratio(ratio, rational)) {
            publish_reuse_stats();
            return;
        }
        reuse_plan.rational = true;
        reuse_plan.numerator = rational.numerator;
        reuse_plan.denominator = rational.denominator;
        const int p = rational.numerator;
        const int q = rational.denominator;
        const int center_col = requested_width / 2;
        const int center_row = height / 2;
        const bool float32 = precision_ == Precision::Float32;
        reuse_plan.col_source.assign(static_cast<std::size_t>(width), -1);
        for (int col = 0; col < width; ++col) {
            bool matched = false;
            const int offset = col - center_col;
            if (offset % p == 0) {
                const long long old_offset =
                    static_cast<long long>(offset / p) * static_cast<long long>(q);
                const long long old_col =
                    static_cast<long long>(center_col) + old_offset;
                if (old_col >= 0 && old_col < width) {
                    const double old_coordinate = std::fma(
                        static_cast<double>(old_col - center_col),
                        last_render_.delta, last_render_.offset_x);
                    const bool equal = float32
                        ? same_float_bits(r_data_f.get()[col],
                                          static_cast<float>(old_coordinate))
                        : same_double_bits(r_data.get()[col], old_coordinate);
                    if (equal) {
                        reuse_plan.col_source[static_cast<std::size_t>(col)] =
                            static_cast<int>(old_col);
                        matched = true;
                    }
                }
            }
            if (!matched) {
                reuse_plan.render_columns.push_back(col);
            }
        }
        reuse_plan.row_source.assign(static_cast<std::size_t>(height), -1);
        for (int row = 0; row < height; ++row) {
            const int offset = row - center_row;
            if (offset % p != 0) {
                continue;
            }
            const long long old_offset =
                static_cast<long long>(offset / p) * static_cast<long long>(q);
            const long long old_row = static_cast<long long>(center_row) + old_offset;
            if (old_row < 0 || old_row >= height) {
                continue;
            }
            const double old_coordinate = std::fma(
                static_cast<double>(old_row - center_row),
                last_render_.delta, last_render_.offset_y);
            const bool equal = float32
                ? same_float_bits(i_data_f.get()[row], static_cast<float>(old_coordinate))
                : same_double_bits(i_data.get()[row], old_coordinate);
            if (equal) {
                reuse_plan.row_source[static_cast<std::size_t>(row)] =
                    static_cast<int>(old_row);
            }
        }
        std::int64_t matched_rows = 0;
        for (const int source : reuse_plan.row_source) {
            if (source >= 0) {
                ++matched_rows;
            }
        }
        const std::int64_t matched_columns =
            static_cast<std::int64_t>(width) -
            static_cast<std::int64_t>(reuse_plan.render_columns.size());
        reuse_plan.total_pixels =
            static_cast<std::int64_t>(width) * static_cast<std::int64_t>(height);
        reuse_plan.reused_pixels = matched_rows * matched_columns;
        if (reuse_plan.total_pixels > 0) {
            reuse_plan.reuse_fraction =
                static_cast<double>(reuse_plan.reused_pixels) /
                static_cast<double>(reuse_plan.total_pixels);
        }
        reuse_plan.threshold_met =
            reuse_plan.reused_pixels > 0 &&
            reuse_plan.reuse_fraction >= options.min_fraction;
        reuse_plan.active = reuse_plan.threshold_met;
        publish_reuse_stats();
    };
    build_reuse_plan();
    if (reuse_plan.active) {
        const std::size_t compact_width = reuse_plan.render_columns.size();
        const int compact_padded = static_cast<int>((compact_width + 31) & ~std::size_t(31));
        std::unique_ptr<double, AlignedDelete<double>> compact_r;
        std::unique_ptr<float, AlignedDelete<float>> compact_r_f;
        std::vector<int> output_columns;
        if (compact_width > 0) {
            output_columns.assign(static_cast<std::size_t>(compact_padded), -1);
            for (std::size_t index = 0; index < compact_width; ++index) {
                output_columns[index] =
                    reuse_plan.render_columns[index];
            }
            if (precision_ == Precision::Float32) {
                compact_r_f.reset(static_cast<float*>(operator new(
                    static_cast<std::size_t>(compact_padded) * sizeof(float),
                    std::align_val_t(32))));
                for (std::size_t index = 0; index < compact_width; ++index) {
                    compact_r_f.get()[index] =
                        r_data_f.get()[reuse_plan.render_columns[index]];
                }
                for (int index = static_cast<int>(compact_width);
                     index < compact_padded; ++index) {
                    compact_r_f.get()[index] = r_data_f.get()[0];
                }
            } else {
                compact_r.reset(static_cast<double*>(operator new(
                    static_cast<std::size_t>(compact_padded) * sizeof(double),
                    std::align_val_t(32))));
                for (std::size_t index = 0; index < compact_width; ++index) {
                    compact_r.get()[index] =
                        r_data.get()[reuse_plan.render_columns[index]];
                }
                for (int index = static_cast<int>(compact_width);
                     index < compact_padded; ++index) {
                    compact_r.get()[index] = r_data.get()[0];
                }
            }
        }
        bool identity_columns = true;
        for (int col = 0; col < width; ++col) {
            if (reuse_plan.col_source[static_cast<std::size_t>(col)] != col) {
                identity_columns = false;
                break;
            }
        }
        const auto render_reuse_row = [&](int row_index) {
            if (is_cancelled()) {
                return;
            }
            const int old_row =
                reuse_plan.row_source[static_cast<std::size_t>(row_index)];
            if (old_row < 0) {
                render_tile(row_index, 0, width);
                return;
            }
            uint8_t* const target_color_row = targets.bgr != nullptr
                ? targets.bgr + static_cast<std::size_t>(row_index) * targets.bgr_stride
                : nullptr;
            uint8_t* const target_iter_row = targets.iterations != nullptr
                ? reinterpret_cast<uint8_t*>(targets.iterations) +
                      static_cast<std::size_t>(row_index) * targets.iterations_stride
                : nullptr;
            const uint8_t* const old_color_row =
                target_color_row != nullptr
                    ? previous->bgr +
                          static_cast<std::size_t>(old_row) * previous->bgr_stride
                    : nullptr;
            const uint8_t* const old_iter_row =
                target_iter_row != nullptr
                    ? reinterpret_cast<const uint8_t*>(previous->iterations) +
                          static_cast<std::size_t>(old_row) *
                              previous->iterations_stride
                    : nullptr;
            if (compact_width == 0) {
                if (identity_columns) {
                    if (target_color_row != nullptr) {
                        std::memcpy(target_color_row, old_color_row,
                                    static_cast<std::size_t>(width) * 3);
                    }
                    if (target_iter_row != nullptr) {
                        std::memcpy(target_iter_row, old_iter_row,
                                    static_cast<std::size_t>(width) * sizeof(std::int32_t));
                    }
                } else {
                    for (int col = 0; col < width; ++col) {
                        const int source_col =
                            reuse_plan.col_source[static_cast<std::size_t>(col)];
                        if (source_col < 0) {
                            continue;
                        }
                        if (target_color_row != nullptr) {
                            const uint8_t* const src =
                                old_color_row + static_cast<std::size_t>(source_col) * 3;
                            uint8_t* const dst =
                                target_color_row + static_cast<std::size_t>(col) * 3;
                            dst[0] = src[0];
                            dst[1] = src[1];
                            dst[2] = src[2];
                        }
                        if (target_iter_row != nullptr) {
                            reinterpret_cast<std::int32_t*>(target_iter_row)[col] =
                                reinterpret_cast<const std::int32_t*>(old_iter_row)[source_col];
                        }
                    }
                }
                return;
            }
            // Copy the reused pixels from the previous frame first. The kernel
            // then writes only the non-reused compact columns through
            // output_columns directly into this same target row.
            for (int col = 0; col < width; ++col) {
                const int source_col =
                    reuse_plan.col_source[static_cast<std::size_t>(col)];
                if (source_col < 0) {
                    continue;
                }
                if (target_color_row != nullptr) {
                    const uint8_t* const src =
                        old_color_row + static_cast<std::size_t>(source_col) * 3;
                    uint8_t* const dst =
                        target_color_row + static_cast<std::size_t>(col) * 3;
                    dst[0] = src[0];
                    dst[1] = src[1];
                    dst[2] = src[2];
                }
                if (target_iter_row != nullptr) {
                    reinterpret_cast<std::int32_t*>(target_iter_row)[col] =
                        reinterpret_cast<const std::int32_t*>(old_iter_row)[source_col];
                }
            }
            std::int32_t* const target_iterations =
                target_iter_row != nullptr
                    ? reinterpret_cast<std::int32_t*>(target_iter_row)
                    : nullptr;
            if (precision_ == Precision::Float32) {
                const RowContextF context{
                    compact_r_f.get(),
                    i_data_f.get()[row_index],
                    target_color_row,
                    0,
                    compact_padded,
                    max_iterations,
                    color_map.data(),
                    target_iterations,
                    0,
                    color_settings_.smooth,
                    output_columns.data(),
                };
                kernel_f32_(context);
            } else {
                const RowContext context{
                    compact_r.get(),
                    i_data.get()[row_index],
                    target_color_row,
                    0,
                    compact_padded,
                    max_iterations,
                    color_map.data(),
                    target_iterations,
                    0,
                    color_settings_.smooth,
                    output_columns.data(),
                };
                kernel_(context);
            }
        };
        if (schedule_ == Schedule::PerRow) {
            for (int row_index = 0; row_index < height && !is_cancelled(); ++row_index) {
                thread_pool.enqueue([this, &render_reuse_row, row_index]() {
                    if (!is_cancelled()) {
                        render_reuse_row(row_index);
                    }
                });
            }
            thread_pool.wait_all_idle();
        } else {
            std::atomic<int> next_row{0};
            const int workers = thread_pool.thread_count();
            for (int worker = 0; worker < workers; ++worker) {
                thread_pool.enqueue([&]() {
                    for (;;) {
                        if (is_cancelled()) {
                            return;
                        }
                        const int row_index =
                            next_row.fetch_add(1, std::memory_order_relaxed);
                        if (row_index >= height) {
                            return;
                        }
                        render_reuse_row(row_index);
                    }
                });
            }
            thread_pool.wait_all_idle();
        }
        color_output_ = image.data();
        color_step_ = static_cast<std::size_t>(width) * 3;
        iteration_output_ = nullptr;
        iteration_step_ = 0;
        record_last_render(RenderPath::DirectCpu, targets);
        return;
    }
    if (!use_perturbation && backend_ != nullptr && !backend_failed_) {
        const bool single = precision_ == Precision::Float32;
        const bool double_single = precision_ == Precision::DoubleSingle;
        const void* const i_base = single ? static_cast<const void*>(i_data_f.get())
                                          : static_cast<const void*>(i_data.get());
        const int rows_per_band = std::clamp(backend_->tile_rows(width, height), 1, height);
        bool backend_ok = true;
        for (int y = 0; y < height && !is_cancelled(); y += rows_per_band) {
            const int band_height = std::min(rows_per_band, height - y);
            const FrameJob job{
                .width = width,
                .height = band_height,
                .max_iterations = max_iterations,
                .float32 = single,
                .double_single = double_single,
                .r_data = single ? static_cast<const void*>(r_data_f.get())
                                 : static_cast<const void*>(r_data.get()),
                .i_data = single
                    ? static_cast<const void*>(static_cast<const float*>(i_base) + y)
                    : static_cast<const void*>(static_cast<const double*>(i_base) + y),
                .color_map = color_map.data(),
                .color = targets.bgr != nullptr
                    ? targets.bgr + static_cast<size_t>(y) * targets.bgr_stride
                    : nullptr,
                .color_stride = targets.bgr_stride,
                .iterations = targets.iterations != nullptr
                    ? reinterpret_cast<std::int32_t*>(
                          reinterpret_cast<std::uint8_t*>(targets.iterations) +
                          static_cast<size_t>(y) * targets.iterations_stride)
                    : nullptr,
                .iterations_stride = targets.iterations_stride,
                .smooth_color = color_settings_.smooth,
                .cancelled = &cancel_requested_
            };
            if (!backend_->render(job)) {
                backend_ok = false;
                break;
            }
        }
        if (backend_ok) {
            color_output_ = image.data();
            color_step_ = static_cast<size_t>(width) * 3;
            iteration_output_ = nullptr;
            iteration_step_ = 0;
            record_last_render(RenderPath::DirectGpu, targets);
            return;
        }
        backend_failed_ = true;
        backend_error_ = backend_->last_error();
        if (backend_error_.empty()) {
            backend_error_ = "GPU backend failed; falling back to the CPU";
        }
    }
    bool use_gpu_perturbation = gpu_perturbation_enabled_;
    if (use_perturbation && !use_gpu_perturbation && gpu_perturbation_auto_ &&
        backend_ != nullptr && backend_->supports_perturbation() &&
        backend_->supports_fp64()) {
        use_gpu_perturbation = auto_gpu_perturbation_preferred(
            backend_->measure_fp64_ratio(), requested_width, height);
    }
    if (use_perturbation && use_gpu_perturbation && backend_ != nullptr &&
        !perturbation_backend_failed_ &&
        backend_->supports_perturbation() && bla_table_ != nullptr &&
        std::string_view(perturbation_kernel_name_).starts_with("bla") &&
        !reference_orbit_->escaped &&
        reference_orbit_->size() > static_cast<std::size_t>(max_iterations) &&
        !bla_table_->entries.empty() &&
        bla_table_->offsets.size() == reference_orbit_->size() + 1) {
        const int rows_per_band = std::clamp(backend_->tile_rows(requested_width, height), 1, height);
        bool backend_ok = true;
        for (int y = 0; y < height && !is_cancelled(); y += rows_per_band) {
            const int band_height = std::min(rows_per_band, height - y);
            const PerturbationFrameJob job{
                .width = requested_width,
                .height = band_height,
                .frame_height = height,
                .first_row = y,
                .max_iterations = max_iterations,
                .reference_real = reference_orbit_->real.data(),
                .reference_imag = reference_orbit_->imag.data(),
                .reference_points = static_cast<int>(reference_orbit_->size()),
                .entries = bla_table_->entries.data(),
                .entry_count = static_cast<int>(bla_table_->entries.size()),
                .entry_offsets = bla_table_->offsets.data(),
                .sa = series_approximation_.get(),
                .secondary_orbits = reference_orbit_set_ != nullptr
                    ? reference_orbit_set_->secondary.data()
                    : nullptr,
                .secondary_orbit_count = secondary_reference_orbit_count(),
                .delta = delta,
                .color_map = color_map.data(),
                .color = targets.bgr != nullptr
                    ? targets.bgr + static_cast<size_t>(y) * targets.bgr_stride
                    : nullptr,
                .color_stride = targets.bgr_stride,
                .iterations = targets.iterations != nullptr
                    ? reinterpret_cast<std::int32_t*>(
                          reinterpret_cast<std::uint8_t*>(targets.iterations) +
                          static_cast<size_t>(y) * targets.iterations_stride)
                    : nullptr,
                .iterations_stride = targets.iterations_stride,
                .smooth_color = color_settings_.smooth,
                .cancelled = &cancel_requested_
            };
            if (!backend_->render_perturbation(job)) {
                backend_ok = false;
                break;
            }
        }
        if (backend_ok) {
            color_output_ = image.data();
            color_step_ = static_cast<size_t>(width) * 3;
            iteration_output_ = nullptr;
            iteration_step_ = 0;
            record_last_render(RenderPath::PerturbationGpu, targets);
            return;
        }
        perturbation_backend_failed_ = true;
        if (backend_error_.empty()) {
            backend_error_ = backend_->last_error();
            if (backend_error_.empty()) {
                backend_error_ = "GPU BLA backend failed; falling back to the CPU";
            }
        }
    }
    if (schedule_ == Schedule::PerRow) {
        for (int row_index = 0; row_index < height && !is_cancelled(); ++row_index) {
            thread_pool.enqueue([this, row_index]() {
                if (!is_cancelled()) {
                    render_tile(row_index, 0, width);
                }
            });
        }
        thread_pool.wait_all_idle();
    } else {
        // Row-based work stealing: the unit of work is one full row and workers
        // pull the next row from an atomic counter. Enqueuing only as many tasks
        // as there are workers removes the per-row enqueue overhead while
        // preserving the sequential row access pattern (good locality for r_data
        // and the image).
        std::atomic<int> next_row{0};
        const int workers = thread_pool.thread_count();
        for (int worker = 0; worker < workers; ++worker) {
            thread_pool.enqueue([this, &next_row]() {
                for (;;) {
                    if (is_cancelled()) {
                        return;
                    }
                    const int row_index = next_row.fetch_add(1, std::memory_order_relaxed);
                    if (row_index >= height) {
                        return;
                    }
                    render_tile(row_index, 0, width);
                }
            });
        }
        thread_pool.wait_all_idle();
    }
    color_output_ = image.data();
    color_step_ = static_cast<size_t>(width) * 3;
    iteration_output_ = nullptr;
    iteration_step_ = 0;
    record_last_render(use_perturbation ? RenderPath::PerturbationCpu
                                        : RenderPath::DirectCpu,
                       targets);
}

auto Mandelbrot::kernel_name() const -> const char* {
    return kernel_name_;
}

auto Mandelbrot::thread_count() const -> int {
    return thread_pool.thread_count();
}

auto Mandelbrot::set_kernel(const char* name) -> bool {
    const KernelSelection selection = find_kernel(name);
    if (selection.function == nullptr) {
        return false;
    }
    kernel_ = selection.function;
    kernel_f32_ = selection.function_f32;
    kernel_name_ = selection.name;
    ++render_generation_;
    return true;
}

auto Mandelbrot::set_perturbation_kernel(const char* name) -> bool {
    const PerturbationKernelSelection selection = find_perturbation_kernel(name);
    if (selection.function == nullptr) {
        return false;
    }
    perturbation_kernel_ = selection.function;
    perturbation_kernel_name_ = selection.name;
    ++render_generation_;
    return true;
}
