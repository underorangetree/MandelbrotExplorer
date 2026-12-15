#include "PreviewImageExport.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "MandelbrotLimits.h"
#include "ProgressiveRenderer.h"

namespace mandelbrot_preview {
namespace {

auto lowercase_extension(const std::string& path) -> std::string {
    const std::size_t slash = path.find_last_of("/\\");
    const std::size_t dot = path.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
        return {};
    }
    std::string extension = path.substr(dot);
    for (char& character : extension) {
        character = static_cast<char>(
            std::tolower(static_cast<unsigned char>(character)));
    }
    return extension;
}

auto validate_frame(const std::uint8_t* rgb, int width, int height,
                    std::size_t rgb_stride, std::string& error) -> bool {
    if (width <= 0 || height <= 0 || width > 65535 || height > 65535) {
        error = "unsupported image dimensions";
        return false;
    }
    if (rgb == nullptr) {
        error = "image buffer must not be null";
        return false;
    }
    const std::size_t row_bytes = static_cast<std::size_t>(width) * 3;
    if (rgb_stride < row_bytes) {
        error = "image row stride is smaller than the row width";
        return false;
    }
    return true;
}

void append_u32_be(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>(value & 0xFFu));
}

void put_u16_le(std::uint8_t* out, std::uint16_t value) {
    out[0] = static_cast<std::uint8_t>(value & 0xFFu);
    out[1] = static_cast<std::uint8_t>((value >> 8) & 0xFFu);
}

void put_u32_le(std::uint8_t* out, std::uint32_t value) {
    out[0] = static_cast<std::uint8_t>(value & 0xFFu);
    out[1] = static_cast<std::uint8_t>((value >> 8) & 0xFFu);
    out[2] = static_cast<std::uint8_t>((value >> 16) & 0xFFu);
    out[3] = static_cast<std::uint8_t>((value >> 24) & 0xFFu);
}

auto crc32_table() -> const std::array<std::uint32_t, 256>& {
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> values{};
        for (std::uint32_t index = 0; index < values.size(); ++index) {
            std::uint32_t value = index;
            for (int bit = 0; bit < 8; ++bit) {
                value = (value & 1u) != 0u ? (0xEDB88320u ^ (value >> 1)) : (value >> 1);
            }
            values[index] = value;
        }
        return values;
    }();
    return table;
}

auto crc32_update(std::uint32_t crc, const std::uint8_t* data, std::size_t size)
    -> std::uint32_t {
    const auto& table = crc32_table();
    for (std::size_t index = 0; index < size; ++index) {
        crc = table[(crc ^ data[index]) & 0xFFu] ^ (crc >> 8);
    }
    return crc;
}

void append_chunk(std::vector<std::uint8_t>& out, const char* tag,
                  const std::uint8_t* data, std::size_t size) {
    append_u32_be(out, static_cast<std::uint32_t>(size));
    out.insert(out.end(), tag, tag + 4);
    if (size > 0) {
        out.insert(out.end(), data, data + size);
    }
    std::uint32_t crc = 0xFFFFFFFFu;
    crc = crc32_update(crc, reinterpret_cast<const std::uint8_t*>(tag), 4);
    if (size > 0) {
        crc = crc32_update(crc, data, size);
    }
    append_u32_be(out, crc ^ 0xFFFFFFFFu);
}

auto adler32(const std::uint8_t* data, std::size_t size) -> std::uint32_t {
    constexpr std::uint64_t modulus = 65521u;
    std::uint64_t a = 1;
    std::uint64_t b = 0;
    std::size_t offset = 0;
    while (offset < size) {
        const std::size_t chunk = std::min<std::size_t>(5552, size - offset);
        for (std::size_t index = 0; index < chunk; ++index) {
            a += data[offset + index];
            b += a;
        }
        a %= modulus;
        b %= modulus;
        offset += chunk;
    }
    return static_cast<std::uint32_t>((b << 16) | a);
}

auto write_file_bytes(const std::string& path, const std::uint8_t* data,
                      std::size_t size, std::string& error) -> bool {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        error = "could not open image file for write: " + path;
        return false;
    }
    file.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    if (!file) {
        error = "could not write image file: " + path;
        return false;
    }
    return true;
}

auto write_png(const std::string& path, const std::uint8_t* rgb, int width, int height,
               std::size_t rgb_stride, std::string& error) -> bool {
    const std::size_t row_bytes = static_cast<std::size_t>(width) * 3;
    const std::size_t raw_row = row_bytes + 1;
    const std::size_t raw_size = raw_row * static_cast<std::size_t>(height);
    if (raw_size > std::numeric_limits<std::uint32_t>::max() / 2u) {
        error = "image is too large for the built-in PNG writer";
        return false;
    }
    std::vector<std::uint8_t> raw(raw_size, 0);
    for (int y = 0; y < height; ++y) {
        std::uint8_t* destination = raw.data() + static_cast<std::size_t>(y) * raw_row;
        destination[0] = 0; // filter type 0 (None)
        std::memcpy(destination + 1,
                    rgb + static_cast<std::size_t>(y) * rgb_stride, row_bytes);
    }

    // zlib stream containing stored (uncompressed) deflate blocks.
    std::vector<std::uint8_t> zlib;
    zlib.reserve(raw_size + (raw_size / 65535u + 1u) * 5u + 16u);
    zlib.push_back(0x78);
    zlib.push_back(0x01);
    std::size_t offset = 0;
    while (offset < raw_size) {
        const std::size_t block = std::min<std::size_t>(65535u, raw_size - offset);
        const bool final_block = offset + block == raw_size;
        zlib.push_back(final_block ? 0x01 : 0x00);
        zlib.push_back(static_cast<std::uint8_t>(block & 0xFFu));
        zlib.push_back(static_cast<std::uint8_t>((block >> 8) & 0xFFu));
        const std::uint16_t complement = static_cast<std::uint16_t>(~block);
        zlib.push_back(static_cast<std::uint8_t>(complement & 0xFFu));
        zlib.push_back(static_cast<std::uint8_t>((complement >> 8) & 0xFFu));
        zlib.insert(zlib.end(), raw.begin() + static_cast<std::ptrdiff_t>(offset),
                    raw.begin() + static_cast<std::ptrdiff_t>(offset + block));
        offset += block;
    }
    append_u32_be(zlib, adler32(raw.data(), raw.size()));

    std::vector<std::uint8_t> png;
    png.reserve(zlib.size() + 128);
    constexpr std::array<std::uint8_t, 8> signature = {0x89, 0x50, 0x4E, 0x47,
                                                       0x0D, 0x0A, 0x1A, 0x0A};
    png.insert(png.end(), signature.begin(), signature.end());
    std::array<std::uint8_t, 13> ihdr{};
    ihdr[0] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(width) >> 24) & 0xFFu);
    ihdr[1] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(width) >> 16) & 0xFFu);
    ihdr[2] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(width) >> 8) & 0xFFu);
    ihdr[3] = static_cast<std::uint8_t>(static_cast<std::uint32_t>(width) & 0xFFu);
    ihdr[4] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(height) >> 24) & 0xFFu);
    ihdr[5] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(height) >> 16) & 0xFFu);
    ihdr[6] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(height) >> 8) & 0xFFu);
    ihdr[7] = static_cast<std::uint8_t>(static_cast<std::uint32_t>(height) & 0xFFu);
    ihdr[8] = 8; // bit depth
    ihdr[9] = 2; // color type: truecolor RGB
    ihdr[10] = 0;
    ihdr[11] = 0;
    ihdr[12] = 0;
    append_chunk(png, "IHDR", ihdr.data(), ihdr.size());
    append_chunk(png, "IDAT", zlib.data(), zlib.size());
    append_chunk(png, "IEND", nullptr, 0);
    return write_file_bytes(path, png.data(), png.size(), error);
}

auto write_bmp(const std::string& path, const std::uint8_t* rgb, int width, int height,
               std::size_t rgb_stride, std::string& error) -> bool {
    const std::size_t row_size = (static_cast<std::size_t>(width) * 3u + 3u) & ~std::size_t{3};
    const std::uint64_t image_size = static_cast<std::uint64_t>(row_size) *
                                     static_cast<std::uint64_t>(height);
    if (image_size + 54u > std::numeric_limits<std::uint32_t>::max()) {
        error = "image is too large for the built-in BMP writer";
        return false;
    }
    std::array<std::uint8_t, 54> header{};
    header[0] = 'B';
    header[1] = 'M';
    put_u32_le(header.data() + 2, static_cast<std::uint32_t>(54u + image_size));
    put_u32_le(header.data() + 10, 54u);
    put_u32_le(header.data() + 14, 40u);
    put_u32_le(header.data() + 18, static_cast<std::uint32_t>(width));
    put_u32_le(header.data() + 22, static_cast<std::uint32_t>(height));
    put_u16_le(header.data() + 26, 1u);
    put_u16_le(header.data() + 28, 24u);
    put_u32_le(header.data() + 34, static_cast<std::uint32_t>(image_size));
    put_u32_le(header.data() + 38, 2835u);
    put_u32_le(header.data() + 42, 2835u);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        error = "could not open image file for write: " + path;
        return false;
    }
    file.write(reinterpret_cast<const char*>(header.data()),
               static_cast<std::streamsize>(header.size()));
    std::vector<std::uint8_t> row(row_size, 0);
    for (int y = height - 1; y >= 0; --y) {
        const std::uint8_t* source = rgb + static_cast<std::size_t>(y) * rgb_stride;
        for (int x = 0; x < width; ++x) {
            row[static_cast<std::size_t>(x) * 3u] = source[static_cast<std::size_t>(x) * 3u + 2u];
            row[static_cast<std::size_t>(x) * 3u + 1u] =
                source[static_cast<std::size_t>(x) * 3u + 1u];
            row[static_cast<std::size_t>(x) * 3u + 2u] =
                source[static_cast<std::size_t>(x) * 3u];
        }
        file.write(reinterpret_cast<const char*>(row.data()),
                   static_cast<std::streamsize>(row.size()));
    }
    if (!file) {
        error = "could not write image file: " + path;
        return false;
    }
    return true;
}

} // namespace

auto write_preview_frame_image(const std::string& path, const std::uint8_t* rgb,
                               int width, int height, std::size_t rgb_stride,
                               std::string& error) -> bool {
    error.clear();
    if (path.empty()) {
        error = "image output path must not be empty";
        return false;
    }
    if (!validate_frame(rgb, width, height, rgb_stride, error)) {
        return false;
    }
    const std::string extension = lowercase_extension(path);
    if (extension == ".bmp") {
        return write_bmp(path, rgb, width, height, rgb_stride, error);
    }
    if (extension == ".png" || extension.empty()) {
        return write_png(path, rgb, width, height, rgb_stride, error);
    }
    error = "unsupported image extension (use .png or .bmp): " + path;
    return false;
}

ImageExporter::ImageExporter() = default;

ImageExporter::~ImageExporter() {
    stop();
}

auto ImageExporter::running() const -> bool {
    return running_.load(std::memory_order_relaxed);
}

auto ImageExporter::progress() const -> ImageExportProgress {
    std::lock_guard<std::mutex> lock(progress_mutex_);
    return progress_;
}

void ImageExporter::set_progress(ImageExportProgress progress) {
    std::lock_guard<std::mutex> lock(progress_mutex_);
    progress_ = std::move(progress);
}

auto ImageExporter::start(const RenderSettings& settings, double zoom, double center_x,
                          double center_y, const std::string& center_x_text,
                          const std::string& center_y_text,
                          const std::string& output_path, std::string& error) -> bool {
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true)) {
        error = "an image export is already running";
        return false;
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    if (output_path.empty()) {
        error = "output path must not be empty";
        running_.store(false);
        return false;
    }
    if (!std::isfinite(zoom) || !(zoom > 0.0) || !std::isfinite(center_x) ||
        !std::isfinite(center_y)) {
        error = "invalid view for image export";
        running_.store(false);
        return false;
    }
    if (settings.width < mandelbrot::min_dimension ||
        settings.height < mandelbrot::min_dimension ||
        settings.width > mandelbrot::max_dimension ||
        settings.height > mandelbrot::max_dimension) {
        error = "invalid export resolution";
        running_.store(false);
        return false;
    }
    if (settings.max_iterations < mandelbrot::min_iteration_count ||
        settings.max_iterations > mandelbrot::max_iteration_count) {
        error = "invalid max iterations";
        running_.store(false);
        return false;
    }
    if (settings.threads < 0 || settings.threads > mandelbrot::max_thread_count) {
        error = "invalid thread count";
        running_.store(false);
        return false;
    }
    std::string x_text = center_x_text;
    std::string y_text = center_y_text;
    char buffer[64];
    if (x_text.empty()) {
        std::snprintf(buffer, sizeof(buffer), "%.17g", center_x);
        x_text = buffer;
    }
    if (y_text.empty()) {
        std::snprintf(buffer, sizeof(buffer), "%.17g", center_y);
        y_text = buffer;
    }
    cancel_requested_.store(false, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(progress_mutex_);
        progress_ = {};
        progress_.state = ImageExportState::Running;
        progress_.output_path = output_path;
        progress_.message = "Rendering frame image...";
    }
    worker_ = std::thread([this, settings, zoom, center_x, center_y, x_text, y_text,
                           output_path]() mutable {
        run(settings, zoom, center_x, center_y, std::move(x_text), std::move(y_text),
            output_path);
    });
    return true;
}

void ImageExporter::cancel() {
    cancel_requested_.store(true, std::memory_order_relaxed);
}

void ImageExporter::stop() {
    cancel();
    if (worker_.joinable()) {
        worker_.join();
    }
    running_.store(false, std::memory_order_relaxed);
}

void ImageExporter::run(RenderSettings settings, double zoom, double center_x,
                        double center_y, std::string center_x_text,
                        std::string center_y_text, std::string output_path) {
    auto report = [this, output_path](ImageExportState state, const std::string& message) {
        ImageExportProgress progress;
        progress.state = state;
        progress.message = message;
        progress.output_path = output_path;
        set_progress(std::move(progress));
    };
    try {
        ProgressiveRenderer renderer;
        PreviewView view;
        view.zoom = zoom;
        view.center_x = center_x;
        view.center_y = center_y;
        view.center_x_text = std::move(center_x_text);
        view.center_y_text = std::move(center_y_text);
        view.orbit_max_zoom = zoom;
        view.interactive = false;
        const std::uint64_t revision = renderer.set_request(settings, view, false, false);
        PreviewFrame frame;
        bool finished = false;
        while (!cancel_requested_.load(std::memory_order_relaxed)) {
            if (renderer.wait_for_final(revision, frame, std::chrono::milliseconds(50))) {
                finished = true;
                break;
            }
        }
        renderer.stop();
        if (!finished || cancel_requested_.load(std::memory_order_relaxed)) {
            report(cancel_requested_.load(std::memory_order_relaxed)
                       ? ImageExportState::Cancelled
                       : ImageExportState::Failed,
                   cancel_requested_.load(std::memory_order_relaxed)
                       ? "Image export cancelled"
                       : "Image render did not produce a final frame");
        } else if (!frame.final || frame.rgb.empty()) {
            report(ImageExportState::Failed, "Image render did not produce a final frame");
        } else {
            std::string image_error;
            if (!write_preview_frame_image(output_path, frame.rgb.data(), frame.width,
                                           frame.height,
                                           static_cast<std::size_t>(frame.width) * 3u,
                                           image_error)) {
                report(ImageExportState::Failed, image_error);
            } else {
                report(ImageExportState::Completed, "Saved image to " + output_path);
            }
        }
    } catch (const std::exception& error) {
        report(ImageExportState::Failed, error.what());
    } catch (...) {
        report(ImageExportState::Failed, "unknown image export error");
    }
    running_.store(false, std::memory_order_relaxed);
}

} // namespace mandelbrot_preview
