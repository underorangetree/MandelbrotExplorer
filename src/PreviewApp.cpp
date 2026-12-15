#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <iterator>
#include <string>
#include <vector>
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "PreviewController.h"
#include "PreviewSelftest.h"
#include "RenderSettings.h"
#include "ViewSequence.h"
#ifdef MANDELBROT_EXPLORER_PREVIEW_VIDEO
#include "PreviewVideoExport.h"
#endif

namespace {

using namespace mandelbrot_preview;

struct TextureState {
    GLuint texture = 0;
    int width = 0;
    int height = 0;
};

struct PreviewExportUi {
#ifdef MANDELBROT_EXPLORER_PREVIEW_VIDEO
    VideoExporter exporter;
    std::array<char, 512> output_path{};
    int codec_index = 0;
    std::string start_error;

    PreviewExportUi() {
        std::snprintf(output_path.data(), output_path.size(), "mandelbrot_preview.mp4");
    }
#endif
};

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

void wrap_text(const std::string& text, float max_width, std::vector<std::string>& lines) {
    std::string current;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find(' ', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        const std::string word = text.substr(start, end - start);
        if (!word.empty()) {
            const std::string candidate = current.empty() ? word : current + " " + word;
            if (!current.empty() && ImGui::CalcTextSize(candidate.c_str()).x > max_width) {
                lines.push_back(current);
                current = word;
            } else {
                current = candidate;
            }
        }
        start = end + 1;
    }
    if (!current.empty()) {
        lines.push_back(current);
    }
}

void draw_panel(PreviewController& controller, bool& show_hud, PreviewExportUi& export_ui) {
    constexpr const char* backends[] = {"auto", "cpu", "gpu", "vulkan", "cuda"};
    constexpr const char* precisions[] = {"double-single", "float32", "float64"};
    constexpr const char* palettes[] = {"blackbody", "grayscale", "classic"};
    constexpr const char* kernels[] = {"auto", "scalar", "avx2", "avx512", "neon"};

    ImGui::SeparatorText("Render");
    {
        const int selected = string_combo("Backend", controller.settings().backend, backends,
                                          static_cast<int>(std::size(backends)));
        if (selected >= 0) {
            controller.set_backend(backends[selected]);
        }
        const int precision_index =
            string_combo("Precision", controller.settings().precision, precisions,
                         static_cast<int>(std::size(precisions)));
        if (precision_index >= 0) {
            controller.set_precision(precisions[precision_index]);
        }
        const int palette_index = string_combo("Palette", controller.settings().palette,
                                               palettes, static_cast<int>(std::size(palettes)));
        if (palette_index >= 0) {
            controller.set_palette(palettes[palette_index]);
        }
        const int kernel_index = string_combo("Kernel", controller.settings().kernel, kernels,
                                              static_cast<int>(std::size(kernels)));
        if (kernel_index >= 0) {
            controller.set_kernel(kernels[kernel_index]);
        }
        int max_iterations = controller.settings().max_iterations;
        if (ImGui::SliderInt("Max iterations", &max_iterations, 16, 100000, "%d",
                             ImGuiSliderFlags_Logarithmic)) {
            controller.set_max_iterations(max_iterations);
        }
        int threads = controller.settings().threads;
        if (ImGui::InputInt("Threads (0=auto)", &threads, 1, 4)) {
            controller.set_threads(threads);
        }
        bool multi_reference = controller.settings().multi_reference;
        if (ImGui::Checkbox("Multi-reference rebasing", &multi_reference)) {
            controller.set_multi_reference(multi_reference);
        }
        bool gpu_bla = controller.settings().gpu_bla;
        if (ImGui::Checkbox("Force GPU BLA", &gpu_bla)) {
            controller.set_gpu_bla(gpu_bla);
        }
        if (ImGui::Button("Retry GPU backend")) {
            controller.retry_backend();
        }
    }

    ImGui::SeparatorText("View");
    ImGui::Text("Zoom: %.9g", controller.zoom());
    ImGui::Text("Center X: %.12g", controller.center_x());
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", controller.center_x_text().c_str());
    }
    ImGui::Text("Center Y: %.12g", controller.center_y());
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", controller.center_y_text().c_str());
    }
    if (ImGui::Button("Reset view (R)")) {
        controller.reset_view();
    }

    ImGui::SeparatorText("Animation");
    {
        mandelbrot::ZoomAnimation animation = controller.animation();
        double start_zoom = animation.start_zoom;
        double end_zoom = controller.animation_end_zoom();
        double duration = controller.animation_duration();
        double fps = controller.animation_fps();
        bool animation_changed = false;
        bool timing_changed = false;
        if (ImGui::InputDouble("Start zoom", &start_zoom, 0.0, 0.0, "%.6g")) {
            if (start_zoom > 0.0 && std::isfinite(start_zoom)) {
                animation.start_zoom = start_zoom;
                if (animation.end_zoom <= 0.0) {
                    animation.end_zoom = controller.animation_end_zoom();
                }
                animation_changed = true;
            }
        }
        if (ImGui::InputDouble("End zoom", &end_zoom, 0.0, 0.0, "%.6g")) {
            if (end_zoom > 0.0 && std::isfinite(end_zoom)) {
                animation.end_zoom = end_zoom;
                animation_changed = true;
            }
        }
        if (ImGui::InputDouble("Duration (s)", &duration, 0.0, 0.0, "%.3g")) {
            if (duration > 0.0 && std::isfinite(duration)) {
                timing_changed = true;
            }
        }
        if (ImGui::InputDouble("FPS", &fps, 0.0, 0.0, "%.3g")) {
            if (fps > 0.0 && std::isfinite(fps)) {
                timing_changed = true;
            }
        }
        if (animation_changed || timing_changed) {
            controller.set_animation(animation, duration, fps);
        }
        if (ImGui::Button("Set current as end")) {
            controller.set_animation_end_to_current();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Use the current view (center and zoom) as the animation end point");
        }

        if (ImGui::Button(controller.animation_playing() ? "Pause (Space)" : "Play (Space)")) {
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
        if (ImGui::SliderFloat("Timeline", &progress, 0.0f, 1.0f, "%.3f")) {
            controller.seek(static_cast<double>(progress));
        }
    }

#ifdef MANDELBROT_EXPLORER_PREVIEW_VIDEO
    ImGui::SeparatorText("Video export");
    {
        constexpr const char* export_codecs[] = {"mp4v", "h264", "h265", "vp9",
                                                  "av1", "mjpg"};
        const VideoExportProgress progress = export_ui.exporter.progress();
        const bool exporting = export_ui.exporter.running() ||
                               progress.state == VideoExportState::Running;
        ImGui::BeginDisabled(exporting);
        ImGui::InputText("Output", export_ui.output_path.data(),
                         export_ui.output_path.size());
        ImGui::Combo("Codec", &export_ui.codec_index, export_codecs,
                     static_cast<int>(std::size(export_codecs)));
        const int export_width = controller.viewport_width() & ~1;
        const int export_height = controller.viewport_height() & ~1;
        ImGui::Text("Resolution: %dx%d (current viewport)", export_width,
                    export_height);
        if (ImGui::Button("Generate video")) {
            export_ui.start_error.clear();
            std::string error;
            if (!export_ui.exporter.start(
                    controller.settings(), controller.animation_duration(),
                    controller.animation_fps(), export_ui.output_path.data(),
                    export_codecs[export_ui.codec_index], error)) {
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
            ImGui::Text("%d/%d frames  %.1f fps  ETA %.1fs", progress.frame,
                        progress.total_frames, progress.render_fps,
                        progress.estimated_remaining_seconds);
            if (!progress.message.empty()) {
                ImGui::TextWrapped("%s", progress.message.c_str());
            }
            if (ImGui::Button("Cancel export")) {
                export_ui.exporter.cancel();
            }
        } else if (!export_ui.start_error.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s",
                               export_ui.start_error.c_str());
        } else if (progress.state == VideoExportState::Completed) {
            ImGui::TextColored(ImVec4(0.45f, 1.0f, 0.55f, 1.0f), "%s",
                               progress.message.c_str());
            ImGui::Text("Elapsed: %.1f s", progress.elapsed_seconds);
        } else if (progress.state == VideoExportState::Failed) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s",
                               progress.message.c_str());
        } else if (progress.state == VideoExportState::Cancelled) {
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.35f, 1.0f), "%s",
                               progress.message.c_str());
        } else {
            ImGui::TextDisabled(
                "Exports the current animation using the current viewport and render settings.");
        }
    }
#else
    ImGui::SeparatorText("Video export");
    ImGui::TextDisabled(
        "Build with -DMANDELBROT_EXPLORER_WITH_VIDEO=ON to enable video export.");
#endif

    ImGui::SeparatorText("Overlay");
    ImGui::Checkbox("Show HUD (H)", &show_hud);
    const PreviewHud hud = controller.hud();
    ImGui::Text("Backend: %s", hud.backend_name.c_str());
    if (!hud.device_name.empty()) {
        ImGui::TextWrapped("Device: %s", hud.device_name.c_str());
    }
    if (hud.precision_limited) {
        ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.2f, 1.0f),
                           "Precision limited at this depth");
    }
    if (!hud.status.empty()) {
        ImGui::TextWrapped("%s", hud.status.c_str());
    }
    ImGui::Text("Frame: %.2f ms (draft %.2f ms)", hud.frame_ms, hud.draft_ms);
    ImGui::Text("FPS: %.1f   Dropped: %llu", hud.fps,
                static_cast<unsigned long long>(hud.frames_dropped));
}

struct CanvasDragState {
    bool active = false;
    ImVec2 last_position{};
    double accum_x = 0.0;
    double accum_y = 0.0;
};

void draw_canvas(PreviewController& controller, TextureState& texture, const ImVec2& position,
                 const ImVec2& size, bool show_hud, CanvasDragState& drag) {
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
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    ImDrawList* const draw_list = ImGui::GetWindowDrawList();
    const ImVec2 end(origin.x + avail.x, origin.y + avail.y);
    if (texture.texture != 0) {
        const PreviewDisplayTransform transform = controller.display_transform();
        if (transform.valid && transform.scale_x > 0.0 && transform.scale_y > 0.0 &&
            transform.frame_width > 0 && transform.frame_height > 0) {
            // Map the cached frame texture into the current view using its
            // pixel-space affine transform; uncovered areas stay dark until
            // the new/incremental frame arrives.
            const double view_width =
                static_cast<double>(std::max(1, controller.viewport_width()));
            const double view_height =
                static_cast<double>(std::max(1, controller.viewport_height()));
            const double to_screen_x = static_cast<double>(avail.x) / view_width;
            const double to_screen_y = static_cast<double>(avail.y) / view_height;
            const double px0 = (0.0 - transform.offset_x) / transform.scale_x;
            const double py0 = (0.0 - transform.offset_y) / transform.scale_y;
            const double px1 =
                (static_cast<double>(transform.frame_width) - transform.offset_x) /
                transform.scale_x;
            const double py1 =
                (static_cast<double>(transform.frame_height) - transform.offset_y) /
                transform.scale_y;
            const ImVec2 image_min(
                origin.x + static_cast<float>(px0 * to_screen_x),
                origin.y + static_cast<float>(py0 * to_screen_y));
            const ImVec2 image_max(
                origin.x + static_cast<float>(px1 * to_screen_x),
                origin.y + static_cast<float>(py1 * to_screen_y));
            draw_list->PushClipRect(origin, end, true);
            draw_list->AddImage(
                ImTextureRef(static_cast<ImTextureID>(texture.texture)), image_min, image_max);
            draw_list->PopClipRect();
        } else {
            draw_list->AddImage(
                ImTextureRef(static_cast<ImTextureID>(texture.texture)), origin, end);
        }
    } else {
        draw_list->AddText(ImVec2(origin.x + 16.0f, origin.y + 16.0f),
                           IM_COL32(200, 200, 210, 255), "Rendering preview...");
    }

    const float scale_x = static_cast<float>(controller.viewport_width()) / avail.x;
    const float scale_y = static_cast<float>(controller.viewport_height()) / avail.y;
    const ImGuiIO& io = ImGui::GetIO();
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
        const double local_x = static_cast<double>(io.MousePos.x - origin.x) * scale_x;
        const double local_y = static_cast<double>(io.MousePos.y - origin.y) * scale_y;
        controller.zoom_at(local_x, local_y, factor);
    }
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        controller.reset_view();
    }

    if (show_hud) {
        const PreviewHud hud = controller.hud();
        std::string backend = hud.backend_name;
        if (!hud.device_name.empty()) {
            backend += " (" + hud.device_name + ")";
        }
        const std::string line1 =
            std::format("FPS {:.1f}   frame {:.2f} ms   draft {:.2f} ms", hud.fps,
                        hud.frame_ms, hud.draft_ms);
        const std::string line2 =
            std::format("stage {}/{}   {}   zoom {:.6g}", hud.stage_index + 1,
                        hud.stage_count, backend, controller.zoom());
        std::vector<std::string> lines = {line1, line2};
        if (!hud.status.empty()) {
            wrap_text(hud.status, std::max(120.0f, std::min(avail.x - 40.0f, 520.0f)), lines);
        }
        if (hud.precision_limited) {
            lines.emplace_back("Precision limited: settle renders on CPU HP when available");
        }
        float max_width = 0.0f;
        for (const std::string& line : lines) {
            max_width = std::max(max_width, ImGui::CalcTextSize(line.c_str()).x);
        }
        const float line_height = ImGui::GetFontSize() + 3.0f;
        const float padding = 8.0f;
        const ImVec2 hud_start(origin.x + 12.0f, origin.y + 12.0f);
        draw_list->AddRectFilled(ImVec2(hud_start.x - padding, hud_start.y - padding),
                                 ImVec2(hud_start.x + max_width + padding,
                                        hud_start.y + line_height * static_cast<float>(lines.size()) +
                                            padding),
                                 IM_COL32(0, 0, 0, 165), 5.0f);
        float y = hud_start.y;
        for (std::size_t index = 0; index < lines.size(); ++index) {
            const ImU32 color =
                (hud.precision_limited && index == lines.size() - 1)
                    ? IM_COL32(255, 205, 70, 255)
                    : IM_COL32(232, 232, 238, 255);
            draw_list->AddText(ImVec2(hud_start.x, y), color, lines[index].c_str());
            y += line_height;
        }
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

auto run_gui() -> int {
    glfwSetErrorCallback(glfw_error_callback);
    if (glfwInit() == GLFW_FALSE) {
        std::fprintf(stderr, "Could not initialize GLFW\n");
        return 1;
    }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
#ifdef __APPLE__
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
#endif
    GLFWwindow* const window =
        glfwCreateWindow(1280, 800, "Mandelbrot Explorer Preview", nullptr, nullptr);
    if (window == nullptr) {
        std::fprintf(stderr, "Could not create the preview window\n");
        glfwTerminate();
        return 1;
    }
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
    bool show_hud = true;
    CanvasDragState drag;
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

        const ImVec2 display = io.DisplaySize;
        const float panel_width =
            std::clamp(display.x * 0.31f, 320.0f, 420.0f);
        const float canvas_width = std::max(1.0f, display.x - panel_width);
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
        if (!io.WantTextInput) {
            if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
                controller.toggle_play();
            }
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false)) {
                controller.step_frame(-1);
            }
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, false)) {
                controller.step_frame(1);
            }
            if (ImGui::IsKeyPressed(ImGuiKey_R, false)) {
                controller.reset_view();
            }
            if (ImGui::IsKeyPressed(ImGuiKey_H, false)) {
                show_hud = !show_hud;
            }
        }

        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(panel_width, display.y));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.075f, 0.08f, 0.095f, 1.0f));
        constexpr ImGuiWindowFlags panel_flags =
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;
        ImGui::Begin("##preview_panel", nullptr, panel_flags);
        draw_panel(controller, show_hud, export_ui);
        ImGui::End();
        ImGui::PopStyleColor();

        draw_canvas(controller, texture, ImVec2(panel_width, 0.0f),
                    ImVec2(canvas_width, canvas_height), show_hud, drag);

        ImGui::Render();
        glViewport(0, 0, framebuffer_width, framebuffer_height);
        glClearColor(0.03f, 0.03f, 0.04f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
    }

    controller.stop();
    destroy_texture(texture);
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}

} // namespace

auto main(int argc, char* argv[]) -> int {
    for (int index = 1; index < argc; ++index) {
        if (std::strcmp(argv[index], "--selftest") == 0) {
            return run_selftest();
        }
        if (std::strcmp(argv[index], "--help") == 0 ||
            std::strcmp(argv[index], "-h") == 0) {
            std::puts("MandelbrotExplorerPreview [--selftest] [--help]");
            return 0;
        }
    }
    return run_gui();
}
