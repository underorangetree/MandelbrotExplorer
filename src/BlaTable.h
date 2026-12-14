#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>
#include "ReferenceOrbit.h"

namespace mandelbrot {

// One bivariate-linear approximation block:
//   z_{start+length} ~= A * z_start + B * c
// valid while |z_start| < radius (for the c_max used when building).
struct BlaEntry {
    int start = 0;
    int length = 0;
    double a_real = 0.0;
    double a_imag = 0.0;
    double b_real = 0.0;
    double b_imag = 0.0;
    double radius = 0.0;
};

struct BlaTable {
    std::vector<std::vector<BlaEntry>> by_start;
    // Flattened GPU-friendly view: entries for start n are
    // [offsets[n], offsets[n + 1]). Entries are stored in the same
    // longest-first order as by_start[n].
    std::vector<BlaEntry> entries;
    std::vector<std::int32_t> offsets;
    int max_length = 0;
};

// Builds an O(reference_points) BLA table. `c_max` is the largest |delta c| in
// the view and `epsilon` controls how strongly non-linear terms are bounded.
auto build_bla_table(const ReferenceOrbit& orbit, double c_max, double epsilon)
    -> std::shared_ptr<BlaTable>;

} // namespace mandelbrot
