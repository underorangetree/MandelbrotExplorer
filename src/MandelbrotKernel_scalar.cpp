#include <array>
#include <cmath>
#include <cstdint>
#include "MandelbrotKernel.h"

namespace {

// The arithmetic below intentionally mirrors the SIMD kernels operation for
// operation (same FMA usage, same association, same "< 4" escape test) so that
// the scalar kernel is a bit-exact reference for the vectorized ones. The
// float32 instantiation mirrors the float32 SIMD kernels the same way.
template <typename Real>
void render_row_scalar_impl(const RowContextT<Real>& context) {
    const Real ci = context.ci;
    const Real y2 = ci * ci;
    const Real y2_over_4 = y2 * static_cast<Real>(0.25);
    std::int32_t* const iterations = context.iterations;
    const bool smooth = context.smooth_color && context.row_ptr != nullptr;
    for (int col = context.x_begin; col < context.x_end; ++col) {
        const Real cr = context.r_data[col];
        const Real xq = cr - static_cast<Real>(0.25);
        const Real q = std::fma(xq, xq, y2);
        const Real xp1 = cr + static_cast<Real>(1.0);
        const bool in_cardioid = q * (q + xq) <= y2_over_4;
        const bool in_bulb = std::fma(xp1, xp1, y2) <= static_cast<Real>(1.0 / 16.0);
        int iter = 0;
        Real escape_r2 = static_cast<Real>(0.0);
        if (in_cardioid || in_bulb) {
            iter = context.max_iterations;
        } else {
            Real r = static_cast<Real>(0.0), i = static_cast<Real>(0.0);
            Real ri = static_cast<Real>(0.0);
            Real r2 = static_cast<Real>(0.0), i2 = static_cast<Real>(0.0);
            while (r2 + i2 < static_cast<Real>(4.0) && iter < context.max_iterations) {
                i = std::fma(static_cast<Real>(2.0), ri, ci);
                r = r2 + (cr - i2);
                i2 = i * i;
                r2 = r * r;
                ri = r * i;
                ++iter;
            }
            escape_r2 = r2 + i2;
        }
        const int output_col = frame_output_index(context, col);
        if (iterations != nullptr && output_col >= 0) {
            iterations[output_col] = iter;
        }
        if (context.row_ptr != nullptr && output_col >= 0) {
            uint8_t* const pixel_ptr = context.row_ptr + (output_col * 3);
            mandelbrot::write_pixel_color(pixel_ptr, context.color_map,
                                          context.max_iterations, iter,
                                          static_cast<double>(escape_r2), smooth);
        }
    }
}

} // namespace

void render_row_scalar(const RowContext& context) {
    render_row_scalar_impl(context);
}

void render_row_scalar_f32(const RowContextF& context) {
    render_row_scalar_impl(context);
}
