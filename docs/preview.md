# 预览窗口（可选 GUI）

> 面向使用者的操作说明、界面区域、导出流程和常见问题见 [预览窗口使用指南](gui.md)；
> 精度/深度选择见 [precision.md](precision.md)，GPU 后端见 [gpu.md](gpu.md)。

![MandelbrotExplorer 预览窗口](images/preview-window.png)

`MandelbrotExplorer` 是 v0.8 的可选实时预览窗口（命令行程序为
`MandelbrotExplorerCLI`）：在 GLFW + Dear ImGui（OpenGL3 后端）
窗口中复用核心渲染框架、SIMD 内核与可选 GPU 后端，提供渐进细化、CPU 动画预览与 GPU 实时
平移/缩放。它默认不构建，核心库、C ABI、Python wheel 与 headless 构建不依赖 GLFW/ImGui/OpenGL。

## 构建

需要 vcpkg 提供 `glfw3`、`glad` 以及带 GLFW/OpenGL3 绑定的 Dear ImGui：

```bash
vcpkg install "imgui[glfw-binding,opengl3-binding]:x64-windows" glfw3 glad
cmake --preset windows-msvc-vs2026-gui
cmake --build --preset windows-msvc-vs2026-gui-release --target MandelbrotExplorer
```

对应构建目录为 `build/windows-msvc-vs2026-gui`（命名规则 `平台-构建方式-携带模块`）。
Linux/macOS 可使用系统或 vcpkg 提供的同名 CMake 包（`glfw3`、`glad`、`imgui` 需带
`imgui_impl_glfw.h`/`imgui_impl_opengl3.h`），预设有 `linux-gcc-gui`、`macos-brew-gui`
（CI 完整组合为 `macos-brew-gpu-hp-gui`）；GPU 后端仍通过
`-DMANDELBROT_EXPLORER_WITH_GPU=ON` / `-DMANDELBROT_EXPLORER_WITH_CUDA=ON` 单独开启，
高精度深缩放通过 `-DMANDELBROT_EXPLORER_WITH_HP=ON` 开启；预览窗口会自动链接已启用的后端。
`MANDELBROT_EXPLORER_WITH_GUI=OFF`（默认）不会查找或依赖这些 GUI 库。

无窗口冒烟测试（可放进 CI）：

```bash
./build/.../MandelbrotExplorer --selftest
ctest --test-dir build/... -R "preview|preview_selftest"
```

GitHub workflow（`cmake-linux.yml` / `cmake-windows.yml` / `cmake-macos.yml` 以及
`python-wheels.yml` 的打包 job）已启用 `MANDELBROT_EXPLORER_WITH_GUI=ON`：Linux/macOS 通过
`tools/setup_vcpkg_gui.sh` 安装 vcpkg 的 `imgui[glfw-binding,opengl3-binding]`、`glfw3`、
`glad`（Linux 额外安装 X11/OpenGL 构建依赖，vcpkg 库在 Linux/macOS 静态链接），Windows 使用
vcpkg 动态 `glfw3.dll` 并随应用包复制；应用包还会在临时目录运行
`MandelbrotExplorer --selftest` 做无窗口冒烟。

## 操作

- **平移**：在图像区域按住左键拖动。鼠标位移按子像素累积并以整像素平移，低速拖动不会丢失；
  深缩放时中心坐标用 MPFR 增量更新（保留超过 double 的小数位）。画面立即跟随旧帧移动，
  只计算新暴露的边缘区域，状态显示 `pan reuse`，松开后复用缓存帧（`cached frame`）。
- **缩放**：滚轮以鼠标位置为中心缩放；缩放期间旧帧通过显示变换缩放/平移后继续显示，直到
  新帧到达；双击或 `R` 重置视角。
- **CPU 动画预览**：`Space` 播放/暂停，左右方向键逐帧（轻按切一帧；长按按动画 FPS 连续
  逐帧播放，按住期间用草稿帧、松开后请求最终帧），时间轴可拖动跳转；左侧面板可改
  缓动（`smoothstep`/`linear`）、起始/结束缩放、时长与 FPS。播放中仅在渲染线程空闲时请求
  下一帧草稿，慢渲染时也能持续发布新帧而不至于让所有草稿过期、卡在同一旧帧。
  **Set current as end** 将当前视角（中心与缩放）设为动画终点，当前画面保持不变。
- **侧边栏与全屏**：不再在画布左上角绘制 HUD 小字；`H`（或 Overlay/叠加显示 区域的
  **Show sidebar**）显示/隐藏整个左侧边栏。侧边栏覆盖在画布左侧，不参与画布宽度与渲染分辨率
  计算，所以显示/隐藏侧边栏不会改变预览画面的大小、位置或视角；侧边栏区域内的鼠标事件不会
  透传到画布。侧边栏宽度可通过拖动其右侧边缘的拖拽条调整（只能拖动修改，无宽度输入框；
  悬停时光标变为水平调整样式，范围约 260 像素至窗口宽度减 120 像素），宽度随配置持久化。
  FPS、最近一帧/草稿耗时、阶段、后端与设备、状态与精度警告显示在侧边栏底部。
  `F11` 切换无边框窗口全屏：把无边框窗口铺满当前显示器工作区并记录/恢复窗口位置与大小，
  不改变显示模式（不独占显示器，不影响其他程序和任务栏）。
- **导出分辨率与预览**：Export resolution 区域可修改宽度与高度（默认 `1920x1080`），单帧图片
  与视频导出共用该分辨率（视频编码要求宽高取偶数，向下取偶）；预览画面本身始终按完整窗口
  客户区大小渲染并贴合窗口（侧边栏叠加在左侧），不随导出分辨率或侧边栏显示状态变化。分辨率、
  窗口尺寸/位置等退出时随配置保存。
- **即时调整**：左侧面板可切换后端（`auto|cpu|gpu|vulkan|cuda`）、精度
  （`double-single|float32|float64`，预览默认 `double-single`）、调色板、CPU 内核、
  max iterations（数值输入框，点击后可直接输入数字，输入即应用，范围 1–1,000,000）、
  线程数、多参考 rebasing、强制 GPU BLA，以及重试已失败的 GPU 后端。
- **配色**：Palette 下拉框支持 `blackbody|grayscale|classic|custom`；`custom` 下可增删色标、
  用取色器编辑 RGB 并输入 `0..1` 严格递增位置；`Smooth coloring` 复选框启用分段线性查表平滑
  着色（默认关闭）；`Interior color` 设置内部色。修改即时请求重新渲染，并随预览/统一 TOML
  配置保存与导出导入。
- **中文输入法**：Windows 下无输入框焦点时临时解除窗口 IME 关联，所以中文输入法开启时
  `H`/`R`/`Space`/方向键等单键快捷键不会被当作输入；点击 ImGui 文本框时恢复原 IME 上下文
  以正常输入中文，失去焦点后再次解除关联。
- **预设与书签**：Presets & bookmarks 区域可从内置著名坐标（Seahorse Valley、1e6/1e12
  深缩放、Misiurewicz 1e35、Elephant Valley、Triple Spiral、Scepter Valley 等）选择并
  **Apply preset**；输入名称后 **Save bookmark** 保存当前视角（含完整高精度中心文本），
  可 **Go to bookmark** / **Delete bookmark**。退出时自动保存上次渲染/动画/导出设置、当前
  视图、侧边栏开关/宽度与书签；下次启动自动加载。
- **生成单帧图片**：Frame export 区域填写输出路径（默认 `mandelbrot_preview.png`），点击
  **Export current frame** 在后台按当前视角、渲染设置与导出分辨率（由 `ImageExporter` /
  `ProgressiveRenderer` 重新渲染最终帧）写出；按扩展名选择格式：`.png` 默认（内置无依赖 PNG
  编码器，使用 stored deflate，不需要 OpenCV）或 `.bmp`（24 位）。导出期间按钮禁用，可
  **Cancel image export** 取消。
- **生成视频**：Video export 区域填写输出路径、选择编码器（默认 `mandelbrot_preview.mp4` /
  `mp4v`）与质量（默认使用编码器默认质量，或取消勾选后设置 0–100）；点击
  **Generate video** 使用当前动画参数（中心、起止缩放、缓动、时长、FPS）、所选分辨率与渲染
  设置导出；进度条显示帧数、渲染 FPS、已用时间/预计剩余时间，可 **Cancel export**，窗口
  标题栏同步显示导出百分比。导出在后台线程运行，先写同目录临时文件，成功后才替换目标文件，
  失败/取消不会留下半成品。CPU direct 路径在相邻帧间自动使用帧复用（小有理缩放比且可复用
  像素占比达标时只计算非复用像素，输出逐位一致；GPU/BLA 扰动帧仍完整渲染）。
- **中英双语界面**：面板顶部的 **Language / 语言** 可在“自动（跟随系统）/English/中文”间
  切换；默认自动识别系统语言（中文系统显示中文，其它显示英文），切换立即生效并随配置持久化。
  界面标签、按钮、提示、侧边栏状态、常见状态/错误信息均有中英文；会优先加载系统 CJK 字体
  （Windows 微软雅黑/黑体/宋体，macOS PingFang/Heiti，Linux Noto CJK/文泉驿/DejaVu 回退），
  中文界面建议安装任一 CJK 字体，未找到时回退 ImGui 默认字体。
- **窗口与配置**：Windows 启用 Per-Monitor V2 DPI 感知，ImGui 按内容缩放调整字体/间距，
  窗口带程序生成的图标，`F11` 切换无边框窗口全屏。窗口支持 `--config <file>` 在启动时导入
  统一配置。配置以 TOML（`version = 1`）保存在平台默认路径（Windows
  `%APPDATA%\MandelbrotExplorer\preview.toml`，Linux
  `$XDG_CONFIG_HOME/mandelbrot-explorer/preview.toml` 或 `~/.config/...`，macOS
  `~/Library/Application Support/MandelbrotExplorer/preview.toml`）；可用环境变量
  `MB_PREVIEW_CONFIG` 指定其它路径。配置包含 `[render]`、`[animation]`、`[color]`、
  `[export]`、`[preview]` 节与 `[[bookmarks]]`；测试版不再读取旧 `preview.ini`（1.0 前再考虑兼容）。

## 渲染流程与精度策略

UI 线程只负责 GLFW/ImGui 输入、OpenGL 纹理上传与显示；渲染工作线程由
`ProgressiveRenderer` 管理，复用 `Mandelbrot`/`RenderBackend`/缓存缓冲，输出 RGB 帧。
窗口不直接与 Vulkan swapchain 互操作，因此 Vulkan/CUDA 后端与 CPU 预览使用同一显示路径。

- **CPU 渐进细化**：按 1/4 → 1/2 → 全分辨率发布阶段帧（`stage i/n`），交互或播放期间只保留
  1/4 草稿；停止交互后约 0.12 秒自动细化到全分辨率。每次请求带 revision，新请求取消当前
  非草稿渲染、丢弃过期帧；连续草稿之间不互相取消，避免慢速 CPU 上交互/播放饿死工作线程。
- **GPU 实时路径**：浅层/中等深度直接由 GPU 整帧渲染（`GPU realtime`）；交互时跳过构建
  高精度轨道，保持低延迟；停止后按精度策略决定是否转入 CPU 高精度路径。
- **增量平移**：渲染器缓存最近一帧完整全分辨率结果（`CachedSurface`）。仅平移且缩放/配置
  不变时，按整数像素计算位移，把旧像素直接移位复制，再用
  `Mandelbrot::generate_region()` 只渲染新暴露的条带（CPU/GPU direct 均支持；HP 模式继续
  使用旧参考轨道作为 anchor，通过扰动偏移渲染锚点视口外的条带，不重建轨道）。松开鼠标
  后同一视角的最终请求直接发布缓存，`rendered_pixels == 0`。预览测试验证重叠区逐像素
  一致、深层 HP 平移条带与重新完整渲染逐像素一致。
- **缩放占位与显示变换**：`PreviewDisplayTransform` 把当前视口像素仿射映射到上一帧纹理
  像素；平移/缩放/改窗口尺寸时 UI 立即变换旧图（未覆盖区域保持背景色），新帧到达后重置。
  旧帧只在当前缩放与帧自身缩放相差不超过 4 倍时复用；超过（放大到只剩少量旧像素，或缩小
  到很小一块）即弃用旧纹理并显示“正在渲染预览…”占位，直到新帧到达，动画播放同理。
  深层缩放时不再用交互式直接草稿（块状）覆盖旧清晰帧，而是保留缩放后的旧帧直到停止交互后
  CPU HP 细化帧到达。
- **深度/精度判定**（`compute_view_precision`）：按实际坐标数组计算相邻像素的 double/float
  ULP 间距。`float64` 低于 `perturbation_threshold_ulps`（默认 4）、`float32` 低于阈值
  或小于 2 ULP、`double-single` 低于 256 个 double ULP 时视为需要高精度深路径：
  - 非交互请求且 HP 已构建：计算/复用主参考 + 4 辅参考高精度轨道（按最深缩放选择位数，
    `orbit_max_zoom` 使动画播放期间轨道只构建一次），CPU 渐进帧使用 BLA/SA 与多参考
    glitch/提前逃逸回退；状态显示 `CPU HP/BLA+SA` 或 `CPU HP perturbation`。
  - HP 未构建或不可用：继续直接渲染但在侧边栏状态标记 `precision limited`。
  - 预览中勾选 **Force GPU BLA** 且参考轨道/BLA 可用时，会强制走 GPU BLA/SA；失败时禁用
    GPU 扰动并回退 CPU BLA，同时提示原因。
  - GPU 后端在直接渲染或扰动失败后会被禁用并回退 CPU，点击 **Retry GPU backend** 重新尝试。
- **默认精度**：预览默认 `double-single`（GPU 约 48 位、CPU 自动回退 float64），在消费级
  FP64 很慢的显卡上也能实时平移/缩放；深度超过 double-single 能力后按上述策略由 CPU HP
  接管或给出精度警告。

## 模块与测试

- `src/ProgressiveRenderer.{h,cpp}`：与 UI 无关的渐进渲染/取消/最新帧管线。
- `src/PreviewController.{h,cpp}`：交互、动画与设置状态机，可无显示单元测试。
- `src/PreviewConfig.{h,cpp}`（`mandelbrot_explorer_config` 静态库）：无 GUI 依赖的 TOML 预览
  配置序列化/加载（校验、原子写入、平台默认路径与 `MB_PREVIEW_CONFIG` 覆盖）、内置预设与书签
  结构；与 CLI 共用 `src/ConfigFile.{h,cpp}` 的 `RenderJobConfig` 与 `ColorSettings`，并提供
  `PreviewConfig` 与统一 `RenderJobConfig` 的相互转换。TOML 使用仓库内置的 header-only
  `toml++`（`third_party/tomlplusplus/`），核心库/C ABI 不链接该库。
- **统一配置（GUI/CLI）**：左侧面板的 Config file 区域填写路径后点击 **Export config** 导出当前
  渲染/配色/动画/视频导出参数，或点击 **Import config** 导入 CLI 或 GUI 导出的 TOML 配置文件；
  导入会应用渲染/配色/动画/导出参数，同时保留当前侧边栏、语言、书签与单帧输出路径。启动参数
  `--config <file>` 可直接导入；`MandelbrotExplorerCLI --config <file>` 和
  `--export-config <file>` 使用同一 TOML 格式与解析器（详见 README 的“统一配置文件（GUI/CLI）”
  一节）。
- `src/PreviewImageExport.{h,cpp}`：无 OpenCV 依赖的 RGB 帧导出（PNG stored deflate / 24 位
  BMP），预览核心与 headless 构建同样可用。
- `src/PreviewVideoExport.{h,cpp}`：OpenCV 视频导出 worker（`-DMANDELBROT_EXPLORER_WITH_VIDEO=ON`
  时构建），支持 HP/BLA/SA、GPU/CPU 后端、编码器质量、进度、取消与原子替换输出文件。
- `src/PreviewApp.cpp`：GLFW/ImGui/OpenGL 前端、预设/书签/导出 UI、DPI/图标/标题栏进度、
  侧边栏开关（H）、无边框窗口全屏（F11）、导出分辨率输入与 `--selftest`。
- `src/PreviewSelftest.{h,cpp}`：headless 冒烟测试，覆盖 CPU 渐进、交互、动画、调色板、
  GPU/回退、深层精度路径、预设、PNG 导出与 TOML 配置往返。
- `tests/preview_tests.cpp`（ctest `preview`）：覆盖渐进阶段、取消/最新帧优先、增量平移
  （重叠区复用、新条带像素数、深层 HP 平移与新鲜渲染一致）、显示变换（平移/缩放/帧到达
  复位、缩放差超过 4 倍时弃用旧帧）、控制器、配置往返（缺失/损坏文件、书签、导出设置）、
  PNG/BMP 逐像素与 CRC 校验、内置预设与 selftest；GUI 开启时 ctest `preview_selftest` 运行
  `MandelbrotExplorer --selftest`。`gpu_tests` 比较 GPU 与 CPU 的
  `generate_region` 输出（float32/double-single/float64 逐字节一致），`mandelbrot_tests`
  验证 region 与整帧裁剪一致，`high_precision_tests` 验证 `shift_center` 深缩放精度。
  `preview_video_tests`（ctest `preview_video_export`）用 128×128、4 帧动画验证后台导出、
  进度状态、输出 FPS/文件、质量参数校验、立即取消清理临时文件与不可用编码器跳过逻辑。

## 手动验收记录

RTX 5060 Laptop（Windows，CUDA + HP 构建，MPFR/GMP 已启用）窗口：

- 默认 `double-single` + `auto`（CUDA）在 zoom 0.8 为 `GPU realtime`，vsync 约 120 FPS，
  帧耗时约 2.4–2.7 ms；
- 动画播放（`Space`）推进时间轴与缩放，侧边栏显示 `stage 1/1`、`cuda` 设备与约 2.4 ms；
- 慢速拖动平移时中心坐标连续更新，重叠区域复用旧帧、仅渲染新条带；松开后侧边栏状态为
  `cached frame`，帧耗时降到约 1.8 ms；
- 滚轮缩放以光标为中心，旧帧经显示变换缩放/定位，新帧到达后替换；深缩放（`float64`）
  停止交互后自动切到 `CPU HP/BLA+SA` 并细化为清晰图像。

## 验收清单（GUI 完善项）

以下清单已在当前构建上逐项验证通过（2026-12-17）：

- [x] 启动后窗口图标、DPI 缩放正常；关闭再启动能恢复上次设置/视图/导出分辨率/侧边栏宽度与书签。
- [x] 拖动侧边栏右边缘可调整宽度（无宽度输入框，悬停显示水平调整光标），隐藏/显示与拖动均不改变
      预览画面大小或视角；窗口过窄时宽度被限制在可用范围内。
- [x] 左右方向键轻按逐帧、长按按动画 FPS 连续播放并在松开后细化；`Space` 播放动画时慢渲染下
      仍持续更新画面；旧帧缩放差超过 4 倍时不再拉伸显示，改为渲染中占位。
- [x] 导出分辨率默认 1920×1080 且可修改，图片与视频按该分辨率生成；预览画面始终贴合窗口；
      H 显示/隐藏侧边栏且画布无左上角小字；F11 切换无边框窗口式全屏（不改显示模式/不影响其他程序）
      并可恢复窗口。
- [x] 内置预设可切换视角；保存/跳转/删除书签后重启仍保留。
- [x] **Export current frame** 在最终帧到达后写出 `.png`/`.bmp`，图片内容与当前预览一致。
- [x] 视频导出可选择默认/自定义质量，标题栏显示进度；取消或失败不留下输出/临时文件；
      导出视频的播放时长与设定 FPS/时长一致。
- [x] `WITH_GUI=ON, WITH_VIDEO=OFF` 构建下图片导出、预设、配置与视频禁用提示正常。
