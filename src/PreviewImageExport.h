#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace mandelbrot_preview {

// Writes an RGB8 frame to a PNG (default) or 24-bit BMP file selected by the
// path extension. PNG uses stored deflate blocks so the dependency-free
// preview core can export images without OpenCV or an image codec library.
auto write_preview_frame_image(const std::string& path, const std::uint8_t* rgb,
                               int width, int height, std::size_t rgb_stride,
                               std::string& error) -> bool;

} // namespace mandelbrot_preview
