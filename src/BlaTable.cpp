#include "BlaTable.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

namespace mandelbrot {
namespace {

struct Complex {
    double real = 0.0;
    double imag = 0.0;
};

auto operator*(Complex a, Complex b) -> Complex {
    return {a.real * b.real - a.imag * b.imag, a.real * b.imag + a.imag * b.real};
}

auto operator+(Complex a, Complex b) -> Complex {
    return {a.real + b.real, a.imag + b.imag};
}

auto magnitude(Complex value) -> double {
    return std::sqrt((value.real * value.real) + (value.imag * value.imag));
}

} // namespace

auto build_bla_table(const ReferenceOrbit& orbit, double c_max, double epsilon)
    -> std::shared_ptr<BlaTable> {
    auto table = std::make_shared<BlaTable>();
    const int points = static_cast<int>(orbit.size());
    if (points <= 1 || !(c_max >= 0.0) || !(epsilon > 0.0)) {
        return table;
    }
    table->by_start.resize(static_cast<std::size_t>(points));

    // Level 0: single perturbation steps z -> 2 Z z + z^2 + c. The linear
    // approximation ignores z^2, valid for |z| << |2Z|; c_max covers the
    // per-pixel c term.
    std::vector<BlaEntry> current;
    current.reserve(static_cast<std::size_t>(points));
    for (int n = 1; n < points; ++n) {
        const Complex z{orbit.real[n], orbit.imag[n]};
        const Complex a{2.0 * z.real, 2.0 * z.imag};
        const double radius = std::max(0.0, (epsilon * magnitude(a)) - c_max);
        if (radius > 0.0) {
            current.push_back({.start=n,
                               .length=1,
                               .a_real=a.real,
                               .a_imag=a.imag,
                               .b_real=1.0,
                               .b_imag=0.0,
                               .radius=radius});
        }
    }

    while (current.size() >= 2) {
        std::vector<BlaEntry> next;
        next.reserve(current.size() / 2);
        for (std::size_t index = 0; index + 1 < current.size(); index += 2) {
            const BlaEntry& x = current[index];
            const BlaEntry& y = current[index + 1];
            if (x.start + x.length != y.start) {
                continue;
            }
            const Complex ax{x.a_real, x.a_imag};
            const Complex bx{x.b_real, x.b_imag};
            const Complex ay{y.a_real, y.a_imag};
            const Complex by{y.b_real, y.b_imag};
            const double ax_magnitude = magnitude(ax);
            if (!(ax_magnitude > 0.0)) {
                continue;
            }
            const Complex a = ay * ax;
            const Complex b = (ay * bx) + by;
            const double radius = std::max(
                0.0, std::min(x.radius, (y.radius - (magnitude(bx) * c_max)) / ax_magnitude));
            if (!(radius > 0.0)) {
                continue;
            }
            const BlaEntry merged{
                .start = x.start,
                .length = x.length + y.length,
                .a_real = a.real,
                .a_imag = a.imag,
                .b_real = b.real,
                .b_imag = b.imag,
                .radius = radius,
            };
            table->max_length = std::max(table->max_length, merged.length);
            table->by_start[static_cast<std::size_t>(merged.start)].push_back(merged);
            next.push_back(merged);
        }
        current = std::move(next);
    }

    for (auto& entries : table->by_start) {
        std::sort(entries.begin(), entries.end(), [](const BlaEntry& a, const BlaEntry& b) {
            return a.length > b.length;
        });
    }
    table->offsets.resize(static_cast<std::size_t>(points) + 1);
    table->entries.clear();
    for (int start = 0; start < points; ++start) {
        table->offsets[static_cast<std::size_t>(start)] =
            static_cast<std::int32_t>(table->entries.size());
        const auto& entries = table->by_start[static_cast<std::size_t>(start)];
        table->entries.insert(table->entries.end(), entries.begin(), entries.end());
    }
    table->offsets[static_cast<std::size_t>(points)] =
        static_cast<std::int32_t>(table->entries.size());
    return table;
}

} // namespace mandelbrot
