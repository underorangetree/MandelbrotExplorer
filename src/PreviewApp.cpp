#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#ifdef _WIN32
#include <windows.h>
#include <imm.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#endif
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <iterator>
#include <string>
#include <system_error>
#include <utility>
#include <vector>
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "MandelbrotLimits.h"
#include "ConfigFile.h"
#include "PreviewConfig.h"
#include "PreviewController.h"
#include "PreviewImageExport.h"
#include "PreviewSelftest.h"
#include "RenderSettings.h"
#include "ViewSequence.h"
#ifdef MANDELBROT_EXPLORER_PREVIEW_VIDEO
#include "PreviewVideoExport.h"
#endif

namespace {

using namespace mandelbrot_preview;

constexpr const char* preview_codecs[] = {"mp4v", "h264", "h265", "vp9", "av1", "mjpg"};
constexpr int preview_codec_count = static_cast<int>(std::size(preview_codecs));
constexpr const char* language_values[] = {"auto", "en", "zh"};

auto tr(bool chinese, const char* english, const char* chinese_text) -> const char* {
    return chinese ? chinese_text : english;
}

void replace_all_text(std::string& text, const std::string& from, const std::string& to) {
    if (from.empty()) {
        return;
    }
    std::size_t position = 0;
    while ((position = text.find(from, position)) != std::string::npos) {
        text.replace(position, from.size(), to);
        position += to.size();
    }
}

auto localize_status_text(std::string text, bool chinese) -> std::string {
    if (!chinese) {
        return text;
    }
    replace_all_text(text, "GPU HP/BLA+SA", "GPU 高精度 BLA+SA");
    replace_all_text(text, "CPU HP/BLA+SA", "CPU 高精度 BLA+SA");
    replace_all_text(text, "CPU HP perturbation", "CPU 高精度扰动");
    replace_all_text(text, "GPU realtime", "GPU 实时");
    replace_all_text(text, "CPU progressive", "CPU 渐进");
    replace_all_text(text, "CPU draft", "CPU 草稿");
    replace_all_text(text, "pan reuse", "平移复用");
    replace_all_text(text, "cached frame", "缓存帧");
    replace_all_text(text, "precision limited", "精度受限");
    replace_all_text(text, "CPU fallback", "CPU 回退");
    replace_all_text(text, "CPU BLA fallback", "CPU BLA 回退");
    replace_all_text(text, "GPU backend failed", "GPU 后端失败");
    replace_all_text(text, "GPU perturbation failed", "GPU 扰动失败");
    replace_all_text(text, "GPU unavailable", "GPU 不可用");
    replace_all_text(text, "no GPU backend available", "没有可用的 GPU 后端");
    replace_all_text(text, "HP orbit ", "高精度轨道 ");
    replace_all_text(text, " pts", " 点");
    replace_all_text(text, "(early escape)", "（提前逃逸）");
    replace_all_text(text, "render error", "渲染错误");
    return text;
}

auto localize_ui_message(std::string text, bool chinese) -> std::string {
    if (!chinese) {
        return text;
    }
    replace_all_text(text, "Preparing export...", "正在准备导出…");
    replace_all_text(text, "Preparing renderer...", "正在准备渲染器…");
    replace_all_text(text, "Rendering on CPU", "使用 CPU 渲染");
    replace_all_text(text, "Rendering on ", "渲染后端：");
    replace_all_text(text, "Computing high-precision reference orbit...", "正在计算高精度参考轨道…");
    replace_all_text(text, "Export cancelled; partial file removed", "导出已取消，临时文件已删除");
    replace_all_text(text, "Export stopped before completion", "导出在完成前停止");
    replace_all_text(text, "Saved ", "已保存 ");
    replace_all_text(text, " frames to ", " 帧到 ");
    replace_all_text(text, "CPU fallback", "CPU 回退");
    replace_all_text(text, "GPU backend failed", "GPU 后端失败");
    replace_all_text(text, "unknown export error", "未知导出错误");
    replace_all_text(text, "encoder ignored quality", "编码器忽略了质量设置");
    replace_all_text(text, "HP orbit ", "高精度轨道 ");
    replace_all_text(text, " pts", " 点");
    replace_all_text(text, "(early escape)", "（提前逃逸）");
    replace_all_text(text, "an export is already running", "已有导出任务在运行");
    replace_all_text(text, "output path must not be empty", "输出路径不能为空");
    replace_all_text(text, "FPS must be finite and positive", "FPS 必须为正有限数");
    replace_all_text(text, "duration must be finite and positive", "时长必须为正有限数");
    replace_all_text(text, "FPS * duration must be at least one frame",
                     "FPS × 时长必须至少为一帧");
    replace_all_text(text, "unknown codec: ", "未知编码器：");
    replace_all_text(text, "quality must be -1 (encoder default) or between 0 and 100",
                     "质量必须为 -1（编码器默认）或 0–100");
    replace_all_text(text, "invalid export resolution", "导出分辨率无效");
    replace_all_text(text, "invalid max iterations", "最大迭代次数无效");
    replace_all_text(text, "invalid thread count", "线程数无效");
    replace_all_text(text, "could not open the output video file (codec: ",
                     "无法打开输出视频文件（编码器：");
    replace_all_text(text, "this animation needs high-precision support; rebuild with "
                           "-DMANDELBROT_EXPLORER_WITH_HP=ON",
                     "该动画需要高精度支持；请使用 -DMANDELBROT_EXPLORER_WITH_HP=ON 重新构建");
    replace_all_text(text, "image output path must not be empty", "图片输出路径不能为空");
    replace_all_text(text, "unsupported image extension (use .png or .bmp): ",
                     "不支持的图片扩展名（请使用 .png 或 .bmp）：");
    replace_all_text(text, "could not open image file for write: ", "无法打开图片文件进行写入：");
    replace_all_text(text, "could not write image file: ", "无法写入图片文件：");
    replace_all_text(text, "Rendering frame image...", "正在渲染图片…");
    replace_all_text(text, "Image export cancelled", "图片导出已取消");
    replace_all_text(text, "Image render did not produce a final frame", "图片渲染未生成最终帧");
    replace_all_text(text, "Saved image to ", "已保存图片：");
    replace_all_text(text, "an image export is already running", "已有图片导出任务在运行");
    replace_all_text(text, "invalid view for image export", "图片导出的视角无效");
    replace_all_text(text, "unknown image export error", "未知图片导出错误");
    return text;
}

auto system_prefers_chinese() -> bool {
#ifdef _WIN32
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE;
#else
    const char* locale = std::getenv("LC_ALL");
    if (locale == nullptr || locale[0] == '\0') {
        locale = std::getenv("LC_MESSAGES");
    }
    if (locale == nullptr || locale[0] == '\0') {
        locale = std::getenv("LANG");
    }
    if (locale == nullptr) {
        return false;
    }
    const std::string value(locale);
    return value.rfind("zh", 0) == 0 || value.rfind("chinese", 0) == 0;
#endif
}

auto effective_chinese(const std::string& language) -> bool {
    if (language == "zh") {
        return true;
    }
    if (language == "en") {
        return false;
    }
    return system_prefers_chinese();
}

auto find_cjk_font_path() -> std::string {
    std::vector<std::string> candidates;
#ifdef _WIN32
    char windows_dir[MAX_PATH] = {};
    const UINT length = GetWindowsDirectoryA(windows_dir, MAX_PATH);
    if (length > 0 && length < MAX_PATH) {
        const std::string fonts = std::string(windows_dir) + "\\Fonts\\";
        for (const char* name : {"msyh.ttc", "msyh.ttf", "simhei.ttf", "simsun.ttc",
                                 "msjh.ttc", "Deng.ttf"}) {
            candidates.push_back(fonts + name);
        }
    }
#elif defined(__APPLE__)
    candidates = {
        "/System/Library/Fonts/PingFang.ttc",
        "/System/Library/Fonts/STHeiti Light.ttc",
        "/System/Library/Fonts/Hiragino Sans GB.ttc",
        "/Library/Fonts/Arial Unicode.ttf",
    };
#else
    candidates = {
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc",
        "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
        "/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf",
    };
#endif
    for (const std::string& candidate : candidates) {
        std::error_code error;
        if (std::filesystem::is_regular_file(candidate, error)) {
            return candidate;
        }
    }
    return {};
}

void load_ui_fonts() {
    ImGuiIO& io = ImGui::GetIO();
    const std::string font_path = find_cjk_font_path();
    if (font_path.empty()) {
        return;
    }
    ImFont* font = io.Fonts->AddFontFromFileTTF(
        font_path.c_str(), 16.0f, nullptr, io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
    if (font != nullptr) {
        io.FontDefault = font;
    }
}

template <std::size_t N>
void copy_text(std::array<char, N>& buffer, const std::string& text) {
    if (buffer.empty()) {
        return;
    }
    const std::size_t length = std::min(text.size(), buffer.size() - 1);
    std::memcpy(buffer.data(), text.data(), length);
    buffer[length] = '\0';
}

auto codec_index_from_name(const std::string& name) -> int {
    for (int index = 0; index < preview_codec_count; ++index) {
        if (name == preview_codecs[index]) {
            return index;
        }
    }
    return 0;
}

auto trim_copy(const char* text) -> std::string {
    if (text == nullptr) {
        return {};
    }
    std::string result(text);
    const auto is_space = [](unsigned char character) {
        return character == ' ' || character == '\t' || character == '\r' ||
               character == '\n';
    };
    while (!result.empty() && is_space(static_cast<unsigned char>(result.front()))) {
        result.erase(result.begin());
    }
    while (!result.empty() && is_space(static_cast<unsigned char>(result.back()))) {
        result.pop_back();
    }
    return result;
}

struct TextureState {
    GLuint texture = 0;
    int width = 0;
    int height = 0;
};

struct PreviewExportUi {
#ifdef MANDELBROT_EXPLORER_PREVIEW_VIDEO
    VideoExporter exporter;
#endif
    ImageExporter image_exporter;
    std::array<char, 512> output_path{};
    std::array<char, 512> frame_output_path{};
    int codec_index = 0;
    int quality = -1; // -1 = encoder default, 0..100 = explicit quality
    int export_width = 1920;
    int export_height = 1080;
    float sidebar_width = 360.0f;
    std::string start_error;
    std::string frame_start_error;
    std::vector<PreviewBookmark> bookmarks;
    int preset_index = 0;
    int bookmark_index = 0;
    std::array<char, 128> bookmark_name{};
    std::string config_message;
    bool config_message_error = false;
    std::string language = "auto";
    std::array<char, 512> config_path{};
    std::string config_file_message;
    bool config_file_message_error = false;

    PreviewExportUi() {
        copy_text(output_path, "mandelbrot_preview.mp4");
        copy_text(frame_output_path, "mandelbrot_preview.png");
        copy_text(config_path, "mandelbrot_config.toml");
    }
};

auto builtin_presets() -> const std::vector<PreviewBookmark>& {
    static const std::vector<PreviewBookmark> presets = builtin_preview_presets();
    return presets;
}

void apply_bookmark(PreviewController& controller, const PreviewBookmark& bookmark) {
    controller.set_view(bookmark.zoom, bookmark.center_x, bookmark.center_y,
                        bookmark.center_x_text, bookmark.center_y_text);
}

void apply_preview_config(PreviewController& controller, const PreviewConfig& config,
                          PreviewExportUi& export_ui, bool& show_sidebar) {
    const RenderSettings settings = config.settings;
    controller.apply_settings(settings);
    controller.set_animation(settings.animation, config.animation_duration,
                             config.animation_fps);
    controller.set_view(config.zoom, settings.animation.center_x,
                        settings.animation.center_y, settings.center_x_text,
                        settings.center_y_text);
    copy_text(export_ui.output_path, config.export_settings.video_output);
    copy_text(export_ui.frame_output_path, config.export_settings.frame_output);
    export_ui.codec_index = codec_index_from_name(config.export_settings.codec);
    export_ui.quality = config.export_settings.quality;
    export_ui.export_width = config.export_settings.width;
    export_ui.export_height = config.export_settings.height;
    export_ui.sidebar_width = static_cast<float>(config.sidebar_width);
    export_ui.bookmarks = config.bookmarks;
    export_ui.bookmark_index = 0;
    export_ui.language = config.language;
    show_sidebar = config.show_sidebar;
}

void collect_preview_config(const PreviewController& controller,
                            const PreviewExportUi& export_ui, bool show_sidebar,
                            PreviewConfig& config) {
    config = PreviewConfig{};
    config.settings = controller.settings();
    config.zoom = controller.zoom();
    config.animation_duration = controller.animation_duration();
    config.animation_fps = controller.animation_fps();
    config.show_sidebar = show_sidebar;
    config.language = export_ui.language;
    config.export_settings.video_output = export_ui.output_path.data();
    config.export_settings.frame_output = export_ui.frame_output_path.data();
    config.export_settings.codec =
        preview_codecs[std::clamp(export_ui.codec_index, 0, preview_codec_count - 1)];
    config.export_settings.quality = export_ui.quality;
    config.export_settings.width = export_ui.export_width;
    config.export_settings.height = export_ui.export_height;
    config.sidebar_width = static_cast<double>(export_ui.sidebar_width);
    config.bookmarks = export_ui.bookmarks;
}

#ifdef _WIN32
struct WindowsImeState {
    HWND window = nullptr;
    HIMC context = nullptr;
    bool enabled = false;
};

auto disable_ime_for_window(GLFWwindow* glfw_window) -> WindowsImeState {
    WindowsImeState state;
    state.window = glfwGetWin32Window(glfw_window);
    if (state.window != nullptr) {
        // Detach the IME while no text field is active so single-key
        // shortcuts (H sidebar, R reset, etc.) work while a Chinese IME is
        // selected. InputText activation re-attaches the original context.
        state.context = ImmAssociateContext(state.window, nullptr);
    }
    return state;
}

void update_ime_for_text_input(WindowsImeState& state, bool text_input_active) {
    if (state.window == nullptr || text_input_active == state.enabled) {
        return;
    }
    if (text_input_active) {
        if (state.context != nullptr) {
            ImmAssociateContext(state.window, state.context);
        }
    } else {
        ImmAssociateContext(state.window, nullptr);
    }
    state.enabled = text_input_active;
}

void restore_ime(WindowsImeState& state) {
    if (state.window != nullptr && state.context != nullptr && !state.enabled) {
        ImmAssociateContext(state.window, state.context);
    }
    state = {};
}

void enable_dpi_awareness() {
#ifndef DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
#define DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 ((DPI_AWARENESS_CONTEXT)-4)
#endif
    using SetDpiContextFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll"); user32 != nullptr) {
        const auto set_context = reinterpret_cast<SetDpiContextFn>(
            GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (set_context != nullptr &&
            set_context(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) != 0) {
            return;
        }
    }
    SetProcessDPIAware();
}
#endif

void make_window_icon(std::vector<unsigned char>& pixels) {
    constexpr int size = 32;
    constexpr int max_iterations = 48;
    pixels.resize(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4u);
    for (int y = 0; y < size; ++y) {
        const double ci = -1.25 + ((static_cast<double>(y) + 0.5) / size) * 2.5;
        for (int x = 0; x < size; ++x) {
            const double cr = -2.1 + ((static_cast<double>(x) + 0.5) / size) * 3.1;
            double zr = 0.0;
            double zi = 0.0;
            int iteration = 0;
            while (iteration < max_iterations && zr * zr + zi * zi <= 4.0) {
                const double next_r = zr * zr - zi * zi + cr;
                zi = 2.0 * zr * zi + ci;
                zr = next_r;
                ++iteration;
            }
            unsigned char red = 8;
            unsigned char green = 10;
            unsigned char blue = 16;
            if (iteration < max_iterations) {
                const double t = static_cast<double>(iteration) / max_iterations;
                const double brightness = std::min(1.0, std::sqrt(t) * 1.4);
                red = static_cast<unsigned char>(std::clamp(40.0 + 215.0 * brightness, 0.0, 255.0));
                green = static_cast<unsigned char>(
                    std::clamp(20.0 + 170.0 * (1.0 - t) * brightness, 0.0, 255.0));
                blue = static_cast<unsigned char>(
                    std::clamp(80.0 + 175.0 * t * brightness, 0.0, 255.0));
            }
            const std::size_t offset =
                (static_cast<std::size_t>(y) * size + static_cast<std::size_t>(x)) * 4u;
            pixels[offset] = red;
            pixels[offset + 1] = green;
            pixels[offset + 2] = blue;
            pixels[offset + 3] = 255;
        }
    }
}

void glfw_error_callback(int code, const char* description) {
    std::fprintf(stderr, "GLFW error %d: %s\n", code, description);
}

void destroy_texture(TextureState& state) {
    if (state.texture != 0) {
        glDeleteTextures(1, &state.texture);
    }
    state = {};
}

void upload_texture(TextureState& state, const PreviewFrame& frame) {
    if (frame.width <= 0 || frame.height <= 0 || frame.rgb.empty()) {
        return;
    }
    if (state.texture == 0) {
        glGenTextures(1, &state.texture);
        glBindTexture(GL_TEXTURE_2D, state.texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    } else {
        glBindTexture(GL_TEXTURE_2D, state.texture);
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (state.width == frame.width && state.height == frame.height) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, frame.width, frame.height, GL_RGB,
                        GL_UNSIGNED_BYTE, frame.rgb.data());
    } else {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, frame.width, frame.height, 0, GL_RGB,
                     GL_UNSIGNED_BYTE, frame.rgb.data());
        state.width = frame.width;
        state.height = frame.height;
    }
    glBindTexture(GL_TEXTURE_2D, 0);
}

auto string_combo(const char* label, const std::string& current, const char* const* items,
                  int count) -> int {
    int selected = 0;
    for (int index = 0; index < count; ++index) {
        if (current == items[index]) {
            selected = index;
            break;
        }
    }
    if (ImGui::Combo(label, &selected, items, count)) {
        return selected;
    }
    return -1;
}

void draw_panel(PreviewController& controller, bool& show_sidebar, PreviewExportUi& export_ui) {
    constexpr const char* backends[] = {"auto", "cpu", "gpu", "vulkan", "cuda"};
    constexpr const char* precisions[] = {"double-single", "float32", "float64"};
    constexpr const char* palettes[] = {"blackbody", "grayscale", "classic", "custom"};
    constexpr const char* kernels[] = {"auto", "scalar", "avx2", "avx512", "neon"};
    bool chinese = effective_chinese(export_ui.language);
    // Leave enough room for labels to the right of controls, including when
    // DPI scaling makes the ImGui font larger and the panel is narrow.
    const float item_width =
        std::max(120.0f, ImGui::GetContentRegionAvail().x - (ImGui::GetFontSize() * 10.0f));
    ImGui::PushItemWidth(item_width);

    ImGui::SeparatorText(tr(chinese, "Interface", "界面"));
    {
        const char* language_items_en[] = {"Auto (system)", "English", "中文"};
        const char* language_items_zh[] = {"自动（跟随系统）", "English", "中文"};
        int language_index = 0;
        for (int index = 0; index < static_cast<int>(std::size(language_values)); ++index) {
            if (export_ui.language == language_values[index]) {
                language_index = index;
                break;
            }
        }
        if (ImGui::Combo(tr(chinese, "Language", "语言"), &language_index,
                         chinese ? language_items_zh : language_items_en,
                         static_cast<int>(std::size(language_values)))) {
            export_ui.language = language_values[language_index];
            export_ui.config_message.clear();
            chinese = effective_chinese(export_ui.language);
        }
    }

    ImGui::SeparatorText(tr(chinese, "Config file", "配置文件"));
    {
        ImGui::InputText(tr(chinese, "Config path", "配置路径"),
                         export_ui.config_path.data(), export_ui.config_path.size());
        const std::string config_path = trim_copy(export_ui.config_path.data());
        if (ImGui::Button(tr(chinese, "Export config", "导出配置"))) {
            export_ui.config_file_message.clear();
            if (config_path.empty()) {
                export_ui.config_file_message =
                    tr(chinese, "Config path must not be empty", "配置路径不能为空");
                export_ui.config_file_message_error = true;
            } else {
                PreviewConfig snapshot;
                collect_preview_config(controller, export_ui, show_sidebar, snapshot);
                const mandelbrot::RenderJobConfig job =
                    preview_config_to_render_job(snapshot);
                std::string error;
                if (!mandelbrot::save_render_job_config(config_path, job, error)) {
                    export_ui.config_file_message =
                        std::string(tr(chinese, "Could not export config: ", "导出配置失败：")) +
                        error;
                    export_ui.config_file_message_error = true;
                } else {
                    export_ui.config_file_message =
                        std::string(tr(chinese, "Exported config to ", "已导出配置：")) +
                        config_path;
                    export_ui.config_file_message_error = false;
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::Button(tr(chinese, "Import config", "导入配置"))) {
            export_ui.config_file_message.clear();
            if (config_path.empty()) {
                export_ui.config_file_message =
                    tr(chinese, "Config path must not be empty", "配置路径不能为空");
                export_ui.config_file_message_error = true;
            } else {
                mandelbrot::RenderJobConfig job;
                std::string error;
                if (!mandelbrot::load_render_job_config(config_path, job, error)) {
                    export_ui.config_file_message =
                        std::string(tr(chinese, "Could not import config: ", "导入配置失败：")) +
                        error;
                    export_ui.config_file_message_error = true;
                } else {
                    PreviewConfig imported;
                    collect_preview_config(controller, export_ui, show_sidebar, imported);
                    apply_render_job_to_preview_config(job, imported);
                    apply_preview_config(controller, imported, export_ui, show_sidebar);
                    controller.seek(0.0);
                    export_ui.config_file_message =
                        std::string(tr(chinese, "Imported config from ", "已导入配置：")) +
                        config_path;
                    export_ui.config_file_message_error = false;
                }
            }
        }
        if (!export_ui.config_file_message.empty()) {
            ImGui::TextColored(
                export_ui.config_file_message_error ? ImVec4(1.0f, 0.45f, 0.45f, 1.0f)
                                                   : ImVec4(0.7f, 0.85f, 1.0f, 1.0f),
                "%s", export_ui.config_file_message.c_str());
        }
    }

    ImGui::SeparatorText(tr(chinese, "Render", "渲染"));
    {
        const int selected = string_combo(tr(chinese, "Backend", "后端"),
                                          controller.settings().backend, backends,
                                          static_cast<int>(std::size(backends)));
        if (selected >= 0) {
            controller.set_backend(backends[selected]);
        }
        const int precision_index =
            string_combo(tr(chinese, "Precision", "精度"), controller.settings().precision,
                         precisions, static_cast<int>(std::size(precisions)));
        if (precision_index >= 0) {
            controller.set_precision(precisions[precision_index]);
        }
        mandelbrot::ColorSettings color = controller.settings().color;
        bool color_changed = false;
        const int palette_index = string_combo(tr(chinese, "Palette", "调色板"),
                                               color.palette, palettes,
                                               static_cast<int>(std::size(palettes)));
        if (palette_index >= 0) {
            color.palette = palettes[palette_index];
            if (color.palette == "custom" && color.stops.empty()) {
                std::string stops_error;
                std::vector<mandelbrot::ColorStop> stops;
                if (mandelbrot::parse_palette_stops(
                        "#000000@0,#1E3A8A@0.25,#F59E0B@0.75,#FFFFFF@1",
                        stops, stops_error)) {
                    color.stops = std::move(stops);
                }
            }
            color_changed = true;
        }
        if (ImGui::Checkbox(tr(chinese, "Smooth coloring", "平滑着色"), &color.smooth)) {
            color_changed = true;
        }
        {
            float interior[3] = {
                static_cast<float>(color.interior_color[0]) / 255.0f,
                static_cast<float>(color.interior_color[1]) / 255.0f,
                static_cast<float>(color.interior_color[2]) / 255.0f,
            };
            if (ImGui::ColorEdit3(tr(chinese, "Interior color", "内部色"), interior,
                                  ImGuiColorEditFlags_Float)) {
                for (int channel = 0; channel < 3; ++channel) {
                    const float scaled = std::clamp(interior[channel], 0.0f, 1.0f) * 255.0f;
                    color.interior_color[static_cast<std::size_t>(channel)] =
                        static_cast<std::uint8_t>(std::lround(scaled));
                }
                color_changed = true;
            }
        }
        if (color.palette == "custom") {
            if (color.stops.size() < 2) {
                std::string stops_error;
                std::vector<mandelbrot::ColorStop> stops;
                if (mandelbrot::parse_palette_stops(
                        "#000000@0,#1E3A8A@0.25,#F59E0B@0.75,#FFFFFF@1",
                        stops, stops_error)) {
                    color.stops = std::move(stops);
                    color_changed = true;
                }
            }
            ImGui::TextDisabled("%s", tr(chinese, "Custom palette stops (RGB, position 0..1)",
                                         "自定义调色板色标（RGB 与 0..1 位置）"));
            for (std::size_t index = 0; index < color.stops.size(); ++index) {
                ImGui::PushID(static_cast<int>(index));
                float rgb[3] = {
                    static_cast<float>(color.stops[index].rgb[0]) / 255.0f,
                    static_cast<float>(color.stops[index].rgb[1]) / 255.0f,
                    static_cast<float>(color.stops[index].rgb[2]) / 255.0f,
                };
                if (ImGui::ColorEdit3("##stop_color", rgb, ImGuiColorEditFlags_Float)) {
                    for (int channel = 0; channel < 3; ++channel) {
                        const float scaled = std::clamp(rgb[channel], 0.0f, 1.0f) * 255.0f;
                        color.stops[index].rgb[static_cast<std::size_t>(channel)] =
                            static_cast<std::uint8_t>(std::lround(scaled));
                    }
                    color_changed = true;
                }
                ImGui::SameLine();
                double position = color.stops[index].position;
                ImGui::SetNextItemWidth(std::max(60.0f, item_width * 0.35f));
                if (ImGui::InputDouble("##stop_pos", &position, 0.01, 0.05, "%.3f")) {
                    const double previous =
                        index == 0 ? -1.0 : color.stops[index - 1].position;
                    const double next =
                        index + 1 >= color.stops.size() ? 2.0
                                                       : color.stops[index + 1].position;
                    if (std::isfinite(position) && position >= 0.0 && position <= 1.0 &&
                        position > previous && position < next) {
                        color.stops[index].position = position;
                        color_changed = true;
                    }
                }
                ImGui::SameLine();
                ImGui::BeginDisabled(color.stops.size() <= 2);
                if (ImGui::SmallButton(tr(chinese, "Remove", "删除"))) {
                    color.stops.erase(color.stops.begin() +
                                      static_cast<std::ptrdiff_t>(index));
                    color_changed = true;
                    ImGui::EndDisabled();
                    ImGui::PopID();
                    break;
                }
                ImGui::EndDisabled();
                ImGui::PopID();
            }
            bool can_add = color.stops.size() <
                           static_cast<std::size_t>(mandelbrot::max_palette_stops);
            if (can_add) {
                if (ImGui::SmallButton(tr(chinese, "Add stop", "添加色标"))) {
                    double best_gap = 0.0;
                    std::size_t insert_index = color.stops.size();
                    mandelbrot::ColorStop new_stop = color.stops.back();
                    if (!color.stops.empty()) {
                        if (color.stops.front().position > 0.0 &&
                            color.stops.front().position > best_gap) {
                            best_gap = color.stops.front().position;
                            insert_index = 0;
                            new_stop.rgb = color.stops.front().rgb;
                            new_stop.position = best_gap * 0.5;
                        }
                        for (std::size_t index = 0; index + 1 < color.stops.size();
                             ++index) {
                            const double gap = color.stops[index + 1].position -
                                               color.stops[index].position;
                            if (gap > best_gap) {
                                best_gap = gap;
                                insert_index = index + 1;
                                new_stop.position =
                                    color.stops[index].position + gap * 0.5;
                                for (int channel = 0; channel < 3; ++channel) {
                                    const int a = color.stops[index]
                                                      .rgb[static_cast<std::size_t>(channel)];
                                    const int b = color.stops[index + 1]
                                                      .rgb[static_cast<std::size_t>(channel)];
                                    new_stop.rgb[static_cast<std::size_t>(channel)] =
                                        static_cast<std::uint8_t>((a + b) / 2);
                                }
                            }
                        }
                        if (color.stops.back().position < 1.0) {
                            const double gap = 1.0 - color.stops.back().position;
                            if (gap > best_gap) {
                                best_gap = gap;
                                insert_index = color.stops.size();
                                new_stop.rgb = color.stops.back().rgb;
                                new_stop.position =
                                    color.stops.back().position + gap * 0.5;
                            }
                        }
                    }
                    if (best_gap > 1e-6) {
                        color.stops.insert(
                            color.stops.begin() + static_cast<std::ptrdiff_t>(insert_index),
                            new_stop);
                        color_changed = true;
                    }
                }
            }
        }
        if (color_changed) {
            controller.set_color_settings(color);
        }
        const int kernel_index = string_combo(tr(chinese, "Kernel", "内核"),
                                              controller.settings().kernel, kernels,
                                              static_cast<int>(std::size(kernels)));
        if (kernel_index >= 0) {
            controller.set_kernel(kernels[kernel_index]);
        }
        int max_iterations = controller.settings().max_iterations;
        if (ImGui::InputInt(tr(chinese, "Max iterations", "最大迭代次数"), &max_iterations,
                            0, 0)) {
            controller.set_max_iterations(max_iterations);
        }
        int threads = controller.settings().threads;
        if (ImGui::InputInt(tr(chinese, "Threads (0=auto)", "线程数（0=自动）"), &threads, 1, 4)) {
            controller.set_threads(threads);
        }
        bool multi_reference = controller.settings().multi_reference;
        if (ImGui::Checkbox(tr(chinese, "Multi-reference rebasing", "多参考重基"),
                            &multi_reference)) {
            controller.set_multi_reference(multi_reference);
        }
        bool gpu_bla = controller.settings().gpu_bla;
        if (ImGui::Checkbox(tr(chinese, "Force GPU BLA", "强制 GPU BLA"), &gpu_bla)) {
            controller.set_gpu_bla(gpu_bla);
        }
        if (ImGui::Button(tr(chinese, "Retry GPU backend", "重试 GPU 后端"))) {
            controller.retry_backend();
        }
    }

    ImGui::SeparatorText(tr(chinese, "View", "视图"));
    ImGui::Text(tr(chinese, "Zoom: %.9g", "缩放：%.9g"), controller.zoom());
    ImGui::Text(tr(chinese, "Center X: %.12g", "中心 X：%.12g"), controller.center_x());
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", controller.center_x_text().c_str());
    }
    ImGui::Text(tr(chinese, "Center Y: %.12g", "中心 Y：%.12g"), controller.center_y());
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", controller.center_y_text().c_str());
    }
    if (ImGui::Button(tr(chinese, "Reset view (R)", "重置视图 (R)"))) {
        controller.reset_view();
    }

    ImGui::SeparatorText(tr(chinese, "Presets & bookmarks", "预设与书签"));
    {
        const std::vector<PreviewBookmark>& presets = builtin_presets();
        std::vector<const char*> labels;
        labels.reserve(presets.size());
        for (const PreviewBookmark& preset : presets) {
            labels.push_back(preset.name.c_str());
        }
        export_ui.preset_index =
            std::clamp(export_ui.preset_index, 0, static_cast<int>(presets.size()) - 1);
        ImGui::Combo(tr(chinese, "Preset", "预设"), &export_ui.preset_index, labels.data(),
                     static_cast<int>(labels.size()));
        if (ImGui::Button(tr(chinese, "Apply preset", "应用预设"))) {
            const PreviewBookmark& bookmark =
                presets[static_cast<std::size_t>(export_ui.preset_index)];
            apply_bookmark(controller, bookmark);
            export_ui.config_message =
                std::string(tr(chinese, "Applied preset: ", "已应用预设：")) + bookmark.name;
            export_ui.config_message_error = false;
        }
        ImGui::InputText(tr(chinese, "Bookmark name", "书签名称"),
                         export_ui.bookmark_name.data(), export_ui.bookmark_name.size());
        if (ImGui::Button(tr(chinese, "Save bookmark", "保存书签"))) {
            const std::string name = trim_copy(export_ui.bookmark_name.data());
            if (name.empty()) {
                export_ui.config_message =
                    tr(chinese, "Bookmark name must not be empty", "书签名称不能为空");
                export_ui.config_message_error = true;
            } else {
                PreviewBookmark bookmark;
                bookmark.name = name;
                bookmark.zoom = controller.zoom();
                bookmark.center_x = controller.center_x();
                bookmark.center_y = controller.center_y();
                bookmark.center_x_text = controller.center_x_text();
                bookmark.center_y_text = controller.center_y_text();
                bool replaced = false;
                for (PreviewBookmark& existing : export_ui.bookmarks) {
                    if (existing.name == name) {
                        existing = bookmark;
                        replaced = true;
                        break;
                    }
                }
                if (!replaced) {
                    export_ui.bookmarks.push_back(std::move(bookmark));
                }
                export_ui.bookmark_index =
                    static_cast<int>(export_ui.bookmarks.size()) - 1;
                export_ui.bookmark_name[0] = '\0';
                export_ui.config_message =
                    std::string(replaced ? tr(chinese, "Updated bookmark: ", "已更新书签：")
                                         : tr(chinese, "Saved bookmark: ", "已保存书签：")) +
                    name;
                export_ui.config_message_error = false;
            }
        }
        if (export_ui.bookmarks.empty()) {
            ImGui::TextDisabled("%s", tr(chinese, "No saved bookmarks yet.", "暂无已保存书签。"));
        } else {
            labels.clear();
            for (const PreviewBookmark& bookmark : export_ui.bookmarks) {
                labels.push_back(bookmark.name.c_str());
            }
            export_ui.bookmark_index = std::clamp(
                export_ui.bookmark_index, 0, static_cast<int>(labels.size()) - 1);
            ImGui::Combo(tr(chinese, "Bookmark", "书签"), &export_ui.bookmark_index,
                         labels.data(), static_cast<int>(labels.size()));
            if (ImGui::Button(tr(chinese, "Go to bookmark", "跳转书签"))) {
                const PreviewBookmark& bookmark =
                    export_ui.bookmarks[static_cast<std::size_t>(export_ui.bookmark_index)];
                apply_bookmark(controller, bookmark);
                export_ui.config_message =
                    std::string(tr(chinese, "Jumped to bookmark: ", "已跳转到书签：")) +
                    bookmark.name;
                export_ui.config_message_error = false;
            }
            ImGui::SameLine();
            if (ImGui::Button(tr(chinese, "Delete bookmark", "删除书签"))) {
                const std::size_t index =
                    static_cast<std::size_t>(export_ui.bookmark_index);
                const std::string removed = export_ui.bookmarks[index].name;
                export_ui.bookmarks.erase(export_ui.bookmarks.begin() +
                                          static_cast<std::ptrdiff_t>(index));
                export_ui.bookmark_index = std::clamp(
                    export_ui.bookmark_index, 0,
                    std::max(0, static_cast<int>(export_ui.bookmarks.size()) - 1));
                export_ui.config_message =
                    std::string(tr(chinese, "Deleted bookmark: ", "已删除书签：")) + removed;
                export_ui.config_message_error = false;
            }
        }
        if (!export_ui.config_message.empty()) {
            ImGui::TextColored(
                export_ui.config_message_error ? ImVec4(1.0f, 0.45f, 0.45f, 1.0f)
                                               : ImVec4(0.7f, 0.85f, 1.0f, 1.0f),
                "%s", export_ui.config_message.c_str());
        }
    }

    ImGui::SeparatorText(tr(chinese, "Animation", "动画"));
    {
        mandelbrot::ZoomAnimation animation = controller.animation();
        double start_zoom = animation.start_zoom;
        double end_zoom = controller.animation_end_zoom();
        double duration = controller.animation_duration();
        double fps = controller.animation_fps();
        bool animation_changed = false;
        bool timing_changed = false;
        const char* easing_items[] = {"smoothstep", "linear"};
        int easing_index =
            animation.easing == mandelbrot::ZoomEasing::Linear ? 1 : 0;
        if (ImGui::Combo(tr(chinese, "Easing", "缓动"), &easing_index, easing_items,
                         static_cast<int>(std::size(easing_items)))) {
            animation.easing = easing_index == 1 ? mandelbrot::ZoomEasing::Linear
                                                 : mandelbrot::ZoomEasing::Smoothstep;
            animation_changed = true;
        }
        if (ImGui::InputDouble(tr(chinese, "Start zoom", "起始缩放"), &start_zoom, 0.0,
                               0.0, "%.6g")) {
            if (start_zoom > 0.0 && std::isfinite(start_zoom)) {
                animation.start_zoom = start_zoom;
                if (animation.end_zoom <= 0.0) {
                    animation.end_zoom = controller.animation_end_zoom();
                }
                animation_changed = true;
            }
        }
        if (ImGui::InputDouble(tr(chinese, "End zoom", "结束缩放"), &end_zoom, 0.0, 0.0,
                               "%.6g")) {
            if (end_zoom > 0.0 && std::isfinite(end_zoom)) {
                animation.end_zoom = end_zoom;
                animation_changed = true;
            }
        }
        if (ImGui::InputDouble(tr(chinese, "Duration (s)", "时长（秒）"), &duration, 0.0,
                               0.0, "%.3g")) {
            if (duration > 0.0 && std::isfinite(duration)) {
                timing_changed = true;
            }
        }
        if (ImGui::InputDouble(tr(chinese, "FPS", "帧率"), &fps, 0.0, 0.0, "%.3g")) {
            if (fps > 0.0 && std::isfinite(fps)) {
                timing_changed = true;
            }
        }
        if (animation_changed || timing_changed) {
            controller.set_animation(animation, duration, fps);
        }
        if (ImGui::Button(tr(chinese, "Set current as end", "将当前设为终点"))) {
            controller.set_animation_end_to_current();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s",
                              tr(chinese,
                                 "Use the current view (center and zoom) as the animation end point",
                                 "把当前视角（中心和缩放）设为动画终点"));
        }

        if (ImGui::Button(controller.animation_playing()
                              ? tr(chinese, "Pause (Space)", "暂停 (Space)")
                              : tr(chinese, "Play (Space)", "播放 (Space)"))) {
            controller.toggle_play();
        }
        ImGui::SameLine();
        if (ImGui::Button("|<")) {
            controller.seek(0.0);
        }
        ImGui::SameLine();
        if (ImGui::Button("<")) {
            controller.step_frame(-1);
        }
        ImGui::SameLine();
        if (ImGui::Button(">")) {
            controller.step_frame(1);
        }
        ImGui::SameLine();
        if (ImGui::Button(">|")) {
            controller.seek(1.0);
        }
        float progress = static_cast<float>(controller.animation_progress());
        if (ImGui::SliderFloat(tr(chinese, "Timeline", "时间轴"), &progress, 0.0f, 1.0f,
                               "%.3f")) {
            controller.seek(static_cast<double>(progress));
        }
    }

    ImGui::SeparatorText(tr(chinese, "Export resolution", "导出分辨率"));
    {
        int width = export_ui.export_width;
        if (ImGui::InputInt(tr(chinese, "Width", "宽度"), &width, 16, 16) && width > 0) {
            export_ui.export_width =
                std::clamp(width, mandelbrot::min_dimension, mandelbrot::max_dimension);
        }
        int height = export_ui.export_height;
        if (ImGui::InputInt(tr(chinese, "Height", "高度"), &height, 16, 16) && height > 0) {
            export_ui.export_height =
                std::clamp(height, mandelbrot::min_dimension, mandelbrot::max_dimension);
        }
        ImGui::TextDisabled(
            "%s", tr(chinese,
               "Used by frame and video export (video uses even dimensions); the preview fits the window.",
               "用于单帧与视频导出（视频宽高取偶数）；预览画面贴合窗口大小。"));
    }

    bool video_running = false;
#ifdef MANDELBROT_EXPLORER_PREVIEW_VIDEO
    {
        const VideoExportProgress video_progress = export_ui.exporter.progress();
        video_running = export_ui.exporter.running() ||
                        video_progress.state == VideoExportState::Running;
    }
#endif
    const bool image_running = export_ui.image_exporter.running() ||
                               export_ui.image_exporter.progress().state ==
                                   ImageExportState::Running;

    ImGui::SeparatorText(tr(chinese, "Frame export", "单帧导出"));
    {
        const bool busy = image_running || video_running;
        ImGui::BeginDisabled(busy);
        ImGui::InputText(tr(chinese, "Image output", "图片输出"),
                         export_ui.frame_output_path.data(),
                         export_ui.frame_output_path.size());
        ImGui::TextDisabled(
            "%s", tr(chinese, "Format: PNG (default) or BMP selected by file extension",
               "格式：按扩展名选择 PNG（默认）或 BMP"));
        if (ImGui::Button(tr(chinese, "Export current frame", "导出当前帧"))) {
            export_ui.frame_start_error.clear();
            RenderSettings image_settings = controller.settings();
            image_settings.width = export_ui.export_width;
            image_settings.height = export_ui.export_height;
            std::string error;
            if (!export_ui.image_exporter.start(
                    image_settings, controller.zoom(), controller.center_x(),
                    controller.center_y(), controller.center_x_text(),
                    controller.center_y_text(), export_ui.frame_output_path.data(), error)) {
                export_ui.frame_start_error = error;
            }
        }
        ImGui::EndDisabled();
        const ImageExportProgress frame_progress = export_ui.image_exporter.progress();
        if (image_running) {
            ImGui::TextDisabled("%s", tr(chinese, "Rendering image...", "正在渲染图片…"));
            if (ImGui::Button(tr(chinese, "Cancel image export", "取消图片导出"))) {
                export_ui.image_exporter.cancel();
            }
        } else if (!export_ui.frame_start_error.empty()) {
            const std::string message =
                localize_ui_message(export_ui.frame_start_error, chinese);
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", message.c_str());
        } else if (frame_progress.state == ImageExportState::Completed) {
            const std::string message = localize_ui_message(frame_progress.message, chinese);
            ImGui::TextColored(ImVec4(0.45f, 1.0f, 0.55f, 1.0f), "%s", message.c_str());
        } else if (frame_progress.state == ImageExportState::Failed) {
            const std::string message = localize_ui_message(frame_progress.message, chinese);
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", message.c_str());
        } else if (frame_progress.state == ImageExportState::Cancelled) {
            const std::string message = localize_ui_message(frame_progress.message, chinese);
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.35f, 1.0f), "%s", message.c_str());
        } else {
            ImGui::TextDisabled(
                "%s", tr(chinese,
                   "Exports the current view as a PNG/BMP at the selected resolution.",
                   "按所选分辨率将当前视角导出为 PNG/BMP。"));
        }
    }

#ifdef MANDELBROT_EXPLORER_PREVIEW_VIDEO
    ImGui::SeparatorText(tr(chinese, "Video export", "视频导出"));
    {
        const VideoExportProgress progress = export_ui.exporter.progress();
        const bool exporting = export_ui.exporter.running() ||
                               progress.state == VideoExportState::Running;
        ImGui::BeginDisabled(exporting || image_running);
        ImGui::InputText(tr(chinese, "Output", "输出文件"), export_ui.output_path.data(),
                         export_ui.output_path.size());
        ImGui::Combo(tr(chinese, "Codec", "编码器"), &export_ui.codec_index, preview_codecs,
                     preview_codec_count);
        bool use_default_quality = export_ui.quality < 0;
        if (ImGui::Checkbox(tr(chinese, "Encoder default quality", "使用编码器默认质量"),
                            &use_default_quality)) {
            export_ui.quality = use_default_quality ? -1 : 80;
        }
        if (!use_default_quality) {
            int quality = std::clamp(export_ui.quality, 0, 100);
            if (ImGui::SliderInt(tr(chinese, "Quality", "质量"), &quality, 0, 100)) {
                export_ui.quality = quality;
            }
        }
        const int video_width = export_ui.export_width & ~1;
        const int video_height = export_ui.export_height & ~1;
        ImGui::Text(tr(chinese, "Export resolution: %dx%d (even dimensions)",
                       "导出分辨率：%dx%d（宽高取偶数）"),
                    video_width, video_height);
        if (ImGui::Button(tr(chinese, "Generate video", "生成视频"))) {
            export_ui.start_error.clear();
            RenderSettings video_settings = controller.settings();
            video_settings.width = export_ui.export_width;
            video_settings.height = export_ui.export_height;
            std::string error;
            const std::string codec =
                preview_codecs[std::clamp(export_ui.codec_index, 0, preview_codec_count - 1)];
            if (!export_ui.exporter.start(
                    video_settings, controller.animation_fps(),
                    controller.animation_duration(), export_ui.output_path.data(), codec,
                    export_ui.quality, error)) {
                export_ui.start_error = error;
            }
        }
        ImGui::EndDisabled();

        if (exporting) {
            char overlay[64];
            std::snprintf(overlay, sizeof(overlay), "%.1f%%",
                          progress.fraction * 100.0);
            ImGui::ProgressBar(static_cast<float>(progress.fraction),
                               ImVec2(-1.0f, 0.0f), overlay);
            ImGui::Text(tr(chinese, "%d/%d frames  %.1f fps  ETA %.1fs",
                           "%d/%d 帧  %.1f fps  预计剩余 %.1fs"),
                        progress.frame, progress.total_frames, progress.render_fps,
                        progress.estimated_remaining_seconds);
            if (!progress.message.empty()) {
                const std::string message = localize_ui_message(progress.message, chinese);
                ImGui::TextWrapped("%s", message.c_str());
            }
            if (ImGui::Button(tr(chinese, "Cancel export", "取消导出"))) {
                export_ui.exporter.cancel();
            }
        } else if (!export_ui.start_error.empty()) {
            const std::string message = localize_ui_message(export_ui.start_error, chinese);
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", message.c_str());
        } else if (progress.state == VideoExportState::Completed) {
            const std::string message = localize_ui_message(progress.message, chinese);
            ImGui::TextColored(ImVec4(0.45f, 1.0f, 0.55f, 1.0f), "%s", message.c_str());
            ImGui::Text(tr(chinese, "Elapsed: %.1f s", "已用时间：%.1f 秒"),
                        progress.elapsed_seconds);
        } else if (progress.state == VideoExportState::Failed) {
            const std::string message = localize_ui_message(progress.message, chinese);
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", message.c_str());
        } else if (progress.state == VideoExportState::Cancelled) {
            const std::string message = localize_ui_message(progress.message, chinese);
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.35f, 1.0f), "%s", message.c_str());
        } else {
            ImGui::TextDisabled(
                "%s", tr(chinese,
                   "Exports the current animation at the selected resolution using the render settings.",
                   "按所选分辨率与渲染设置导出当前动画。"));
        }
    }
#else
    ImGui::SeparatorText(tr(chinese, "Video export", "视频导出"));
    ImGui::TextDisabled(
        "%s", tr(chinese,
           "Build with -DMANDELBROT_EXPLORER_WITH_VIDEO=ON to enable video export.",
           "使用 -DMANDELBROT_EXPLORER_WITH_VIDEO=ON 构建以启用视频导出。"));
#endif

    ImGui::SeparatorText(tr(chinese, "Overlay", "叠加显示"));
    ImGui::Checkbox(tr(chinese, "Show sidebar (H)", "显示侧边栏 (H)"), &show_sidebar);
    const PreviewHud hud = controller.hud();
    ImGui::Text(tr(chinese, "Backend: %s", "后端：%s"), hud.backend_name.c_str());
    if (!hud.device_name.empty()) {
        ImGui::TextWrapped(tr(chinese, "Device: %s", "设备：%s"), hud.device_name.c_str());
    }
    if (hud.precision_limited) {
        ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.2f, 1.0f), "%s",
                           tr(chinese, "Precision limited at this depth", "当前深度精度受限"));
    }
    if (!hud.status.empty()) {
        const std::string status = localize_status_text(hud.status, chinese);
        ImGui::TextWrapped("%s", status.c_str());
    }
    ImGui::Text(tr(chinese, "Frame: %.2f ms (draft %.2f ms)",
                   "帧耗时：%.2f 毫秒（草稿 %.2f 毫秒）"),
                hud.frame_ms, hud.draft_ms);
    ImGui::Text(tr(chinese, "FPS: %.1f   Dropped: %llu", "帧率：%.1f   丢弃：%llu"),
                hud.fps, static_cast<unsigned long long>(hud.frames_dropped));
    ImGui::PopItemWidth();
}

struct CanvasDragState {
    bool active = false;
    ImVec2 last_position{};
    double accum_x = 0.0;
    double accum_y = 0.0;
};

auto monitor_for_window(GLFWwindow* window) -> GLFWmonitor* {
    int window_x = 0;
    int window_y = 0;
    int window_width = 0;
    int window_height = 0;
    glfwGetWindowPos(window, &window_x, &window_y);
    glfwGetWindowSize(window, &window_width, &window_height);
    const int center_x = window_x + window_width / 2;
    const int center_y = window_y + window_height / 2;
    int monitor_count = 0;
    if (GLFWmonitor** monitors = glfwGetMonitors(&monitor_count); monitors != nullptr) {
        for (int index = 0; index < monitor_count; ++index) {
            int monitor_x = 0;
            int monitor_y = 0;
            glfwGetMonitorPos(monitors[index], &monitor_x, &monitor_y);
            if (const GLFWvidmode* mode = glfwGetVideoMode(monitors[index]);
                mode != nullptr && center_x >= monitor_x &&
                center_x < monitor_x + mode->width && center_y >= monitor_y &&
                center_y < monitor_y + mode->height) {
                return monitors[index];
            }
        }
    }
    return glfwGetPrimaryMonitor();
}

void toggle_fullscreen(GLFWwindow* window, bool& fullscreen, int& windowed_x,
                       int& windowed_y, int& windowed_width, int& windowed_height) {
    if (!fullscreen) {
        GLFWmonitor* const monitor = monitor_for_window(window);
        if (monitor == nullptr) {
            return;
        }
        int area_x = 0;
        int area_y = 0;
        int area_width = 0;
        int area_height = 0;
        glfwGetMonitorWorkarea(monitor, &area_x, &area_y, &area_width, &area_height);
        if (area_width <= 0 || area_height <= 0) {
            const GLFWvidmode* const mode = glfwGetVideoMode(monitor);
            if (mode == nullptr) {
                return;
            }
            area_x = 0;
            area_y = 0;
            area_width = mode->width;
            area_height = mode->height;
        }
        glfwGetWindowPos(window, &windowed_x, &windowed_y);
        glfwGetWindowSize(window, &windowed_width, &windowed_height);
        // Borderless windowed fullscreen: fill the monitor work area without
        // changing its video mode, so other programs and the taskbar stay
        // untouched.
        glfwSetWindowAttrib(window, GLFW_DECORATED, GLFW_FALSE);
        glfwSetWindowPos(window, area_x, area_y);
        glfwSetWindowSize(window, area_width, area_height);
        fullscreen = true;
    } else {
        glfwSetWindowAttrib(window, GLFW_DECORATED, GLFW_TRUE);
        glfwRestoreWindow(window);
        glfwSetWindowPos(window, windowed_x, windowed_y);
        glfwSetWindowSize(window, windowed_width, windowed_height);
        fullscreen = false;
    }
}

void draw_canvas(PreviewController& controller, TextureState& texture, const ImVec2& position,
                 const ImVec2& size, bool chinese, CanvasDragState& drag,
                 float sidebar_overlay_width) {
    ImGui::SetNextWindowPos(position);
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.02f, 0.02f, 0.03f, 1.0f));
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::Begin("##preview_canvas", nullptr, flags);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImVec2 avail = ImGui::GetContentRegionAvail();
    avail.x = std::max(avail.x, 1.0f);
    avail.y = std::max(avail.y, 1.0f);
    ImGui::InvisibleButton("##preview_surface", avail,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool item_hovered = ImGui::IsItemHovered();
    const bool item_active = ImGui::IsItemActive();
    ImDrawList* const draw_list = ImGui::GetWindowDrawList();
    const ImGuiIO& io = ImGui::GetIO();

    // Fit the configured render resolution into the canvas with its aspect
    // ratio preserved (letterboxed when the window aspect differs).
    const double view_width =
        static_cast<double>(std::max(1, controller.viewport_width()));
    const double view_height =
        static_cast<double>(std::max(1, controller.viewport_height()));
    const double view_aspect = view_width / view_height;
    const double avail_aspect =
        static_cast<double>(avail.x) / static_cast<double>(avail.y);
    float content_width = avail.x;
    float content_height = avail.y;
    if (avail_aspect > view_aspect) {
        content_width = static_cast<float>(static_cast<double>(avail.y) * view_aspect);
    } else if (avail_aspect < view_aspect) {
        content_height = static_cast<float>(static_cast<double>(avail.x) / view_aspect);
    }
    const ImVec2 content_origin(origin.x + ((avail.x - content_width) * 0.5f),
                                origin.y + ((avail.y - content_height) * 0.5f));
    const ImVec2 content_end(content_origin.x + content_width,
                             content_origin.y + content_height);

    bool drew_frame = false;
    if (texture.texture != 0) {
        const PreviewDisplayTransform transform = controller.display_transform();
        if (transform.valid && transform.scale_x > 0.0 && transform.scale_y > 0.0 &&
            transform.frame_width > 0 && transform.frame_height > 0) {
            // Map the cached frame texture into the current view using its
            // pixel-space affine transform; uncovered areas stay dark until
            // the new/incremental frame arrives.
            const double to_screen_x = static_cast<double>(content_width) / view_width;
            const double to_screen_y = static_cast<double>(content_height) / view_height;
            const double px0 = (0.0 - transform.offset_x) / transform.scale_x;
            const double py0 = (0.0 - transform.offset_y) / transform.scale_y;
            const double px1 =
                (static_cast<double>(transform.frame_width) - transform.offset_x) /
                transform.scale_x;
            const double py1 =
                (static_cast<double>(transform.frame_height) - transform.offset_y) /
                transform.scale_y;
            const ImVec2 image_min(
                content_origin.x + static_cast<float>(px0 * to_screen_x),
                content_origin.y + static_cast<float>(py0 * to_screen_y));
            const ImVec2 image_max(
                content_origin.x + static_cast<float>(px1 * to_screen_x),
                content_origin.y + static_cast<float>(py1 * to_screen_y));
            draw_list->PushClipRect(content_origin, content_end, true);
            draw_list->AddImage(
                ImTextureRef(static_cast<ImTextureID>(texture.texture)), image_min, image_max);
            draw_list->PopClipRect();
            drew_frame = true;
        }
    }
    if (!drew_frame) {
        // No texture yet, or the previous frame is too stale to reuse (its
        // zoom differs too much from the current view); show a placeholder
        // instead of stretching old pixels over the whole canvas.
        const char* const loading = tr(chinese, "Rendering preview...", "正在渲染预览…");
        const ImVec2 text_size = ImGui::CalcTextSize(loading);
        draw_list->AddText(
            ImVec2(content_origin.x + ((content_width - text_size.x) * 0.5f),
                   content_origin.y + ((content_height - text_size.y) * 0.5f)),
            IM_COL32(200, 200, 210, 255), loading);
    }

    const bool inside_content =
        io.MousePos.x >= content_origin.x && io.MousePos.x <= content_end.x &&
        io.MousePos.y >= content_origin.y && io.MousePos.y <= content_end.y;
    const bool mouse_over_sidebar =
        sidebar_overlay_width > 0.0f && io.MousePos.x >= origin.x &&
        io.MousePos.x <= origin.x + sidebar_overlay_width && io.MousePos.y >= origin.y &&
        io.MousePos.y <= origin.y + size.y;
    const bool hovered = item_hovered && inside_content && !mouse_over_sidebar;
    const bool active =
        item_active && (drag.active || (inside_content && !mouse_over_sidebar));
    const float scale_x = static_cast<float>(view_width) / content_width;
    const float scale_y = static_cast<float>(view_height) / content_height;
    if (active) {
        if (!drag.active) {
            drag.active = true;
            drag.last_position = io.MousePos;
            drag.accum_x = 0.0;
            drag.accum_y = 0.0;
        }
        const ImVec2 position_now = io.MousePos;
        const double delta_x =
            static_cast<double>(position_now.x - drag.last_position.x) * scale_x;
        const double delta_y =
            static_cast<double>(position_now.y - drag.last_position.y) * scale_y;
        drag.last_position = position_now;
        if (std::isfinite(delta_x) && std::isfinite(delta_y)) {
            // Accumulate sub-pixel mouse motion and pan in whole viewport
            // pixels so slow drags are never lost and the renderer can reuse
            // the overlapping region exactly.
            drag.accum_x += delta_x;
            drag.accum_y += delta_y;
            const double whole_x = std::trunc(drag.accum_x);
            const double whole_y = std::trunc(drag.accum_y);
            if (whole_x != 0.0 || whole_y != 0.0) {
                drag.accum_x -= whole_x;
                drag.accum_y -= whole_y;
                controller.pan_by_pixels(whole_x, whole_y);
            }
        }
    } else if (drag.active) {
        drag = {};
    }
    if (hovered && io.MouseWheel != 0.0f) {
        const double factor = std::pow(1.25, static_cast<double>(io.MouseWheel));
        const double local_x =
            static_cast<double>(io.MousePos.x - content_origin.x) * scale_x;
        const double local_y =
            static_cast<double>(io.MousePos.y - content_origin.y) * scale_y;
        controller.zoom_at(local_x, local_y, factor);
    }
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        controller.reset_view();
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

auto run_selftest() -> int {
    std::string error;
    if (!run_preview_selftest(error)) {
        std::fprintf(stderr, "preview selftest failed: %s\n", error.c_str());
        return 1;
    }
    std::puts("preview selftest OK");
    return 0;
}

auto run_gui(const std::string& startup_config_path) -> int {
    mandelbrot::RenderJobConfig startup_job;
    const bool has_startup_config = !startup_config_path.empty();
    if (has_startup_config) {
        std::string load_error;
        if (!mandelbrot::load_render_job_config(startup_config_path, startup_job,
                                                load_error)) {
            std::fprintf(stderr, "Could not load config %s: %s\n",
                         startup_config_path.c_str(), load_error.c_str());
            return 1;
        }
    }
#ifdef _WIN32
    enable_dpi_awareness();
#endif
    glfwSetErrorCallback(glfw_error_callback);
    if (glfwInit() == GLFW_FALSE) {
        std::fprintf(stderr, "Could not initialize GLFW\n");
        return 1;
    }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
#ifdef GLFW_SCALE_TO_MONITOR
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
#endif
#ifdef __APPLE__
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
#endif
    GLFWwindow* const window =
        glfwCreateWindow(1280, 800, "Mandelbrot Explorer", nullptr, nullptr);
    if (window == nullptr) {
        std::fprintf(stderr, "Could not create the preview window\n");
        glfwTerminate();
        return 1;
    }
#ifdef _WIN32
    WindowsImeState ime_state = disable_ime_for_window(window);
#endif
    std::vector<unsigned char> icon_pixels;
    make_window_icon(icon_pixels);
    GLFWimage icon{};
    icon.width = 32;
    icon.height = 32;
    icon.pixels = icon_pixels.data();
    glfwSetWindowIcon(window, 1, &icon);
    glfwSetWindowSizeLimits(window, 800, 560, GLFW_DONT_CARE, GLFW_DONT_CARE);
    glfwMakeContextCurrent(window);
    if (gladLoadGLLoader(reinterpret_cast<GLADloadproc>(glfwGetProcAddress)) == 0) {
        std::fprintf(stderr, "Could not load OpenGL functions\n");
        glfwDestroyWindow(window);
        glfwTerminate();
        return 1;
    }
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();
    ImGui::GetStyle().WindowRounding = 0.0f;
    ImGui::GetStyle().WindowBorderSize = 0.0f;
    load_ui_fonts();
    {
        float scale_x = 1.0f;
        float scale_y = 1.0f;
        glfwGetWindowContentScale(window, &scale_x, &scale_y);
        const float ui_scale = std::clamp(std::max(scale_x, scale_y), 1.0f, 3.0f);
        if (ui_scale > 1.0f) {
#if defined(IMGUI_VERSION_NUM) && IMGUI_VERSION_NUM >= 19200
            ImGui::GetStyle().FontScaleDpi = ui_scale;
#else
            io.FontGlobalScale = ui_scale;
#endif
            ImGui::GetStyle().ScaleAllSizes(ui_scale);
        }
    }
    if (!ImGui_ImplGlfw_InitForOpenGL(window, true)) {
        std::fprintf(stderr, "Could not initialize the ImGui GLFW backend\n");
        ImGui::DestroyContext();
        glfwDestroyWindow(window);
        glfwTerminate();
        return 1;
    }
    if (!ImGui_ImplOpenGL3_Init("#version 330")) {
        std::fprintf(stderr, "Could not initialize the ImGui OpenGL3 backend\n");
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        glfwDestroyWindow(window);
        glfwTerminate();
        return 1;
    }

    PreviewController controller;
    TextureState texture;
    PreviewExportUi export_ui;
    bool show_sidebar = true;
    CanvasDragState drag;
    bool arrow_stepping = false;
    float sidebar_resize_offset = 0.0f;
    const std::string config_path = default_preview_config_path();
    {
        std::error_code exists_error;
        if (std::filesystem::exists(config_path, exists_error)) {
            PreviewConfig config;
            std::string config_error;
            if (load_preview_config(config_path, config, config_error)) {
                apply_preview_config(controller, config, export_ui, show_sidebar);
            } else {
                std::fprintf(stderr, "Could not load preview config %s: %s\n",
                             config_path.c_str(), config_error.c_str());
            }
        }
    }
    if (has_startup_config) {
        PreviewConfig imported;
        collect_preview_config(controller, export_ui, show_sidebar, imported);
        apply_render_job_to_preview_config(startup_job, imported);
        apply_preview_config(controller, imported, export_ui, show_sidebar);
        controller.seek(0.0);
    }
    bool fullscreen = false;
    int windowed_x = 0;
    int windowed_y = 0;
    int windowed_width = 1280;
    int windowed_height = 800;
    glfwGetWindowPos(window, &windowed_x, &windowed_y);
    glfwGetWindowSize(window, &windowed_width, &windowed_height);
    std::string last_window_title;
    double last_time = glfwGetTime();

    while (glfwWindowShouldClose(window) == GLFW_FALSE) {
        glfwPollEvents();
        int framebuffer_width = 0;
        int framebuffer_height = 0;
        glfwGetFramebufferSize(window, &framebuffer_width, &framebuffer_height);
        if (framebuffer_width == 0 || framebuffer_height == 0) {
            glfwWaitEventsTimeout(0.05);
            last_time = glfwGetTime();
            continue;
        }
        const double now = glfwGetTime();
        const double delta = std::clamp(now - last_time, 0.0, 0.1);
        last_time = now;

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
#ifdef _WIN32
        update_ime_for_text_input(ime_state, io.WantTextInput);
#endif

        const ImVec2 display = io.DisplaySize;
        // The preview always renders for the full window so showing/hiding the
        // overlaid sidebar never changes the image resolution or scale.
        const float canvas_width = std::max(1.0f, display.x);
        const float canvas_height = std::max(1.0f, display.y);
        controller.set_viewport(static_cast<int>(canvas_width),
                                static_cast<int>(canvas_height));
        controller.tick(delta);
        {
            PreviewFrame frame;
            if (controller.poll_frame(frame)) {
                upload_texture(texture, frame);
            }
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F11, false)) {
            toggle_fullscreen(window, fullscreen, windowed_x, windowed_y, windowed_width,
                              windowed_height);
        }
        if (!io.WantTextInput) {
            if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
                controller.toggle_play();
                arrow_stepping = false;
            }
            // Tap: step one full-quality frame. Hold: advance continuously at
            // the animation FPS using draft frames, then request a final frame
            // when the key is released.
            const float arrow_repeat_rate =
                static_cast<float>(1.0 / std::clamp(controller.animation_fps(), 1.0, 60.0));
            const int left_steps = ImGui::GetKeyPressedAmount(
                ImGuiKey_LeftArrow, io.KeyRepeatDelay, arrow_repeat_rate);
            const int right_steps = ImGui::GetKeyPressedAmount(
                ImGuiKey_RightArrow, io.KeyRepeatDelay, arrow_repeat_rate);
            if (left_steps != 0 || right_steps != 0) {
                const int step = right_steps - left_steps;
                if (step != 0) {
                    const bool initial = ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false) ||
                                         ImGui::IsKeyPressed(ImGuiKey_RightArrow, false);
                    controller.step_frame(step, !initial);
                    // Only a held/repeated step needs a final refine on release;
                    // a single tap already requested a full-quality frame.
                    if (!initial) {
                        arrow_stepping = true;
                    }
                }
            }
            if (ImGui::IsKeyPressed(ImGuiKey_R, false)) {
                controller.reset_view();
                arrow_stepping = false;
            }
            if (ImGui::IsKeyPressed(ImGuiKey_H, false)) {
                show_sidebar = !show_sidebar;
            }
        }
        if (arrow_stepping && !ImGui::IsKeyDown(ImGuiKey_LeftArrow) &&
            !ImGui::IsKeyDown(ImGuiKey_RightArrow)) {
            if (!controller.animation_playing()) {
                controller.request_final();
            }
            arrow_stepping = false;
        }

        const bool chinese = effective_chinese(export_ui.language);
        constexpr float min_sidebar_width = 260.0f;
        const float max_sidebar_width =
            std::max(min_sidebar_width, display.x - 120.0f);
        export_ui.sidebar_width =
            std::clamp(export_ui.sidebar_width, min_sidebar_width, max_sidebar_width);
        const float sidebar_width = show_sidebar ? export_ui.sidebar_width : 0.0f;
        draw_canvas(controller, texture, ImVec2(0.0f, 0.0f),
                    ImVec2(canvas_width, canvas_height), chinese, drag, sidebar_width);

        // The sidebar overlays the left side of the full-window canvas, so
        // toggling it never moves or rescales the image.
        if (show_sidebar) {
            constexpr float resize_handle_width = 8.0f;
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(sidebar_width, display.y));
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.075f, 0.08f, 0.095f, 1.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            constexpr ImGuiWindowFlags panel_flags =
                ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                ImGuiWindowFlags_NoSavedSettings;
            ImGui::Begin("##preview_panel", nullptr, panel_flags);
            ImGui::PopStyleVar();
            const float panel_content_width =
                std::max(1.0f, sidebar_width - resize_handle_width);
            ImGui::BeginChild("##preview_panel_content",
                              ImVec2(panel_content_width, display.y),
                              ImGuiChildFlags_None, ImGuiWindowFlags_NoSavedSettings);
            draw_panel(controller, show_sidebar, export_ui);
            ImGui::EndChild();

            // Drag-only width handle on the rightmost strip of the sidebar.
            // It lives inside the sidebar window so it owns hover/active state
            // and cannot leak drag events to the canvas underneath.
            const ImVec2 panel_position = ImGui::GetWindowPos();
            ImGui::SetCursorScreenPos(ImVec2(
                panel_position.x + sidebar_width - resize_handle_width,
                panel_position.y));
            ImGui::InvisibleButton("##sidebar_resize_drag",
                                   ImVec2(resize_handle_width, display.y));
            if (ImGui::IsItemActivated()) {
                // Keep the grab offset so clicking inside the handle strip
                // does not snap the sidebar edge to the cursor on mouse-down.
                sidebar_resize_offset = sidebar_width - io.MousePos.x;
            }
            const bool resizing = ImGui::IsItemActive();
            const bool handle_hovered = ImGui::IsItemHovered() || resizing;
            if (resizing) {
                export_ui.sidebar_width = std::clamp(
                    io.MousePos.x + sidebar_resize_offset, min_sidebar_width,
                    max_sidebar_width);
            }
            if (handle_hovered) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            }
            ImDrawList* const handle_draw_list = ImGui::GetWindowDrawList();
            handle_draw_list->AddLine(
                ImVec2(panel_position.x + sidebar_width - 1.0f, panel_position.y),
                ImVec2(panel_position.x + sidebar_width - 1.0f,
                       panel_position.y + display.y),
                handle_hovered ? IM_COL32(120, 170, 255, 255)
                               : IM_COL32(85, 95, 115, 170),
                handle_hovered ? 2.0f : 1.0f);
            ImGui::End();
            ImGui::PopStyleColor();
        }

        std::string window_title = "Mandelbrot Explorer";
        if (export_ui.image_exporter.running() ||
            export_ui.image_exporter.progress().state == ImageExportState::Running) {
            window_title += tr(chinese, " - Exporting image...", " - 正在导出图片…");
        }
#ifdef MANDELBROT_EXPLORER_PREVIEW_VIDEO
        {
            const VideoExportProgress progress = export_ui.exporter.progress();
            const bool exporting = export_ui.exporter.running() ||
                                   progress.state == VideoExportState::Running;
            if (exporting) {
                char title_suffix[128];
                std::snprintf(title_suffix, sizeof(title_suffix),
                              chinese ? " - 正在导出 %.1f%% (%d/%d)"
                                      : " - Exporting %.1f%% (%d/%d)",
                              progress.fraction * 100.0, progress.frame,
                              progress.total_frames);
                window_title += title_suffix;
            }
        }
#endif
        if (window_title != last_window_title) {
            glfwSetWindowTitle(window, window_title.c_str());
            last_window_title = window_title;
        }

        ImGui::Render();
        glViewport(0, 0, framebuffer_width, framebuffer_height);
        glClearColor(0.03f, 0.03f, 0.04f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
    }

#ifdef MANDELBROT_EXPLORER_PREVIEW_VIDEO
    export_ui.exporter.stop();
#endif
    export_ui.image_exporter.stop();
    controller.stop();
    {
        PreviewConfig saved_config;
        collect_preview_config(controller, export_ui, show_sidebar, saved_config);
        std::string save_error;
        if (!save_preview_config(config_path, saved_config, save_error)) {
            std::fprintf(stderr, "Could not save preview config %s: %s\n",
                         config_path.c_str(), save_error.c_str());
        }
    }
    destroy_texture(texture);
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
#ifdef _WIN32
    restore_ime(ime_state);
#endif
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}

} // namespace

auto main(int argc, char* argv[]) -> int {
    std::string startup_config_path;
    for (int index = 1; index < argc; ++index) {
        if (std::strcmp(argv[index], "--selftest") == 0) {
            return run_selftest();
        }
        if (std::strcmp(argv[index], "--help") == 0 ||
            std::strcmp(argv[index], "-h") == 0) {
            std::puts("MandelbrotExplorer [--config <file>] [--selftest] [--help]");
            return 0;
        }
        if (std::strcmp(argv[index], "--config") == 0) {
            if (index + 1 >= argc) {
                std::fprintf(stderr, "Missing path for --config\n");
                return 1;
            }
            startup_config_path = argv[++index];
        }
    }
    return run_gui(startup_config_path);
}
