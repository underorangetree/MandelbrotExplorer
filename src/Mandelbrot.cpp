#include "Mandelbrot.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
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
    setView(zoom, offset_x, offset_y);
    rebuild_color_map();
}

void Mandelbrot::rebuild_color_map() {
    color_map.clear();
    color_map.reserve(static_cast<size_t>(max_iterations) + 1);
    const float iter_scale = 4.0F;
    const float min_kelvin = 100.0F;
    const float max_kelvin = 6000.0F;
    for (int iter = 0; iter < max_iterations; ++iter) {
        const float kelvin = std::min(min_kelvin + (iter_scale * static_cast<float>(iter)), max_kelvin);
        auto clamp = [](float value) -> uint8_t {
            return static_cast<uint8_t>(std::clamp(value, 0.0F, 255.0F));
        };
        const float b = 51 * iter_scale * kelvin * (kelvin - 2000) / 800 / max_kelvin;
        const float g = 51 * iter_scale * kelvin * (kelvin - 500) / 1100 / max_kelvin;
        const float r = 255 * iter_scale * kelvin / max_kelvin;
        if (pixel_order_ == PixelOrder::Rgb) {
            color_map.push_back({clamp(r), clamp(g), clamp(b)});
        } else {
            color_map.push_back({clamp(b), clamp(g), clamp(r)});
        }
    }
    color_map.push_back({0, 0, 0});
}

void Mandelbrot::set_pixel_order(PixelOrder order) {
    if (pixel_order_ == order) {
        return;
    }
    pixel_order_ = order;
    rebuild_color_map();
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
    const int orbit_points = static_cast<int>(orbit.size());
    const double row_offset = (row_index - (height / 2)) * delta;
    const double center_real = orbit_points >= 2 ? orbit.real[1] : orbit.center_high_real;
    const double center_imag = orbit_points >= 2 ? orbit.imag[1] : orbit.center_high_imag;
    uint8_t* const row_color = color_output_ != nullptr
        ? color_output_ + (static_cast<size_t>(row_index) * color_step_)
        : nullptr;
    std::int32_t* const row_iterations = iteration_output_ != nullptr
        ? reinterpret_cast<std::int32_t*>(
              iteration_output_ + (static_cast<size_t>(row_index) * iteration_step_))
        : nullptr;

    for (int col = x_begin; col < x_end; ++col) {
        const double delta_real = orbit.center_low_real + ((col - (requested_width / 2)) * delta);
        const double delta_imag = orbit.center_low_imag + row_offset;
        double dzr = 0.0;
        double dzi = 0.0;
        int iter = 0;

        while (iter < max_iterations) {
            const double zr = orbit.real[iter] + dzr;
            const double zi = orbit.imag[iter] + dzi;
            if ((zr * zr) + (zi * zi) >= 4.0) {
                break;
            }

            if (iter + 1 >= orbit_points) {
                // No Z_{n+1} is stored; switch to direct double iteration
                // starting at the current absolute position.
                const double cr = center_real + delta_real;
                const double ci = center_imag + delta_imag;
                double next_zr = zr;
                double next_zi = zi;
                while (iter < max_iterations && (next_zr * next_zr) + (next_zi * next_zi) < 4.0) {
                    const double zr2 = next_zr * next_zr;
                    const double zi2 = next_zi * next_zi;
                    next_zi = (2.0 * next_zr * next_zi) + ci;
                    next_zr = zr2 - zi2 + cr;
                    ++iter;
                }
                break;
            }

            const double two_zr = 2.0 * orbit.real[iter];
            const double two_zi = 2.0 * orbit.imag[iter];
            double next_dzr = std::fma(two_zr, dzr, delta_real);
            next_dzr = std::fma(-two_zi, dzi, next_dzr);
            next_dzr = std::fma(dzr, dzr, next_dzr);
            next_dzr = std::fma(-dzi, dzi, next_dzr);
            double next_dzi = std::fma(two_zr, dzi, delta_imag);
            next_dzi = std::fma(two_zi, dzr, next_dzi);
            next_dzi = std::fma(2.0 * dzr, dzi, next_dzi);
            dzr = next_dzr;
            dzi = next_dzi;
            ++iter;
        }

        if (row_iterations != nullptr) {
            row_iterations[col] = iter;
        }
        if (row_color != nullptr) {
            uint8_t* const pixel_ptr = row_color + (col * 3);
            pixel_ptr[0] = color_map[iter][0];
            pixel_ptr[1] = color_map[iter][1];
            pixel_ptr[2] = color_map[iter][2];
        }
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
            iteration_step_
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
            iteration_step_
        };
        kernel_(context);
    }
}

auto Mandelbrot::generate() -> const uint8_t* {
    generate_frame({.bgr=image.data(), .bgr_stride=static_cast<size_t>(width) * 3});
    return image.data();
}

auto Mandelbrot::generate_into(uint8_t* buffer, std::size_t stride) -> void {
    generate_frame({.bgr=buffer, .bgr_stride=stride});
}

auto Mandelbrot::generate_frame(const FrameTargets& targets) -> void {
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
    if (!use_perturbation && backend_ != nullptr && !backend_failed_) {
        const bool single = precision_ == Precision::Float32;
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
            return;
        }
        backend_failed_ = true;
        backend_error_ = backend_->last_error();
        if (backend_error_.empty()) {
            backend_error_ = "GPU backend failed; falling back to the CPU";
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
    return true;
}
