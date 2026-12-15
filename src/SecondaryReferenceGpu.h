#pragma once

namespace mandelbrot {

// Flattened point for GPU secondary reference orbits (matches GLSL std430 and
// CUDA struct layouts).
struct SecondaryReferencePointGpu {
    double real = 0.0;
    double imag = 0.0;
};

// Metadata for one secondary reference: center offset relative to the primary
// center, base index into the flattened point array, and point count.
struct SecondaryReferenceInfoGpu {
    double offset_real = 0.0;
    double offset_imag = 0.0;
    int base = 0;
    int points = 0;
};

static_assert(sizeof(SecondaryReferencePointGpu) == 16,
              "SecondaryReferencePointGpu layout must match the GPU shaders/kernels");
static_assert(sizeof(SecondaryReferenceInfoGpu) == 24,
              "SecondaryReferenceInfoGpu layout must match the GPU shaders/kernels");

} // namespace mandelbrot
