#pragma once
#include <string>

namespace mandelbrot_preview {

// Headless smoke test of the preview controller, progressive renderer,
// interaction, animation controls and deep-precision policy. Used by
// MandelbrotExplorerPreview --selftest and the preview test suite; returns
// false with a diagnostic in `error` on the first failed claim.
auto run_preview_selftest(std::string& error) -> bool;

} // namespace mandelbrot_preview
