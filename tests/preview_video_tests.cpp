#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>
#include <opencv2/videoio.hpp>
#include "PreviewVideoExport.h"
#include "RenderSettings.h"

namespace {

using namespace mandelbrot_preview;
using namespace std::chrono_literals;

auto file_size(const std::string& path) -> long {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        return -1;
    }
    std::fseek(file, 0, SEEK_END);
    const long size = std::ftell(file);
    std::fclose(file);
    return size;
}

} // namespace

auto main() -> int {
    RenderSettings settings;
    // Keep both dimensions >= 64 and square: the Windows Media Foundation
    // backend can open a writer for smaller dimensions but then emit a 0-byte
    // file when the encoder rejects the frame size.
    settings.width = 128;
    settings.height = 128;
    settings.max_iterations = 32;
    settings.threads = 1;
    settings.backend = "cpu";
    settings.precision = "float64";
    settings.color.palette = "classic";
    settings.animation.start_zoom = 1.0;
    settings.animation.end_zoom = 8.0;
    settings.animation.easing = mandelbrot::ZoomEasing::Linear;

    const std::string path = "preview_video_export_test.mp4";
    std::remove(path.c_str());
    VideoExporter exporter;
    std::string error;
    if (!exporter.start(settings, 10.0, 0.4, path, "mp4v", 80, error)) {
        std::fprintf(stderr, "could not start export: %s\n", error.c_str());
        return 1;
    }
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    while (exporter.running() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(10ms);
    }
    const VideoExportProgress progress = exporter.progress();
    exporter.stop();
    if (progress.state == VideoExportState::Failed &&
        progress.message.find("could not open") != std::string::npos) {
        std::printf("video writer unavailable: %s\n", progress.message.c_str());
        return 3;
    }
    if (progress.state != VideoExportState::Completed) {
        std::fprintf(stderr, "export failed: %s\n", progress.message.c_str());
        std::remove(path.c_str());
        return 1;
    }
    if (progress.frame != progress.total_frames || progress.total_frames != 4 ||
        std::fabs(progress.fraction - 1.0) > 1e-9) {
        std::fprintf(stderr, "unexpected progress: %d/%d (%.3f)\n", progress.frame,
                     progress.total_frames, progress.fraction);
        std::remove(path.c_str());
        return 1;
    }
    const long size = file_size(path);
    if (size <= 0) {
        std::fprintf(stderr, "exported video is missing or empty\n");
        return 1;
    }

    // The export must keep FPS and duration in the right order (the preview
    // forgot this once): 10 FPS * 0.4 s = 4 frames at 10 FPS, not 10 s at
    // 0.4 FPS.
    cv::VideoCapture capture(path);
    if (capture.isOpened()) {
        const double captured_fps = capture.get(cv::CAP_PROP_FPS);
        if (captured_fps > 0.0 && std::fabs(captured_fps - 10.0) > 0.5) {
            std::fprintf(stderr, "unexpected exported video FPS: %.3f\n", captured_fps);
            std::remove(path.c_str());
            return 1;
        }
    }
    capture.release();

    // Invalid quality must be rejected before starting a worker.
    if (exporter.start(settings, 10.0, 0.4, path, "mp4v", 101, error)) {
        std::fprintf(stderr, "invalid quality was accepted\n");
        return 1;
    }
    if (error.find("quality") == std::string::npos || exporter.running()) {
        std::fprintf(stderr, "unexpected invalid-quality error: %s\n", error.c_str());
        return 1;
    }

    // Cancelling immediately must remove the temporary file and leave no
    // final output behind.
    const std::string cancel_path = "preview_video_cancel_test.mp4";
    const std::string cancel_part = "preview_video_cancel_test.part.mp4";
    std::remove(cancel_path.c_str());
    std::remove(cancel_part.c_str());
    RenderSettings long_settings = settings;
    long_settings.width = 128;
    long_settings.height = 128;
    long_settings.max_iterations = 128;
    if (!exporter.start(long_settings, 60.0, 60.0, cancel_path, "mp4v", -1, error)) {
        std::fprintf(stderr, "could not start cancel export: %s\n", error.c_str());
        return 1;
    }
    exporter.cancel();
    const auto cancel_deadline = std::chrono::steady_clock::now() + 30s;
    while (exporter.running() && std::chrono::steady_clock::now() < cancel_deadline) {
        std::this_thread::sleep_for(10ms);
    }
    const VideoExportProgress cancel_progress = exporter.progress();
    exporter.stop();
    if (cancel_progress.state == VideoExportState::Failed &&
        cancel_progress.message.find("could not open") != std::string::npos) {
        std::printf("video writer unavailable: %s\n", cancel_progress.message.c_str());
        return 3;
    }
    if (cancel_progress.state != VideoExportState::Cancelled) {
        std::fprintf(stderr, "cancel export ended in unexpected state: %s\n",
                     cancel_progress.message.c_str());
        std::remove(path.c_str());
        std::remove(cancel_path.c_str());
        std::remove(cancel_part.c_str());
        return 1;
    }
    if (file_size(cancel_path) >= 0 || file_size(cancel_part) >= 0) {
        std::fprintf(stderr, "cancelled export left a file behind\n");
        std::remove(cancel_path.c_str());
        std::remove(cancel_part.c_str());
        return 1;
    }

    std::printf("preview video export: %d frames, %ld bytes\n", progress.total_frames, size);
    std::remove(path.c_str());
    return 0;
}
