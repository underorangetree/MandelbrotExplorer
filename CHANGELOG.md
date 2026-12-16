# 更新日志

本项目遵循[语义化版本](https://semver.org/lang/zh-CN/)；变更记录格式参考
[Keep a Changelog](https://keepachangelog.com/zh-CN/1.1.0/)。

## [0.8.0] - 2026-12-16

### 新增

- 可选高精度深缩放（`-DMANDELBROT_EXPLORER_WITH_HP=ON`）：CLI `--center` 保留十进制字符串，
  使用 Boost.Multiprecision 的 `mpfr_float` 后端（MPFR/GMP）按最深视角计算参考轨道；`float64`
  坐标间距不足 `--perturbation-threshold`（默认 4）ULP 的帧改用 AVX2（无 AVX2 时标量）CPU
  扰动。参考轨道只依赖普通 `double` 数组，核心库与 C ABI 不链接 MPFR。
- `Mandelbrot::float64_min_step_ulps()`：与 float32 诊断对应，报告相邻 double 坐标的 ULP 间距。
- `--perturbation-threshold <ulps>`：控制 float64/float32 坐标间距低于多少 ULP 时切换到扰动路径
  （默认 4，范围 1..1e9），便于按精度/性能要求调优。
- `strategy_benchmark`：在 HP 构建中比较 direct float64、direct float32 与扰动路径的
  准确性和性能（以 MPFR 直接迭代为参考）；设置 `MB_BACKEND` 时额外输出 GPU direct
  float64/float32/double-single 行，便于在消费级 GPU 上对比 FP64/FP32/double-single。
- 扰动内核新增 AVX2 四路 double 实现（无 AVX2 时回退标量），标量实现作为逐位参考；
  首轮测试中 AVX2 相对标量扰动快约 4.5–4.9 倍。
- 新增 BLA（bivariate linear approximation）表与 CPU BLA 行内核（`bla-scalar` 保留标量参考）：
  长参考轨道且 `maxiter >= 256` 时自动启用；深缩放内部视角可跳过大量迭代，边界视角的收益
  取决于 `maxiter` 和帧内逃逸分布。
  首轮测试中 `1e16` 默认中心、`maxiter=1000` 时约 0.41 ms，比 direct f64 快约 20×；
  AVX2 BLA 比标量 BLA 快约 6.4–8.1 倍，测试视角下逐像素迭代数一致。
- BLA 内核扩展到 AVX-512（八路，`bla-avx512` opt-in）与 NEON（两路，AArch64 默认）；
  AVX2 仍是 x86 默认。AVX-512 通过 Intel SDE、NEON 通过 qemu-aarch64 完成开发期
  逐像素一致性验证。
- Vulkan 后端新增 BLA 扰动管线：扁平化 BLA 表 CSR 上传、参考轨道上传、
  `mandelbrot_bla.comp`、`RenderBackend::render_perturbation()`，失败回退 CPU BLA；
  lavapipe 下与 CPU 标量 BLA 逐像素一致（含行带）。
- CUDA 后端新增 `mandelbrot_bla_f64` BLA kernel、驱动 API 缓冲和 PTX 嵌入；
  RTX 5060 下与 CPU 标量 BLA 逐像素一致（含行带）。GPU 扰动（BLA/SA）选择策略：
  CLI 默认 `MB_GPU_BLA=auto`（仅 FP64/FP32 >= 0.25 且 4K/8K 大帧自动用 GPU，
  慢 FP64 消费卡走 CPU）；`--gpu-bla`/`MB_GPU_BLA=on` 强制 GPU，`off` 关闭。
- 多项式级数近似（SA）：`SeriesApproximation` 构建器接入标量/AVX2/AVX-512/NEON
  四路/八路/两路 double Horner 求值与 BLA 步进；Vulkan shader 与 CUDA kernel 新增
  `SeriesApproximationGpu` 上传和 SA Horner 求值；`build_auto_series_approximation`
  在 4..8 项中自动选择最大 skip 与最少项数，`Mandelbrot` 按当前视角 `c_max = 3/zoom`
  自动重建/缓存，CLI 默认启用（`MB_SERIES_APPROX=0` 关闭，`_EPS`/`_TERMS` 调参）。
  自动 4 项下周期 3 `maxiter=10000` 640×360 单线程约 0.52 ms/帧；真实 GPU 基准
  （RTX 5060 Laptop，1080p/4K/8K）中 CPU BLA/SA 仍最快，`strategy_benchmark` 支持
  `MB_BACKEND` 输出 GPU 扰动行。`tools/compare_frame_times.py --sa` 支持把
  direct/BLA/SA 三路耗时画在同一张对比图中。
- 高精度深缩放精度提升：参考轨道改为围绕完整高精度中心计算并存储为 double，像素扰动
  只使用视口内偏移（不再把中心残余 `C_lo` 加到偏移上丢失 `1e30` 以下的像素信息）；
  `high_precision_tests` 新增 `1e35` Misiurewicz 边界逐像素 MPFR 对比，`strategy_benchmark`
  在 `1e45` 边界同样一致；移除 CLI 的 `1e30` 精度警告。中心字符串仍需提供足够十进制位数。
- BLA 路径新增 glitch 检测（`|Z+z|^2 < 1e-8 |Z|^2`）与 CPU+GPU 多参考 rebasing：
  `compute_reference_orbit_set` 生成主参考 + 4 个视口四角辅参考，
  `Mandelbrot::set_reference_orbits` / `ReferenceOrbitSet` 接入；标量 BLA 与
  Vulkan/CUDA GPU BLA（绑定 8/9 扁平点/元数据缓冲或 CUDA 设备缓冲）对 glitch 像素按辅参考
  从 `iter=0` 重算，全部失败才回退直接 double；AVX2/AVX-512/NEON 组回退标量处理。
  CLI 默认启用（`MB_MULTI_REFERENCE=0` 关闭）；GPU 多参考 glitch 测试在 lavapipe/RTX 5060
  逐像素通过。参考轨道提前逃逸时，标量扰动先尝试辅参考从 `iter=0` 重算，全部失败才
  回退直接 double；GPU 提前逃逸路径回退 CPU 处理。
- double-single GPU 直接路径：Vulkan（`shaders/mandelbrot_ds.comp`，使用 `precise` 与
  Dekker two-product，不要求 `shaderFloat64`）与 CUDA（`mandelbrot_ds`，`float2`）用两份
  FP32 表示约 48 位坐标精度；CLI `--precision double-single|ds`（CPU 自动回退 float64）。
  `gpu_tests` 在 `1e6`/`1e9` 与 CPU float64（及 float32 对照）比较，Vulkan/CUDA 均通过；
  RTX 5060 Laptop 上 1080p `maxiter=1000` `1e6` 实测：GPU float32 4.50 ms、GPU
  double-single 20.98 ms、CPU float64 52.00 ms、GPU float64 121.94 ms；`64×64`
  `maxiter=512` 相对 MPFR 的 exact 比例：GPU double-single 99.68%（serious=3），
  GPU float32 53.03%（serious=328），GPU float64 99.93%（serious=1）。
- 配色选项：`--palette blackbody|grayscale|classic` 与 `Mandelbrot::set_palette()`，
  CLI、核心库与预览窗口共用；预览默认使用 double-single 以在消费级 GPU 上获得实时帧率。
- 共享配置结构 `src/RenderSettings.h`：CLI 的 `RenderConfig` 继承 `RenderSettings`，预览
  `ProgressiveRenderer`/`PreviewController` 直接使用同一结构，避免 CLI/GUI 行为漂移。
- 渐进细化渲染路径（`src/ProgressiveRenderer.{h,cpp}`）：CPU 路径按 1/4 → 1/2 → 全分辨率
  依次发布草稿与最终帧，GPU direct 路径整帧单次渲染；请求带 revision，取消当前非草稿帧、
  草稿间不互相取消以避免连续交互饿死工作线程，过期帧不发布；支持 deep/float32/
  double-single 精度判定、HP 参考轨道缓存、提前逃逸、多参考、SA 与可选强制 GPU BLA；
  失败 GPU 后端被禁用并回退 CPU，`reset_backend()` 可重试。
- 交互式预览核心（`src/PreviewController.{h,cpp}`）：平移/以光标为中心缩放、交互结束
  自动细化、动画播放/暂停/跳帧/拖动时间轴、即时调整 maxiter/后端/精度/调色板/内核/
  线程/多参考/GPU BLA、HUD 帧率/耗时/阶段/后端/设备/状态/精度警告；无显示环境可运行
  `run_preview_selftest()`。
- 可选预览窗口 `MandelbrotExplorer`（`-DMANDELBROT_EXPLORER_WITH_GUI=ON`，默认关）：
  GLFW + Dear ImGui（OpenGL3 后端）+ glad/OpenGL；UI 线程 + 渲染工作线程，只上传 RGB
  纹理，不直接依赖 Vulkan swapchain；左侧控制面板 + 图像画布 + HUD；鼠标拖动平移、滚轮
  以光标为中心缩放、双击/`R` 重置视角、`Space` 播放/暂停、左右方向键逐帧、`H` 开关 HUD；
  `--selftest` 无窗口冒烟测试。vcpkg 依赖：`imgui[glfw-binding,opengl3-binding]`、`glfw3`、
  `glad`；核心库、C ABI、Python wheel 与 headless 构建不受影响。
- 预览动画区域新增 **Set current as end** 按钮：直接把当前视角（中心与缩放）设为动画终点，
  当前画面不跳变；`PreviewController::set_animation_end_to_current()` 可供 headless 使用。
- 预览新增后台视频导出（`src/PreviewVideoExport.{h,cpp}`，仅在
  `MANDELBROT_EXPLORER_WITH_VIDEO=ON` 时构建）：左侧 Video export 区域可填输出路径、
  选择编码器与质量（编码器默认或 0–100）并点击 **Generate video**，使用当前动画参数
  （中心、起止缩放、时长、FPS）、视口分辨率与渲染设置（含 HP/BLA/SA、GPU/CPU 后端、
  调色板/精度）；进度条与窗口标题栏显示进度/帧数/渲染 FPS/ETA，支持取消。先写同目录
  临时文件，成功后原子替换目标，失败/取消不留半成品。修复预览导出把 FPS 与时长参数传反
  导致视频播放速度错误的问题；`preview_video_tests`（ctest `preview_video_export`）覆盖
  4 帧小视频导出、进度、输出 FPS、质量校验与立即取消清理。
- 预览新增 **Frame export**：`src/PreviewImageExport.{h,cpp}` 提供无 OpenCV 依赖的 RGB 帧
  写出（PNG 使用 stored deflate 块，或按扩展名写 24 位 BMP）；点击 **Export current frame**
  等待当前视角最终帧到达后导出，导出期间禁用按钮，视角改变时取消。`preview_tests` 逐像素
  校验 PNG/BMP 输出与 PNG CRC。
- 预览新增 **Presets & bookmarks** 与配置持久化：`src/PreviewConfig.{h,cpp}` 保存/加载
  上次渲染/动画/导出设置、当前视图、HUD 开关和用户书签，带格式校验与临时文件原子替换；
  内置 Seahorse Valley、1e6/1e12 深缩放、Misiurewicz 1e35、Elephant Valley、Triple Spiral、
  Scepter Valley 等预设。配置文件默认位于平台配置目录，可用 `MB_PREVIEW_CONFIG` 指定路径。
- 预览窗口完善：Windows 启用 Per-Monitor V2 DPI 感知并按内容缩放 ImGui，生成窗口图标，
  标题栏同步显示视频/单帧导出进度；`--selftest` 扩展覆盖预设、PNG 导出与配置往返。
  里程碑 C（GUI）并入 0.8 发布路线，不再单独保留 0.9。
- CI/打包接入 GUI：`cmake-linux.yml`、`cmake-windows.yml`、`cmake-macos.yml` 启用
  `MANDELBROT_EXPLORER_WITH_GUI=ON` 并运行 `preview_selftest`；新增 `tools/setup_vcpkg_gui.sh`
  为 Linux/macOS 安装 vcpkg 的 `imgui[glfw-binding,opengl3-binding]`、`glfw3`、`glad`
  （Linux 补充 X11/OpenGL 构建依赖）；`python-wheels.yml` 的三个应用包 job 启用 GUI 并复制
  Windows `glfw3.dll`；`tools/package_linux_app.sh` 处理 `MandelbrotExplorer` 及其
  依赖；三平台应用包新增 `docs/preview.md` 与 `MandelbrotExplorer --selftest` 冒烟；
  平台 workflow 增加 `workflow_dispatch` 便于手动触发验证（wheel job 保持 GUI-free）。
- 构建目录统一与重组：所有构建统一放在 `build/` 下，目录名遵循
  `平台-构建方式-携带模块`（如 `build/windows-msvc-vs2026-cuda-hp-gui`、
  `build/windows-msvc-vs2026-gui-novideo`、`build/linux-gcc-gpu-hp-gui`、
  `build/macos-brew-gpu-hp-gui`；模块含 `base/gui/gpu/cuda/hp/novideo` 以及 CI 的
  `sanitize/coverage/lavapipe/package/wheel` 后缀）。`CMakePresets.json` 预设名与
  `binaryDir` 同步改为包含模块/`-base` 的新名称；CI workflow、manylinux 脚本、README 与
  docs 路径全部更新；根目录不再保留 `build-*` 目录（`.gitignore` 移除 `build-*/`）。
- 预览 `Max iterations / 最大迭代次数` 改为可直接输入数字的数值输入框（点击全选后输入，
  输入即应用，范围 1–1,000,000），不再只能拖动滑块或 Ctrl+点击修改。
- 预览动画交互与旧帧复用：长按左右方向键按动画 FPS 连续逐帧（轻按切一帧；按住期间用草稿帧，
  松开后请求最终帧）；动画播放只在渲染线程空闲时请求下一帧草稿，慢渲染时也能持续发布新帧，
  不再因每帧新请求让草稿全部过期而停在同一旧帧；旧帧仅在当前缩放与帧缩放相差不超过 4 倍时
  复用，超过后弃用旧纹理并显示“正在渲染预览…”占位，不再把少量旧像素拉伸到全屏。
- 预览侧边栏改为覆盖在完整窗口画布左侧，不再占用布局宽度：按 `H` 显示/隐藏侧边栏不会改变
  预览渲染分辨率、画面大小、位置或中心，侧边栏区域内的鼠标拖动/滚轮/双击不会透传到画布。
  侧边栏宽度可通过拖动其右边缘拖拽条调整（只能拖动修改，无宽度输入框；悬停显示水平调整
  光标，范围 260 像素至窗口宽度减 120 像素），宽度保存到配置 `sidebar_width`（默认 360，
  旧配置缺失时使用默认值），`preview_tests` 覆盖默认值与往返读写。
- 预览中文输入法兼容：Windows 上无文本输入焦点时临时解除窗口 IME 关联，使 `H` 等单键快捷键
  在中英文输入法开启时仍正常触发；点击 ImGui 输入框（`io.WantTextInput`）时恢复原 IME
  上下文以正常输入中文，退出时恢复（`imm32` 链接）。
- 预览界面调整：移除画布左上角 HUD 小字叠加；Overlay/叠加显示 区域改为 **Show sidebar
  (H)/显示侧边栏 (H)**（H 显示/隐藏整个侧边栏，性能与状态信息保留在侧边栏底部；旧配置
  `show_hud` 兼容读取为 `show_sidebar`）。新增 **Export resolution/导出分辨率** 区域，默认
  `1920x1080` 且可修改，供单帧图片与视频导出共用（视频宽高向下取偶）；预览画面仍按窗口画布
  大小渲染并贴合窗口。单帧导出改为后台 `ImageExporter`（`PreviewImageExport.{h,cpp}`）按当前
  视角与导出分辨率重新渲染并写出，可取消；`F11` 改为无边框窗口式全屏（铺满当前显示器工作区，
  不改变显示模式、不影响其他程序与任务栏），再次按 F11 恢复原窗口位置/大小。`preview_tests`
  增加默认 1920x1080 导出分辨率、导出器渲染/取消与旧侧边栏配置兼容测试。
- 预览窗口新增中英双语界面：顶部 **Language / 语言** 支持“自动（跟随系统）/English/中文”，
  面板标签/按钮/提示、HUD、常见状态与导出/图片错误信息均有中英文；选择保存到配置
  `language=auto|en|zh`（默认 `auto`，缺失字段兼容）。自动加载系统 CJK 字体（Windows
  微软雅黑/黑体/宋体、macOS PingFang/Heiti、Linux Noto CJK/文泉驿），无 CJK 字体时回退
  默认字体；MSVC 预览目标启用 `/utf-8` 保证中文字面量编码正确。`preview_tests` 覆盖
  语言字段往返与非法值拒绝。
- 预览交互改进：鼠标拖拽按子像素累积并以整像素平移，低速移动不再丢失；深缩放平移/缩放
  通过 `HighPrecision::shift_center`/`center_shift_pixels` 在 MPFR 中更新完整中心文本，
  突破 double 的亚 ULP 中心限制。新增 `Mandelbrot::generate_region()`（CPU direct、GPU
  direct、HP 扰动；GPU 三种精度与整帧逐字节一致）：仅平移时渲染器缓存最近全分辨率帧
  （`CachedSurface`），旧重叠区域直接移位复制，只计算新暴露条带（HP 模式沿用旧参考轨道
  anchor），松开后复用缓存且 `rendered_pixels == 0`。缩放时 `PreviewDisplayTransform`
  把上一帧按像素仿射映射到当前视野（平移/缩放/窗口变化期间立即复用旧图），深层缩放不再
  用块状直接草稿覆盖旧清晰帧，而是保持旧图缩放直到 CPU HP 细化帧到达。`PreviewFrame` 增加
  `zoom/center/text/incremental/rendered_pixels` 元数据；`preview_tests`、`gpu_tests`、
  `mandelbrot_tests`、`high_precision_tests` 覆盖增量平移、深层 HP 条带与新鲜渲染逐像素
  一致、显示变换和深缩放中心精度。
- 测试：新增 `preview_tests`（`preview` ctest，覆盖渐进阶段、取消/最新帧优先、控制器交互/
  动画/调色板/深度精度策略与 selftest）、GUI 构建的 `preview_selftest`、`cli_double_single`、
  `cli_palette`、HP 提前逃逸辅参考回退测试（`high_precision_tests`）、GPU double-single
  精度测试和 `strategy_benchmark` GPU direct 行。
- 可选 Windows NSIS 安装器（`MandelbrotExplorer-<version>-windows-x64-setup.exe`）：
  `packaging/windows/installer.nsi` + `tools/build_windows_installer.ps1`（需 NSIS 3，
  `/INPUTCHARSET UTF8` 支持中英文安装界面），默认按用户安装到
  `%LOCALAPPDATA%\Programs\MandelbrotExplorer`（无需管理员权限/UAC）、创建开始菜单快捷方式、
  可选桌面快捷方式和 C ABI 开发文件（头文件/库/CMake 包）、在 HKCU 注册“应用和功能”卸载项，
  支持 `/S` 静默安装与卸载，卸载保留 `%APPDATA%\MandelbrotExplorer` 用户配置。Windows 打包
  workflow 安装 NSIS 并将安装器与 zip/tar.gz 一起校验、上传与发布；新增
  `tools/smoke_test_windows_installer.ps1` 在静默安装后运行 CLI 与预览 `--selftest`，再静默
  卸载并验证目录/注册表/快捷方式清理。安装器当前未签名，下载后仍可能触发 SmartScreen。
- `--end-zoom` 上限提高到 `1e300`；极深缩放时 `animation_zoom` 使用 log 空间回退，避免
  `end_zoom / start_zoom` 溢出。

### 变更

- 可执行文件与 CMake 目标重命名：CLI 为 `MandelbrotExplorerCLI`（Windows
  `MandelbrotExplorerCLI.exe`，CMake 目标 `MandelbrotExplorerCLI`），GUI 预览窗口为
  `MandelbrotExplorer`（Windows `MandelbrotExplorer.exe`，CMake 目标 `MandelbrotExplorer`）；
  安装器开始菜单/桌面快捷方式改为 `Mandelbrot Explorer`，打包脚本、workflow、文档与测试同步更新。
- `classic` 调色板改为 HSV 彩虹循环：从红色开始（红→黄→绿→青→蓝→品红→红），
  按 `iteration % 360` 循环映射（不再随 `maxiter` 线性变化）；饱和度与亮度均为 0.8，
  避免原先的高饱和/霓虹感。
- C ABI/Python 的高精度字符串中心 API 尚未提供；库调用者仍使用 `double` 中心。
- 预览窗口的手动验收在 RTX 5060 Laptop（CUDA，Windows）完成：1280×800 窗口默认
  double-single GPU realtime 约 120 FPS（vsync，帧耗时约 2.4–6.5 ms），动画播放、暂停、
  拖动平移与滚轮缩放均正常。

## [0.7.0] - 2026-12-14

### 新增

- 可选 CUDA compute 后端（`-DMANDELBROT_EXPLORER_WITH_CUDA=ON`）：构建期用 nvcc 将内核编译为
  PTX 并嵌入二进制，运行期通过 CUDA Driver API 动态加载，只需 NVIDIA 驱动（不依赖 cudart DLL）。
  CLI `--backend cuda|gpu|vulkan|auto`：`gpu`/`auto` 优先 CUDA 再 Vulkan，`cuda`/`vulkan` 为显式
  选择；新增 `MB_CUDA_DEVICE`、`MB_CUDA_PROFILE`、`gpu_backend` 与 `cli_cuda` 测试。
- 可选 Vulkan compute 后端（`-DMANDELBROT_EXPLORER_WITH_GPU=ON`）：Vulkan 计算着色器直接写入
  颜色/迭代输出；设备优先独显，可用 `MB_GPU_DEVICE` 选择，GPU 失败时自动回退 CPU。`auto`
  会实测 FP64/FP32 比例，低于 1/8 时 float64 走 CPU；显式 GPU float64 会打印警告但仍运行。
  新增 `gpu_backend` 与 CLI 测试（无设备时跳过），benchmark 支持 `MB_BACKEND`。
- GPU 后端接入公开 API：C ABI 新增 `mb_set_backend` / `mb_get_backend` / `mb_backend_name` /
  `mb_device_name` / `mb_supports_fp64` / `mb_fp64_ratio` 与 `MB_GPU_UNAVAILABLE`；
  `mb_render_params.backend`、`mb_video_params.backend` 为追加的可选字段（新增 `reserved1`
  保护旧尾部填充）。Python 绑定新增 `Mandelbrot(..., backend=...)`、`set_backend()`、
  `backend`/`device_name`/`supports_fp64`/`fp64_ratio`，以及 `render_frame`/`render_image`/
  `write_video(..., backend=...)`。
- 新增 `mb_float32_min_step_ulps` / Python `float32_min_step_ulps`：按当前视角的实际 float32
  坐标给出相邻像素的 ULP 间距；CLI 的 float32 深缩放警告改为扫描实际坐标，区分“坐标塌缩”
  与“小于 2 ULP 的严重量化”，不再使用固定缩放阈值。
- GPU 失败处理：device lost/驱动错误时后端被禁用并立即回退 CPU，避免每帧重复失败；CLI 只警告
  一次，C ABI 新增 `mb_backend_failed`/`mb_backend_error`，Python 对应 `backend_failed`/
  `backend_error`。重新调用 `mb_set_backend`/`set_backend` 才会重试 GPU。
- Python wheel 带 Vulkan：Linux（manylinux，auditwheel 打包 Vulkan loader）与 Windows
  （随包 `vulkan-1.dll`）的 wheel 从 0.7.0 起包含 Vulkan 后端；没有可用驱动/ICD 时 `auto`
  仍回退 CPU。macOS wheel 保持 CPU-only，GPU 需源码构建 + MoltenVK。
- 多 GPU 设备选择：CLI `--device <index>`、C ABI `mb_set_device`/`mb_get_device` 与
  `mb_render_params.device`/`mb_video_params.device` 追加字段、Python `device=`/`set_device()`/
  `device` 属性；`-1` 表示默认（先看 `MB_GPU_DEVICE`/`MB_CUDA_DEVICE`，再按独显优先）。
- 显存受限时的行带分块渲染：后端可通过 `RenderBackend::tile_rows` 把一帧拆成多个行带，
  框架自动按带上传/调度/回读；某个带失败时整帧回退 CPU，避免大分辨率整帧分配失败。
- 新增精度/深度文档：`docs/precision.md` 给出 FP32/FP64 在不同中心量级与分辨率下的坐标 ULP
  上限、默认动画的运行时 ULP 间距与 f32/f64 实测差异；`tools/precision_table.py` 生成表格，
  `--check` 可手动校验 float32 值与库的 `float32_min_step_ulps` 一致（不设为 CI 硬门槛），
  `tools/precision_compare.py` 用于手动实测。
- CPU float32 计算选项：CLI `--precision float32`（默认 `float64`）。所有架构内核
  （scalar / AVX2 / AVX-512 / NEON）都新增 float32 入口，SIMD 每次迭代处理两倍像素；
  C ABI 新增 `mb_set_precision` / `mb_get_precision` 与 `mb_render_params.precision`
  （末尾追加的可选字段，向后兼容）、`mb_video_params.precision`；Python 绑定新增
  `Mandelbrot(..., precision=...)`、`set_precision()`、`render_frame(..., precision=...)`、
  `render_image(..., precision=...)` 与 `write_video(..., precision=...)`。
  float32 只有约 7 位有效十进制数字，仅适合浅层缩放；深缩放请使用默认的 float64。
- CLI 默认后端改为 `auto`：有可用 GPU 时自动尝试 CUDA/Vulkan，失败或 FP64 过慢时回退 CPU；
  C ABI/Python 的默认仍是 `cpu`。tag 发布新增 GPU release 包（Windows/Linux 带 Vulkan，
  macOS 经 MoltenVK），自动附加到 GitHub Release；main 推送的 CI 包同样带 Vulkan。

### 修复

- CI：release job 为 `gh release view/create/upload` 显式传入 `--repo "$GITHUB_REPOSITORY"`
  （该 job 不检出仓库，之前无法推断仓库，导致 v0.6.0 的 GitHub Release 创建失败）。
- CI：PyPI 发布启用 `skip-existing`，重跑 tag 构建不会因同名文件已存在而失败。

## [0.6.0] - 2026-09-30

首个包含 C ABI 共享库的版本：库、CMake 目标、头文件路径与环境变量均以项目名命名
（`mandelbrot_explorer` / `mandelbrot_explorer_video`），导出的 C 符号为 `mb_*`。
0.x 期间 C ABI 仍可能变动，破坏性变更会记录在本文件（`SOVERSION` 自 1.0 起跟随主版本号）。

### 新增

- 自定义视角：CLI `--center <X,Y>`、`--start-zoom`、`--end-zoom`；`mb_video_params` 追加
  `center_x/center_y/start_zoom/end_zoom`（可选字段，向后兼容旧调用者）；Python
  `write_video(..., center=…, start_zoom=…, end_zoom=…)`。每帧倍率由帧数推算（三次贝塞尔缓动），
  最后一帧精确到达结束缩放，两端相等即静态视角。
- 安装规则补全：`cmake --install` 现在也会安装 CLI 应用；Windows 上（vcpkg 预设）会把 OpenCV
  运行库连同其第三方依赖一起装到 `bin/`，安装目录可直接分发。
- 新增 `cpack` 分发包：Windows ZIP / 其他平台 TGZ，内含应用、库、头文件与 CMake 包配置。
- CMake 包支持：`cmake --install` 后可 `find_package(MandelbrotExplorer CONFIG)`，导入目标
  `MandelbrotExplorer::mandelbrot_explorer` 与 `MandelbrotExplorer::mandelbrot_explorer_video`
  （`SameMinorVersion` 版本校验；视频目标仅在 `MANDELBROT_EXPLORER_WITH_VIDEO=ON` 时提供）。
- C ABI 共享库 `mandelbrot_explorer`（`include/mandelbrot_explorer/mandelbrot_explorer.h`）：
  不透明 context 与一次性参数 API、BGR/RGB 颜色输出、int32 迭代数组输出、无外部依赖的
  BMP/PNM 写图、渲染取消；渲染核心不再依赖 OpenCV。
- 视频导出 API `mandelbrot_explorer_video`（`include/mandelbrot_explorer/video.h` 的
  `mb_write_video`），与 CLI 共用动画曲线（`src/ViewSequence.h`）与编码器名称映射
  （`src/VideoCodec.h`）。
- Python 绑定（`bindings/python`）：ctypes + numpy 零拷贝，支持颜色/迭代输出、写图与视频导出，
  无需编译。
- Python 打包：`bindings/python/pyproject.toml`、库 staging 脚本与 Linux/Windows/macOS 三平台
  wheel 构建工作流（Linux wheel 在 manylinux_2_28 容器内构建）；wheel 捆绑无 OpenCV 依赖的核心库，
  推送 `v*` tag 时自动创建 Release 并发布到 PyPI（Trusted Publishing），发布前校验 tag 与包/项目
  版本一致。
- CMake 选项 `MANDELBROT_EXPLORER_WITH_VIDEO`（默认 ON）：设为 OFF 时只构建无 OpenCV 依赖的
  核心库与 C ABI（Python wheel 即用此方式构建）。
- CLI 新选项：`--threads`、`--kernel`（新增 AVX-512 内核可选）、`--codec`、`--quality`、
  `-v/--version`。
- AVX-512 内核；NEON 内核与 AVX2 的结构和语义对齐。
- RelWithDebInfo 构建预设（优化 + 调试符号）。
- 文档：C ABI 使用教程（`docs/c-api.md`）、路线图（`ROADMAP.md`）、更新日志（本文件）。

### 变更

- 渲染与编码改为“帧缓冲池 + 写出线程”的生产-消费流水线，编码与渲染重叠执行。
- AVX2 内核重写：携带平方量、去掉累计掩码，避免寄存器溢出到栈。
- AVX-512 内核重写为双链结构。
- 头文件包含整理（补齐直接依赖、排序、架构守卫）。
- CI 权限最小化（`permissions: contents: read`）。
- CI：Linux/Windows/macOS 任务安装 numpy（`python_binding` 不再被跳过），新增 macOS、ASan/UBSan 与
  覆盖率门槛（行 >= 90%）任务；推送 `v*` tag 时自动创建 Release 并附带三平台 wheel。

### 修复

- 修复 AVX-512 内核在边界像素上与标量参考不一致的舍入问题。
- 修复 C 调用者传入非法枚举值时库内读取的未定义行为（C++ 侧枚举改为固定底层类型，
  sanitizer CI 发现）。
- 修复小尺寸视频渲染测试被误跳过的问题，并加强内核一致性测试（同时比较迭代数组）。
- 补齐错误路径与边界测试：行覆盖率 84% -> 92%（gcovr，Linux x64）。

## [0.5.0] - 2026-09-26

### 新增

- 首个正式发布：命令行视频生成器。
- 运行时分派的 SIMD 内核（标量 / AVX2 / NEON），多线程渲染（线程池 + 按行原子任务窃取），
  黑体辐射颜色映射，MP4 导出与平滑缩放动画。
- 参数校验与 `--help`；macOS（Homebrew）构建支持。

[0.8.0]: https://github.com/underorangetree/MandelbrotExplorer/compare/v0.7.0...v0.8.0
[0.7.0]: https://github.com/underorangetree/MandelbrotExplorer/compare/v0.6.0...v0.7.0
[0.6.0]: https://github.com/underorangetree/MandelbrotExplorer/compare/v0.5.0...v0.6.0
[0.5.0]: https://github.com/underorangetree/MandelbrotExplorer/releases/tag/v0.5.0
