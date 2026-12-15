#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include "RenderSettings.h"

namespace mandelbrot_preview {

// Writes an RGB8 frame to a PNG (default) or 24-bit BMP file selected by the
// path extension. PNG uses stored deflate blocks so the dependency-free
// preview core can export images without OpenCV or an image codec library.
auto write_preview_frame_image(const std::string& path, const std::uint8_t* rgb,
                               int width, int height, std::size_t rgb_stride,
                               std::string& error) -> bool;

enum class ImageExportState {
    Idle,
    Running,
    Completed,
    Failed,
    Cancelled,
};

struct ImageExportProgress {
    ImageExportState state = ImageExportState::Idle;
    std::string message;
    std::string output_path;
};

// Background single-frame renderer/exporter for the preview window. The frame
// is rendered at settings.width x settings.height using the normal
// ProgressiveRenderer/HP/BLA/SA/GPU policy and then written with
// write_preview_frame_image().
class ImageExporter {
public:
    ImageExporter();
    ~ImageExporter();
    ImageExporter(const ImageExporter&) = delete;
    auto operator=(const ImageExporter&) -> ImageExporter& = delete;

    auto start(const RenderSettings& settings, double zoom, double center_x,
               double center_y, const std::string& center_x_text,
               const std::string& center_y_text, const std::string& output_path,
               std::string& error) -> bool;
    void cancel();
    void stop();
    [[nodiscard]] auto running() const -> bool;
    [[nodiscard]] auto progress() const -> ImageExportProgress;

private:
    void run(RenderSettings settings, double zoom, double center_x, double center_y,
             std::string center_x_text, std::string center_y_text,
             std::string output_path);
    void set_progress(ImageExportProgress progress);

    mutable std::mutex progress_mutex_;
    ImageExportProgress progress_;
    std::atomic<bool> cancel_requested_{false};
    std::atomic<bool> running_{false};
    std::thread worker_;
};

} // namespace mandelbrot_preview
