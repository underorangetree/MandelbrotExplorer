#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include "BlaTable.h"
#include "ColorPalette.h"
#include "ReferenceOrbit.h"
#include "SeriesApproximation.h"

// Everything a kernel needs to render one row of the image. The framework
// prepares this (coordinates, output pointers, color map) and the per-architecture
// kernel only owns the escape-time inner loop.
//
// Real is double for the default float64 path and float for the optional
// float32 path. The float32 kernels trade precision for roughly twice the SIMD
// lanes, so they are only suitable for shallow zooms.
template <typename Real>
struct RowContextT {
    const Real* r_data;                       // real parts, indexed by column
    Real ci;                                  // imaginary part of this row
    uint8_t* row_ptr;                         // start of the color output row (3 bytes per pixel)
    // x_begin and x_end must be a multiple of the kernel's block size: 32 for
    // AVX-512 float32 (two 16-wide chains), 16 for AVX-512 float64 and AVX2
    // float32, 8 for AVX2 float64 and NEON float32, 4 for NEON float64, any
    // value for the scalar kernels. The framework pads the width to 32 and
    // always renders whole rows, so this holds today; keep it in mind before
    // adding column tiling.
    int x_begin;                              // first column of the tile
    int x_end;                                // one past the last column of the tile
    int max_iterations;
    const std::array<uint8_t, 3>* color_map;  // length = max_iterations + 1
    // Optional iteration counts output (int32 per pixel, contiguous within the
    // row). At least one of row_ptr and iterations must be non-null; color_map
    // and row_ptr may be null when only the counts are requested.
    std::int32_t* iterations = nullptr;
    std::size_t iterations_step = 0;          // row stride in bytes, unused inside a row
    bool smooth_color = false;                // use the continuous smooth lookup
    // Optional frame-reuse scatter map: when non-null, logical compact index
    // `x` writes to output index output_columns[x] (negative entries skip the
    // write entirely). r_data and the iteration/color buffers are indexed by
    // the logical compact x, which lets reused rows render only the non-reused
    // columns while keeping the original kernel math.
    const int* output_columns = nullptr;
};

template <typename Real>
inline auto frame_output_index(const RowContextT<Real>& context, int logical) -> int {
    return context.output_columns == nullptr ? logical : context.output_columns[logical];
}

using RowContext = RowContextT<double>;
using RowContextF = RowContextT<float>;

using RowKernel = void (*)(const RowContext&);
using RowKernelF = void (*)(const RowContextF&);

// Everything the perturbation row loop needs. The reference orbit is stored as
// plain doubles around the full center; the row kernel computes the in-view
// pixel delta (plus the optional legacy center_low offset for manually built
// orbits) and iterates the perturbed orbit. Reference orbit must cover
// max_iterations.
struct PerturbationRowContext {
    const double* reference_real = nullptr;
    const double* reference_imag = nullptr;
    int reference_points = 0;
    int max_iterations = 0;
    int width = 0;                 // requested width (for centering)
    int height = 0;
    int row = 0;
    double delta = 0.0;
    double center_low_real = 0.0;
    double center_low_imag = 0.0;
    uint8_t* row_ptr = nullptr;
    std::int32_t* iterations = nullptr;
    const std::array<std::uint8_t, 3>* color_map = nullptr;
    int x_begin = 0;
    int x_end = 0;
    const mandelbrot::BlaTable* bla = nullptr;
    const mandelbrot::SeriesApproximation* sa = nullptr;
    // Optional secondary reference orbits for glitch rebasing. Offsets are
    // relative to the primary center.
    const mandelbrot::SecondaryReferenceOrbit* secondary_orbits = nullptr;
    int secondary_orbit_count = 0;
    bool smooth_color = false;
};

using PerturbationRowKernel = void (*)(const PerturbationRowContext&);

struct PerturbationKernelSelection {
    PerturbationRowKernel function = nullptr;
    const char* name = nullptr;
};

void render_row_perturbation_scalar(const PerturbationRowContext& context);
void render_row_perturbation_bla(const PerturbationRowContext& context);
#if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
void render_row_perturbation_avx2(const PerturbationRowContext& context);
void render_row_perturbation_bla_avx2(const PerturbationRowContext& context);
void render_row_perturbation_bla_avx512(const PerturbationRowContext& context);
#elif defined(__aarch64__)
void render_row_perturbation_bla_neon(const PerturbationRowContext& context);
#endif

// Runtime perturbation dispatch. "auto" picks AVX2+FMA when available, then
// scalar; "avx2" requires AVX2+FMA; "scalar" is always available. "bla" picks
// the AVX2 BLA kernel on x86, NEON BLA on AArch64, and scalar BLA otherwise;
// AVX-512 BLA is opt-in via "bla-avx512" because its wider lane group is more
// conservative about committing blocks. "bla-scalar"/"bla-avx2"/"bla-avx512"/
// "bla-neon" force a specific BLA kernel.
[[nodiscard]] auto select_perturbation_kernel() -> PerturbationKernelSelection;
[[nodiscard]] auto find_perturbation_kernel(const char* name) -> PerturbationKernelSelection;

struct KernelSelection {
    RowKernel function = nullptr;
    RowKernelF function_f32 = nullptr;
    const char* name = nullptr;
};

void render_row_scalar(const RowContext& context);
void render_row_scalar_f32(const RowContextF& context);
#if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
void render_row_avx2(const RowContext& context);
void render_row_avx2_f32(const RowContextF& context);
void render_row_avx512(const RowContext& context);
void render_row_avx512_f32(const RowContextF& context);
#elif defined(__aarch64__)
void render_row_neon(const RowContext& context);
void render_row_neon_f32(const RowContextF& context);
#endif

// Picks the best kernel available for the CPU executing this process. The
// returned selection always provides both the float64 and float32 entry points.
[[nodiscard]] auto select_kernel() -> KernelSelection;

// Returns the named kernel if it exists in this build and the CPU supports it;
// otherwise returns a selection with null function pointers.
[[nodiscard]] auto find_kernel(const char* name) -> KernelSelection;
