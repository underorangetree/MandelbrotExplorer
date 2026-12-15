#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include "RenderSettings.h"

class Mandelbrot;

namespace mandelbrot_preview {

enum class VideoExportState {
    Idle,
    Running,
    Completed,
    Failed,
    Cancelled,
};

struct VideoExportProgress {
    VideoExportState state = VideoExportState::Idle;
    int frame = 0;
    int total_frames = 0;
    double fraction = 0.0;
    double elapsed_seconds = 0.0;
    double render_fps = 0.0;
    double estimated_remaining_seconds = 0.0;
    std::string message;
    std::string output_path;
};

// Background zoom-animation exporter used by the preview window. It uses the
// same RenderSettings (backend/precision/palette/HP orbit) as the preview and
// reports per-frame progress from a worker thread.
class VideoExporter {
public:
    VideoExporter();
    ~VideoExporter();
    VideoExporter(const VideoExporter&) = delete;
    auto operator=(const VideoExporter&) -> VideoExporter& = delete;

    // Starts a new export. `quality` is -1 for the encoder default or 0..100.
    // Returns false with `error` set for invalid arguments or when an export is
    // already running. The existing output file is replaced only after the
    // complete video has been written.
    auto start(const RenderSettings& settings, double fps, double duration_seconds,
               const std::string& output_path, const std::string& codec, int quality,
               std::string& error) -> bool;
    void cancel();
    void stop();
    [[nodiscard]] auto running() const -> bool;
    [[nodiscard]] auto progress() const -> VideoExportProgress;

private:
    void run(RenderSettings settings, double fps, double frame_count,
             std::string output_path, std::string codec, int quality);
    void set_progress(VideoExportProgress progress);

    mutable std::mutex progress_mutex_;
    VideoExportProgress progress_;
    std::atomic<bool> cancel_requested_{false};
    std::atomic<bool> running_{false};
    std::mutex active_mutex_;
    std::shared_ptr<Mandelbrot> active_;
    std::thread worker_;
};

} // namespace mandelbrot_preview
