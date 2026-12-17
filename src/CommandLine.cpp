#include "CommandLine.h"
#include "MandelbrotLimits.h"
#include <cmath>
#include <cstddef>
#include <exception>
#include <iostream>
#include <string>
#include <unordered_map>

#ifndef MANDELBROT_EXPLORER_VERSION
#define MANDELBROT_EXPLORER_VERSION "unknown"
#endif

namespace {

constexpr int min_dimension = mandelbrot::min_dimension;
constexpr int max_dimension = mandelbrot::max_dimension;
constexpr int min_max_iter = mandelbrot::min_iteration_count;
constexpr int max_max_iter = mandelbrot::max_iteration_count;
constexpr int min_threads = 0; // 0 = auto
constexpr int max_threads = mandelbrot::max_thread_count;
constexpr int min_quality = 0;
constexpr int max_quality = 100;
constexpr int min_device = -1; // -1 = backend default (environment or heuristic)
constexpr int max_device = 255;
constexpr double min_fps = 0.001;
constexpr double max_fps = 1000.0;
constexpr double min_duration = 0.001;
constexpr double max_duration = 86400.0;
constexpr double min_zoom = 1e-12;
constexpr double max_zoom = 1e300;
constexpr double min_perturbation_threshold = 1.0;
constexpr double max_perturbation_threshold = 1e9;
constexpr double min_center = -10.0;
constexpr double max_center = 10.0;

const std::unordered_map<std::string, int> subcommand_index = {
    {"-o", 0},
    {"--output", 0},
    {"-s", 1},
    {"--size", 1},
    {"--width", 2},
    {"--height", 3},
    {"--maxiter", 4},
    {"--fps", 5},
    {"--duration", 6},
    {"--kernel", 7},
    {"--threads", 8},
    {"--codec", 9},
    {"--quality", 10},
    {"--center", 11},
    {"--start-zoom", 12},
    {"--end-zoom", 13},
    {"--precision", 14},
    {"--backend", 15},
    {"--device", 16},
    {"--perturbation-threshold", 17},
    {"--frame-times", 18},
    {"--palette", 19},
    {"--easing", 20},
    {"--config", 21},
    {"--export-config", 22},
    {"--palette-stops", 23},
    {"--palette-cycle", 24},
    {"--interior-color", 25}
};

auto parse_int(const std::string& value, const std::string& arg, int min_value, int max_value) -> std::optional<int> {
    size_t consumed = 0;
    int parsed = 0;
    try {
        parsed = std::stoi(value, &consumed);
    } catch (const std::exception&) {
        std::cerr << "Invalid integer for " << arg << ": " << value << "\n";
        return std::nullopt;
    }
    if (consumed != value.size() || parsed < min_value || parsed > max_value) {
        std::cerr << "Value for " << arg << " must be an integer in [" << min_value << ", " << max_value << "], got: " << value << "\n";
        return std::nullopt;
    }
    return parsed;
}

auto parse_double(const std::string& value, const std::string& arg, double min_value, double max_value) -> std::optional<double> {
    size_t consumed = 0;
    double parsed = 0.0;
    try {
        parsed = std::stod(value, &consumed);
    } catch (const std::exception&) {
        std::cerr << "Invalid number for " << arg << ": " << value << "\n";
        return std::nullopt;
    }
    if (consumed != value.size() || !std::isfinite(parsed) || parsed < min_value || parsed > max_value) {
        std::cerr << "Value for " << arg << " must be a number in [" << min_value << ", " << max_value << "], got: " << value << "\n";
        return std::nullopt;
    }
    return parsed;
}

void print_version() {
    std::cout << "MandelbrotExplorer " << MANDELBROT_EXPLORER_VERSION << "\n";
}

void print_usage(const char* program) {
    // Read the defaults from RenderConfig itself so this text cannot drift.
    const RenderConfig defaults;
    const std::string default_threads = defaults.threads == 0 ? "auto" : std::to_string(defaults.threads);
    std::cout << "Usage: " << program << " [options]\n"
              << "Options:\n"
              << "  -h, --help             Show this help message and exit\n"
              << "  -v, --version          Show the version and exit\n"
              << "  -o, --output <file>    Set output video file name (default: " << defaults.output_file << ")\n"
              << "  --config <file>        Load a unified config file (later options override it)\n"
              << "  --export-config <file> Write the resolved unified config to <file> and exit\n"
              << "  --frame-times <file>  Write per-frame render times as CSV (frame,zoom,render_ms)\n"
              << "  -s, --size <WxH>       Set video size (default: " << defaults.width << 'x' << defaults.height << ")\n"
              << "  --width <value>        Set video width (default: " << defaults.width << ")\n"
              << "  --height <value>       Set video height (default: " << defaults.height << ")\n"
              << "  --maxiter <value>      Set maximum iterations (default: " << defaults.max_iterations << ")\n"
              << "  --fps <value>          Set frames per second (default: " << defaults.fps << ")\n"
              << "  --duration <value>     Set duration in seconds (default: " << defaults.duration_seconds << ")\n"
              << "  --threads <value>      Set render thread count, 0 = auto (default: " << default_threads << ")\n"
              << "  --kernel <name>        Force a kernel: auto|scalar|avx2|avx512|neon (default: " << defaults.kernel << ")\n"
              << "  --precision <name>     Set arithmetic precision: float64|float32|double-single (default: " << defaults.precision << ")\n"
              << "                         (double-single is a GPU float-float path; CPU falls back to float64)\n"
              << "  --backend <name>       Render on cpu|gpu|vulkan|cuda|auto (default: " << defaults.backend << ")\n"
              << "  --device <index>       GPU device index for gpu/vulkan/cuda/auto, -1 = default (default: " << defaults.device << ")\n"
              << "  --codec <name>         Set video codec: mp4v|h264|h265|vp9|av1|mjpg (default: " << defaults.codec << ")\n"
              << "  --quality <value>      Set encoder quality 0-100 (default: " << defaults.quality << ", encoder default)\n"
              << "  --center <X,Y>         Set the animation center (default: " << defaults.animation.center_x << ',' << defaults.animation.center_y
              << "); decimal strings keep full precision for deep zooms\n"
              << "  --start-zoom <value>   Set the zoom of the first frame (default: " << defaults.animation.start_zoom << ")\n"
              << "  --end-zoom <value>     Set the zoom of the last frame (default: start-zoom * 1.05^280; equal to\n"
              << "                         start-zoom for a static video)\n"
              << "  --easing <name>        Set animation easing: smoothstep|linear (default: "
              << mandelbrot::zoom_easing_name(defaults.animation.easing) << ")\n"
              << "  --perturbation-threshold <ulps>\n"
              << "                         Switch to perturbation below this float64/float32 ULP spacing\n"
              << "                         when a high-precision orbit is available (default: " << defaults.perturbation_threshold_ulps << ")\n"
              << "  --force-direct         Disable high-precision/perturbation (timing/debug only)\n"
              << "  --gpu-bla              Force GPU BLA (default auto: fast-FP64 GPUs at 4K/8K, else CPU BLA)\n"
              << "  --palette <name>       Color palette: blackbody|grayscale|classic|custom (default: "
              << defaults.color.palette << ")\n"
              << "  --palette-stops <list> Custom palette stops: #RRGGBB,... or #RRGGBB@pos,...\n"
              << "  --palette-cycle <n>    Custom palette cycle iterations, 0 = over max iterations (default: "
              << defaults.color.cycle << ")\n"
              << "  --smooth-color         Enable smooth continuous iteration coloring (default: off)\n"
              << "  --interior-color <hex> Interior color #RRGGBB (default: "
              << mandelbrot::format_hex_color(defaults.color.interior_color) << ")\n";
}

} // namespace

auto render_job_from_render_config(const RenderConfig& config)
    -> mandelbrot::RenderJobConfig {
    mandelbrot::RenderJobConfig job;
    job.settings = static_cast<const RenderSettings&>(config);
    job.fps = config.fps;
    job.duration_seconds = config.duration_seconds;
    job.output_file = config.output_file;
    job.frame_times_file = config.frame_times_file;
    job.codec = config.codec;
    job.quality = config.quality;
    job.force_direct = config.force_direct;
    return job;
}

void apply_render_job_to_render_config(const mandelbrot::RenderJobConfig& job,
                                       RenderConfig& config) {
    static_cast<RenderSettings&>(config) = job.settings;
    config.fps = job.fps;
    config.duration_seconds = job.duration_seconds;
    config.output_file = job.output_file;
    config.frame_times_file = job.frame_times_file;
    config.codec = job.codec;
    config.quality = job.quality;
    config.force_direct = job.force_direct;
}

auto parse_command_line(std::span<char* const> args, RenderConfig& config) -> std::optional<ExitStatus> {
    // Load a config file before parsing explicit options so command-line flags
    // override the file regardless of where --config appears. This first pass
    // skips option values using the same map as the main parser below.
    std::string config_path;
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string arg = args[i];
        if (subcommand_index.find(arg) == subcommand_index.end()) {
            continue;
        }
        if (i + 1 >= args.size()) {
            break; // the main loop reports the missing value
        }
        const std::string value = args[++i];
        if (arg == "--config") {
            if (value.empty()) {
                std::cerr << "Config file name must not be empty.\n";
                return ExitStatus::InvalidArgument;
            }
            config_path = value;
        }
    }
    if (!config_path.empty()) {
        mandelbrot::RenderJobConfig loaded;
        std::string load_error;
        if (!mandelbrot::load_render_job_config(config_path, loaded, load_error)) {
            std::cerr << "Could not load config " << config_path << ": "
                      << load_error << "\n";
            return ExitStatus::InvalidArgument;
        }
        apply_render_job_to_render_config(loaded, config);
    }

    for (size_t i = 1; i < args.size(); ++i) {
        std::string arg = args[i];
        auto argument_entry = subcommand_index.find(arg);
        if (argument_entry != subcommand_index.end()) {
            int index = argument_entry->second;
            if (i + 1 >= args.size()) {
                std::cerr << "Missing value for argument: " << arg << "\n";
                return ExitStatus::InvalidArgument;
            }
            std::string value = args[++i];
            switch (index) {
                case 0:
                    if (value.empty()) {
                        std::cerr << "Output file name must not be empty.\n";
                        return ExitStatus::InvalidArgument;
                    }
                    config.output_file = value;
                    break;
                case 1:
                    {
                        size_t pos = value.find('x');
                        if (pos == std::string::npos || pos != value.rfind('x') || pos == 0 || pos + 1 == value.size()) {
                            std::cerr << "Invalid size format for " << arg << ": " << value << ". Please use WxH.\n";
                            return ExitStatus::InvalidArgument;
                        }
                        auto width = parse_int(value.substr(0, pos), arg + " (width)", min_dimension, max_dimension);
                        auto height = parse_int(value.substr(pos + 1), arg + " (height)", min_dimension, max_dimension);
                        if (!width || !height) {
                            return ExitStatus::InvalidArgument;
                        }
                        config.width = *width;
                        config.height = *height;
                    }
                    break;
                case 2: {
                    auto parsed = parse_int(value, arg, min_dimension, max_dimension);
                    if (!parsed) {
                        return ExitStatus::InvalidArgument;
                    }
                    config.width = *parsed;
                    break;
                }
                case 3: {
                    auto parsed = parse_int(value, arg, min_dimension, max_dimension);
                    if (!parsed) {
                        return ExitStatus::InvalidArgument;
                    }
                    config.height = *parsed;
                    break;
                }
                case 4: {
                    auto parsed = parse_int(value, arg, min_max_iter, max_max_iter);
                    if (!parsed) {
                        return ExitStatus::InvalidArgument;
                    }
                    config.max_iterations = *parsed;
                    break;
                }
                case 5: {
                    auto parsed = parse_double(value, arg, min_fps, max_fps);
                    if (!parsed) {
                        return ExitStatus::InvalidArgument;
                    }
                    config.fps = *parsed;
                    break;
                }
                case 6: {
                    auto parsed = parse_double(value, arg, min_duration, max_duration);
                    if (!parsed) {
                        return ExitStatus::InvalidArgument;
                    }
                    config.duration_seconds = *parsed;
                    break;
                }
                case 7:
                    if (value != "auto" && value != "scalar" && value != "avx2" &&
                        value != "avx512" && value != "neon") {
                        std::cerr << "Unknown kernel for " << arg << ": " << value
                                  << " (expected auto, scalar, avx2, avx512, or neon)\n";
                        return ExitStatus::InvalidArgument;
                    }
                    config.kernel = value;
                    break;
                case 8: {
                    auto parsed = parse_int(value, arg, min_threads, max_threads);
                    if (!parsed) {
                        return ExitStatus::InvalidArgument;
                    }
                    config.threads = *parsed;
                    break;
                }
                case 9:
                    if (value != "mp4v" && value != "h264" && value != "avc1" && value != "h265" &&
                        value != "hevc" && value != "vp9" && value != "av1" && value != "mjpg") {
                        std::cerr << "Unknown codec for " << arg << ": " << value
                                  << " (expected mp4v, h264, h265, vp9, av1, or mjpg)\n";
                        return ExitStatus::InvalidArgument;
                    }
                    config.codec = value;
                    break;
                case 10: {
                    auto parsed = parse_int(value, arg, min_quality, max_quality);
                    if (!parsed) {
                        return ExitStatus::InvalidArgument;
                    }
                    config.quality = *parsed;
                    break;
                }
                case 11: {
                    const size_t comma = value.find(',');
                    if (comma == std::string::npos || comma != value.rfind(',') ||
                        comma == 0 || comma + 1 == value.size()) {
                        std::cerr << "Invalid center format for " << arg << ": " << value << ". Please use X,Y.\n";
                        return ExitStatus::InvalidArgument;
                    }
                    auto center_x = parse_double(value.substr(0, comma), arg + " (x)", min_center, max_center);
                    auto center_y = parse_double(value.substr(comma + 1), arg + " (y)", min_center, max_center);
                    if (!center_x || !center_y) {
                        return ExitStatus::InvalidArgument;
                    }
                    config.animation.center_x = *center_x;
                    config.animation.center_y = *center_y;
                    config.center_x_text = value.substr(0, comma);
                    config.center_y_text = value.substr(comma + 1);
                    break;
                }
                case 12: {
                    auto parsed = parse_double(value, arg, min_zoom, max_zoom);
                    if (!parsed) {
                        return ExitStatus::InvalidArgument;
                    }
                    config.animation.start_zoom = *parsed;
                    break;
                }
                case 13: {
                    auto parsed = parse_double(value, arg, min_zoom, max_zoom);
                    if (!parsed) {
                        return ExitStatus::InvalidArgument;
                    }
                    config.animation.end_zoom = *parsed;
                    break;
                }
                case 14:
                    if (value != "float64" && value != "float32" && value != "double-single" &&
                        value != "ds") {
                        std::cerr << "Unknown precision for " << arg << ": " << value
                                  << " (expected float64, float32, or double-single)\n";
                        return ExitStatus::InvalidArgument;
                    }
                    config.precision = (value == "ds") ? "double-single" : value;
                    break;
                case 15:
                    if (value != "cpu" && value != "gpu" && value != "vulkan" && value != "cuda" &&
                        value != "auto") {
                        std::cerr << "Unknown backend for " << arg << ": " << value
                                  << " (expected cpu, gpu, vulkan, cuda, or auto)\n";
                        return ExitStatus::InvalidArgument;
                    }
                    config.backend = value;
                    break;
                case 16: {
                    auto parsed = parse_int(value, arg, min_device, max_device);
                    if (!parsed) {
                        return ExitStatus::InvalidArgument;
                    }
                    config.device = *parsed;
                    break;
                }
                case 17: {
                    auto parsed = parse_double(value, arg, min_perturbation_threshold,
                                               max_perturbation_threshold);
                    if (!parsed) {
                        return ExitStatus::InvalidArgument;
                    }
                    config.perturbation_threshold_ulps = *parsed;
                    break;
                }
                case 18:
                    if (value.empty()) {
                        std::cerr << "Frame-times file name must not be empty.\n";
                        return ExitStatus::InvalidArgument;
                    }
                    config.frame_times_file = value;
                    break;
                case 19:
                    if (value != "blackbody" && value != "grayscale" && value != "classic" &&
                        value != "custom") {
                        std::cerr << "Unknown palette for " << arg << ": " << value
                                  << " (expected blackbody, grayscale, classic, or custom)\n";
                        return ExitStatus::InvalidArgument;
                    }
                    config.color.palette = value;
                    break;
                case 20:
                    if (!mandelbrot::zoom_easing_from_name(value, config.animation.easing)) {
                        std::cerr << "Unknown easing for " << arg << ": " << value
                                  << " (expected smoothstep or linear)\n";
                        return ExitStatus::InvalidArgument;
                    }
                    break;
                case 21:
                    // Already loaded in the pre-scan above.
                    break;
                case 22:
                    if (value.empty()) {
                        std::cerr << "Config file name must not be empty.\n";
                        return ExitStatus::InvalidArgument;
                    }
                    config.export_config_file = value;
                    break;
                case 23: {
                    std::string parse_error;
                    if (!mandelbrot::parse_palette_stops(value, config.color.stops, parse_error)) {
                        std::cerr << "Invalid palette stops for " << arg << ": "
                                  << parse_error << "\n";
                        return ExitStatus::InvalidArgument;
                    }
                    config.color.palette = "custom";
                    break;
                }
                case 24: {
                    auto parsed = parse_int(value, arg, 0, mandelbrot::max_palette_cycle);
                    if (!parsed) {
                        return ExitStatus::InvalidArgument;
                    }
                    config.color.cycle = *parsed;
                    break;
                }
                case 25:
                    if (!mandelbrot::parse_hex_color(value, config.color.interior_color)) {
                        std::cerr << "Invalid interior color for " << arg << ": " << value
                                  << " (expected #RRGGBB)\n";
                        return ExitStatus::InvalidArgument;
                    }
                    break;
                default:
                    std::cerr << "Unsolved argument: " << arg << "\nPlease report this bug.\n";
                    return ExitStatus::Bug;
            }
        }
        else if (arg == "-h" || arg == "--help") {
            print_usage(args.empty() ? "MandelbrotExplorerCLI" : args[0]);
            return ExitStatus::Success;
        } else if (arg == "--force-direct") {
            config.force_direct = true;
        } else if (arg == "--gpu-bla") {
            config.gpu_bla = true;
        } else if (arg == "--smooth-color") {
            config.color.smooth = true;
        } else if (arg == "-v" || arg == "--version") {
            print_version();
            return ExitStatus::Success;
        } else {
            std::cerr << "Unknown argument: " << arg << "\n";
            return ExitStatus::InvalidArgument;
        }
    }
    if (config.fps * config.duration_seconds < 1.0) {
        std::cerr << "FPS * duration must be at least 1 frame, got: " << config.fps * config.duration_seconds << "\n";
        return ExitStatus::InvalidArgument;
    }
    if (config.animation.end_zoom <= 0.0) {
        const double default_end = mandelbrot::default_end_zoom(config.animation.start_zoom);
        if (!std::isfinite(default_end) || default_end <= 0.0) {
            std::cerr << "The default end zoom overflows for --start-zoom " << config.animation.start_zoom
                      << "; please pass an explicit --end-zoom.\n";
            return ExitStatus::InvalidArgument;
        }
    }
    std::string color_error;
    if (!mandelbrot::validate_color_settings(config.color, color_error)) {
        std::cerr << "Invalid color settings: " << color_error << "\n";
        return ExitStatus::InvalidArgument;
    }
    return std::nullopt;
}
