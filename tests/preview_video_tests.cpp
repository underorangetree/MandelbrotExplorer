#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>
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
    settings.width = 64;
    settings.height = 36;
    settings.max_iterations = 32;
    settings.threads = 1;
    settings.backend = "cpu";
    settings.precision = "float64";
    settings.palette = "classic";
    settings.animation.start_zoom = 1.0;
    settings.animation.end_zoom = 2.0;

    const std::string path = "preview_video_export_test.mp4";
    std::remove(path.c_str());
    VideoExporter exporter;
    std::string error;
    if (!exporter.start(settings, 10.0, 0.4, path, "mp4v", error)) {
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
    std::printf("preview video export: %d frames, %ld bytes\n", progress.total_frames, size);
    std::remove(path.c_str());
    return 0;
}
