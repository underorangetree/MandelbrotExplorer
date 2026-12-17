# MandelbrotExplorer 路线图

本文档列出通往 1.0 的计划。1.0 的目标：**稳定的公开面（CLI / C ABI / Python / CMake 包）+ GUI +
GPU 加速（CPU 预览、GPU 实时渲染）**。GUI 与 GPU 都是可选组件：核心库保持零依赖，headless、Python
wheel 与现有 CI 不受影响。

## 当前状态（2026-12-17，0.8.0 已发布）

- `v0.8.0` 已发布：GitHub Release + PyPI（`mandelbrot-explorer` 0.8.0，Trusted Publishing）；
  包含 Linux/Windows/macOS wheel、三平台 GPU 应用包、Windows NSIS 安装器与 `SHA256SUMS-*.txt`。
- `v0.7.0` 已发布：GitHub Release + PyPI（`mandelbrot-explorer` 0.7.0，Trusted Publishing）。
  Release 附带三平台 GPU 应用包（Windows/Linux 带 Vulkan，macOS 经 MoltenVK）与三平台 wheel；
  CLI、C ABI 共享库、视频 API、Python 绑定、CMake 包与 CPack 均已就绪。
- 里程碑 A（GPU 后端）已完成，细节见下节；0.7 的 wheel 带 Vulkan（Linux/Windows，macOS wheel
  仍为 CPU-only），release 应用包带 Vulkan（macOS 经 MoltenVK）。
- 里程碑 B（0.8）与里程碑 C（GUI，已并入 0.8，不再单独发 0.9）功能已随 `v0.8.0` 发布：高精度中心、
  `mpfr_float` 完整中心参考轨道（高精度偏移突破 1e30）、AVX2/标量扰动、BLA 跳块、glitch
  检测、CPU+GPU 多参考 rebasing、独立多项式 SA（AVX2/AVX-512/NEON 与 Vulkan/CUDA GPU）、
  GPU BLA/SA 自动策略、提前逃逸辅参考回退、Vulkan/CUDA double-single GPU 直接路径、共享
  `RenderSettings`、渐进细化渲染器、CPU 动画预览与 GPU 实时平移/缩放的可选
  `MandelbrotExplorer` 窗口（GLFW + Dear ImGui/OpenGL3 + glad）、视频导出进度/取消/
  质量选择、单帧图片导出、配置持久化与预设/书签。RTX 5060 Laptop 上已完成真实 GPU 手动
  验收；FP64 较快 GPU 的 8K 基准仍需相应硬件。
- CPU 提供 float32 内层计算选项（`--precision float32`），全部架构内核都有 float32 入口；
  CLI 默认 `--backend auto`（优先 CUDA/Vulkan，失败或 FP64 过慢时回退 CPU），C ABI/Python
  默认仍为 `cpu`。
- CI 全绿：Linux x64/ARM64（gcc/clang，含 ASan/UBSan 与覆盖率报告，不设硬门槛）、Windows MSVC、
  macOS 15+ arm64（`macos-15`，`macos-14` 已退役）；`v*` tag 自动构建 wheel、GPU 应用包、创建
  Release 并发布 PyPI。
- 加性演进机制已就位：`struct_size`、`SOVERSION`、语义化版本政策（见 README「公开 API 与版本策略」）。

## 里程碑 A：GPU 后端（0.7，已完成）

目标：可选的 GPU 渲染后端，结果与 CPU 内核一致、可自动回退。

- [x] 选型与依赖策略：以 **Vulkan compute** 为主（Windows/Linux/macOS，经 MoltenVK），CUDA 作为
      可选后端；运行时动态加载，无驱动/设备时回退 CPU，不新增硬依赖（保持核心零依赖与 wheel 可导入）；
      CMake 沿用现有模式加 `MANDELBROT_EXPLORER_WITH_GPU` / `MANDELBROT_EXPLORER_WITH_CUDA`（默认关）
- [x] 精度（0.7 范围）：FP64 与 FP32 内核、与 CPU 内核的逐位/容差对比、设备能力不足时的明确警告、
      `auto` 的 FP64 实测回退、float32 坐标 ULP 诊断（0 = 塌缩，< 2 = 严重量化）。
      double-single、扰动理论/系列近似与渐进细化移至 0.8
- [x] 精度/深度对照表（文档）：`docs/precision.md` 覆盖 FP32 / FP64 的坐标 ULP 上限、默认动画的
      运行时 ULP 与 f32/f64 实测差异；0.8 随 double-single / 扰动一起扩展
- [x] 接口（全部加性）：CLI `--backend cpu|gpu|vulkan|cuda|auto`（`--kernel` 保留）、C ABI 扩展、Python 参数
- [x] 渲染目标抽象：CPU/GPU 共用 `FrameTargets`/`FrameJob`/`RenderBackend`；预览调度与渐进细化随 0.8
- [x] 多 GPU 设备选择：CLI `--device`、C ABI `mb_set_device`/`mb_get_device` 与一次性/视频参数、
      Python `device=`/`set_device()`；`-1` 时先看 `MB_GPU_DEVICE`/`MB_CUDA_DEVICE`，再按独显优先
- [x] 显存受限时的分块/行带渲染：`RenderBackend::tile_rows`，框架按行带切片上传/调度/回读，
      带失败时整帧回退 CPU
- [x] 健壮性：device lost/驱动错误 → 禁用 GPU、回退 CPU 并提示一次（C ABI/Python 可查询原因）
- [x] 测试与基准：无 GPU 时跳过（沿用 exit 3 机制）；CI 用软件 Vulkan（lavapipe）跑功能冒烟、
      CUDA 编译 job；GPU/CPU 一致性基准；benchmark smoke 输出性能基线
      （**CI 边界**：不包含真实 GPU、device lost、真实 CUDA 执行或性能门槛，详见 README/AGENTS）
- [x] Python wheel 带 Vulkan：Linux（manylinux，auditwheel 打包 loader）与 Windows（随包 `vulkan-1.dll`），
      macOS wheel 保持 CPU-only（GPU 需源码构建 + MoltenVK）

## 里程碑 B：预览、实时渲染与深缩放精度（0.8）

- [x] double-single 仿真（两份 FP32，约 48 位）GPU 精度路径：Vulkan `mandelbrot_ds.comp`
      （`precise` + Dekker two-product，不依赖 FP64）与 CUDA `mandelbrot_ds`（`float2`）；
      CLI `--precision double-single|ds`，CPU 自动回退 float64；`gpu_tests` 在 `1e6`/`1e9`
      与 CPU float64/float32 对比（Vulkan lavapipe/CUDA RTX 5060 均通过）；`strategy_benchmark`
      输出 GPU direct f64/f32/double-single 行。CPU 参考轨道已围绕完整高精度中心计算并存储
      double，不再需要 double-double 轨道来突破 1e30
- [x] 高精度中心输入 + 参考轨道：CLI `--center` 十进制字符串，Boost.Multiprecision `mpfr_float`
      （MPFR/GMP）按最深视角自动选位数；可选 `MANDELBROT_EXPLORER_WITH_HP=ON`，核心库/C ABI 零依赖
- [x] 扰动路径：参考轨道 \(Z_0=0\)，每像素 `double` 偏移迭代；按 f64/f32 ULP 自动切换，
      参考轨道提前逃逸时回退 `double`；标量参考实现 + AVX2 四路内核
- [x] 策略基准：`strategy_benchmark` 比较 direct f64/f32 与扰动的准确性和性能（相对 MPFR 参考），
      初始结果显示 AVX2 扰动比标量扰动快约 4.5–4.9 倍，相对 SIMD f64 慢约 2.3–3.5 倍
- [x] BLA（bivariate linear approximation）表 + CPU BLA 行内核（标量参考、AVX2 四路、
      AVX-512 八路 opt-in、NEON 两路）：长参考轨道/长迭代视角自动启用；默认中心 `1e16`、
      `maxiter=1000` 时约 0.41 ms，比 direct f64 快约 20×；AVX2 BLA 比标量 BLA 快约
      6.4–8.1 倍，测试视角迭代数一致
- [x] glitch 检测（`|Z+z|^2 < 1e-8 |Z|^2`）与 CPU+GPU 多参考 rebasing：主参考 + 4 个视口
      辅参考，标量 BLA 与 Vulkan/CUDA GPU（扁平化点/元数据缓冲）对 glitch 像素从 `iter=0`
      重算，全部失败才回退直接 double
- [x] 多项式级数近似（SA）：`SeriesApproximation` 构建器 + 标量/AVX2/AVX-512/NEON
      与 Vulkan/CUDA GPU BLA 接入；自动选择 4..8 项和最大有效 skip，按视角 `c_max`
      重建/缓存，CLI 默认启用（`MB_SERIES_APPROX=0` 关闭）；默认中心 `1e16`、
      `maxiter=2000` 时比 AVX2 BLA 快约 2×，周期 3 `maxiter=10000` 自动 4 项约 0.52 ms
- [x] SA 的 SIMD/GPU/自动策略与 GPU BLA/SA 自动选择（`GpuPolicy.h` / `MB_GPU_BLA`）
- [x] 提前逃逸回退：主参考提前逃逸时标量扰动先尝试 4 个辅参考从 `iter=0` 重算，全部失败
      才回退直接 double；`high_precision_tests` 覆盖 `c=0.26` 提前逃逸视角；独立多项式后续
      扩展保留为可选项（当前自动 4..8 项 SA 已满足基准）
- [x] Vulkan GPU BLA：参考轨道/BLA 表上传、`mandelbrot_bla.comp`、`render_perturbation()`；
      lavapipe 下与 CPU 标量 BLA 逐像素一致（含行带）
- [x] CUDA GPU BLA：`mandelbrot_bla_f64`、PTX 嵌入、驱动 API 缓冲；RTX 5060 下与 CPU
      标量 BLA 逐像素一致（含行带）
- [x] GPU BLA/SA 实测与自动策略：RTX 5060 上 1080p/4K/8K 的内部/边界视角 CPU 仍更快
      （FP64/FP32 ≈ 1/18），自动策略仅在 FP64 较快且 4K/8K 时选 GPU；`--gpu-bla` 可强制
- [x] 高精度偏移：参考轨道围绕完整高精度中心计算并存储 double，像素只加视口偏移；
      `high_precision_tests` 覆盖 `1e35` Misiurewicz 边界逐像素 MPFR 对比（`strategy_benchmark`
      在 `1e45` 边界同样一致），突破原 `1e30` 中心残余限制
- [x] 扰动完善：提前逃逸回退（见上）；RTX 5060 Laptop 上完成慢 FP64 消费卡相关验证
- [ ] FP64 较快 GPU 上的更多视角/8K 基准（本机无 FP64 较快 GPU，需额外硬件验证自动策略）
- [x] 渐进细化渲染路径：`ProgressiveRenderer` CPU 按 1/4 → 1/2 → 全分辨率逐级发布草稿/最终帧，
      GPU direct 单阶段；revision/latest-frame-wins；新非草稿请求取消当前渲染，连续草稿不
      互相取消避免饿死；过期帧不发布；`preview_tests` 覆盖阶段、取消/最新帧优先
- [x] CPU 预览：`MandelbrotExplorer` 窗口内观看缩放动画，支持播放/暂停/逐帧/时间轴跳转，
      交互/播放期间以 1/4 草稿保持响应，停止后细化
- [x] GPU 实时渲染：交互帧率下的平移/缩放；浅/中层 GPU direct（含 double-single/float32/
      float64），交互时跳过 HP 轨道；停止后按坐标 ULP 深度阈值转 CPU HP/BLA/SA 精细化或
      标记 `precision limited`；GPU 失败禁用并回退 CPU，可重试
- [x] 预览视频导出：Video export 区域选择输出路径/编码器并生成动画，后台进度条显示帧数、
      渲染 FPS/ETA，可取消；临时文件成功后才替换目标；`preview_video_export` 测试
- [x] 交互：拖动平移（子像素累积、深缩放 MPFR 中心更新，仅渲染新暴露条带并复用旧区域）、
      滚轮以光标为中心缩放（旧帧显示变换复用至新帧/HP 细化完成，缩放差超过 4 倍即弃用旧帧）、
      左右方向键逐帧（长按按动画 FPS 连续播放，按住草稿、松开最终帧）、双击/R 重置、即时调整
      maxiter（可直接输入数字）/后端/精度/调色板/内核/线程/多参考/GPU BLA；动画播放仅在
      渲染线程空闲时请求下一帧草稿，慢渲染下仍持续更新
- [x] 侧边栏性能信息：帧率、单帧/草稿耗时、阶段进度、后端与设备、状态与精度警告（不再使用
      画布左上角 HUD 小字）；侧边栏覆盖在左侧而不改变画面大小/分辨率；H 显示/隐藏侧边栏；
      侧边栏宽度仅通过拖动右边缘调整并持久化；F11 切换无边框窗口式全屏（不改显示模式）；
      预览画面贴合窗口；导出分辨率可修改（默认 1920×1080，图片与视频导出共用）
- [x] GUI / CLI / 库共用同一份配置结构：`src/RenderSettings.h`（CLI `RenderConfig` 继承它，
      `ProgressiveRenderer`/`PreviewController` 直接使用）

## 里程碑 C：GUI（并入 0.8）

原计划 0.9 的 GUI 工作与 0.8 合并发布，避免连续两个小版本；GUI 仍是默认关闭的可选组件。

- [x] 框架选型：Dear ImGui + GLFW + glad/OpenGL3；CMake 加 `MANDELBROT_EXPLORER_WITH_GUI`（默认关）
- [x] 功能：视角与动画参数（中心、起止缩放、时长、fps）、质量（maxiter）、后端选择、预览窗、
      渲染/导出视频（编码器/质量）、导出单帧图片、进度与取消、错误提示
- [x] 配置持久化：上次设置、预设点（书签）；内置著名坐标预设库
- [x] 应用细节：Windows DPI 感知、窗口图标、标题栏进度、F11 无边框窗口全屏、H 侧边栏开关、
      可修改导出分辨率（默认 1920×1080，图片与视频导出共用；预览贴合窗口）；Windows 非文本
      输入时解除 IME 关联以兼容中文输入法单键快捷键；构建目录统一 `build/平台-构建方式-模块`
- [x] 打包：GUI 作为可选组件（不影响 core/wheel/headless）；CPack/应用包 workflow 启用
      `WITH_GUI=ON`，Windows 随包 `glfw3.dll` 与可选 NSIS 安装器，Linux `package_linux_app.sh`
      处理预览可执行文件，Linux/macOS 通过 vcpkg 静态链接 GUI 依赖
- [x] 可选 Windows 安装器（NSIS 3）：`packaging/windows/installer.nsi` +
      `tools/build_windows_installer.ps1`，默认按用户安装到
      `%LOCALAPPDATA%\Programs\MandelbrotExplorer`（无需管理员/UAC）、中英文界面、开始菜单与可选
      桌面快捷方式、可选 C ABI 开发文件、HKCU 卸载项、`/S` 静默安装/卸载；Windows workflow 打包
      并上传 `-setup.exe`（与 zip/tar.gz 同一 SHA256SUMS），`tools/smoke_test_windows_installer.ps1`
      静默安装/冒烟/卸载验证。当前未签名，下载后仍可能触发 SmartScreen
- [x] 测试：CI 编译 GUI + headless 冒烟（三平台 workflow 已在 GitHub 验证，`v0.8.0` 全绿；
      本地 `preview_selftest`/`preview_tests` 亦覆盖），人工验收清单
- [x] 中英双语界面：界面/渲染/预设书签/动画/图片与视频导出/叠加显示、侧边栏状态与常见状态/错误提示
      均可切换英文/中文；默认自动跟随系统语言，选择随配置持久化；自动加载系统 CJK 字体

## 0.7 发布条件（已完成）

- [x] 版本升到 `0.7.0`：`CMakeLists.txt`、Python `__version__`、`CHANGELOG` 已更新
- [x] 打 `v0.7.0` tag（触发 Release + PyPI）
- [x] wheel 带 Vulkan：Linux/Windows 构建启用 `MANDELBROT_EXPLORER_WITH_GPU=ON` 并打包 loader；
      macOS wheel 明确为 CPU-only
- [x] 多 GPU 设备参数与显存分块
- [x] 精度/深度对照表（FP32/FP64，`docs/precision.md`）
- [x] CI 边界写入 README/AGENTS：只做软件 Vulkan + 编译验证，真实 GPU 由手动/自建 runner 验证
- [x] 全平台 CI 绿灯后由 tag 触发 Release + PyPI
- [x] GitHub Release 附带三平台 GPU 应用包与 SHA256 校验；PyPI 发布在 Release 成功后执行

## 0.8 发布条件（计划）

- [x] 版本升到 `0.8.0`：`CMakeLists.txt`、Python `__version__`、`CHANGELOG`、workflow 包名与发布文档
- [x] 里程碑 C（GUI）并入 0.8：可选预览窗口、视频导出/进度/取消/质量、单帧导出、配置持久化、
      书签与内置预设、DPI/图标/标题栏进度
- [x] 高精度中心输入、`mpfr_float` 参考轨道与 SIMD BLA 扰动路径可复现（`high_precision` 测试）
- [x] BLA 表与 glitch 检测接入（默认长迭代视角），相对 MPFR 边界视角 serious=0
- [x] 独立多项式 SA（SIMD/GPU/自动项数与 skip）、GPU BLA/SA 自动策略
- [x] CPU+GPU 多参考 rebasing（主参考 + 4 辅参考；Vulkan/CUDA 上传并在内核重算）
- [x] double-single GPU 一致性/精度测试（`gpu_tests` Vulkan lavapipe + CUDA RTX 5060；
      `strategy_benchmark` GPU direct 行与 MPFR 精度对比）
- [x] 渐进细化、CPU 预览与 GPU 实时渲染可取消/切换视角，并在真实 GPU 上完成人工验收
      （RTX 5060 Laptop CUDA：1280×800 窗口 double-single GPU realtime ~120 FPS，
      动画、暂停、拖动平移、滚轮缩放验证；验证记录见 `docs/preview.md`）
- [x] GUI 发布工程：CI 编译 GUI + `preview_selftest`，CPack/应用包启用 `WITH_GUI`（Windows 随包
      `glfw3.dll` 与可选 NSIS `-setup.exe` 安装器并做静默安装/卸载 smoke test），Linux/macOS
      GUI 依赖与打包/发布 workflow 已在 `v0.8.0` 全绿验证
- [x] 全平台 CI 绿灯后打 `v0.8.0` tag，wheel + GPU 应用包 + Windows 安装器 + Release/PyPI 已发布

## 其他 1.0 前可做（加性）

- [x] 缓动/速率选项（`smoothstep` | `linear`，CLI/C ABI/Python/GUI 同步）——匀速动画与 2x 帧复用需要
- [x] 统一配置：GUI/CLI 共用配置文件（导出/导入），便于复现某次渲染
- [x] 配色系统：调色板选择/自定义（2–16 色标，均匀或 `#RRGGBB@position` 显式位置）、分段线性查表的平滑迭代着色（默认关闭）、内部色；CLI/C ABI/Python/GUI 与 TOML 配置同步
- [x] 帧间复用：小有理缩放比 `p/q` 且逐位坐标吻合的可复用像素占比达到阈值（默认 3%，按实际验证比例；`MB_FRAME_REUSE_THRESHOLD` 可调）时，CPU direct 路径只渲染非复用像素并复用上一帧，输出逐位一致；CLI/预览视频/C ABI 视频自动接入；GPU/BLA 扰动路径暂不启用
- [x] 仓库内 vcpkg overlay port（`ports/mandelbrot-explorer/`；默认构建 C ABI 核心库，feature：`video`/`gpu`/`hp`/`gui`，支持 `--overlay-ports` 与官方 registry 提交流程；官方 `microsoft/vcpkg` 提交仍待发布新 tag 后进行）
- [x] 文档：GUI 使用说明（`docs/gui.md`，含预览窗口截图与缩放动画 GIF，README 已引用）、GPU 后端与精度/深度限制说明（`docs/gpu.md`、`docs/precision.md` 快速选择/限制总览、`docs/high-precision.md` 交叉链接）

## 1.0 判定

- 里程碑 A/B（含并入的 C：GUI）完成，公开面（CLI/C ABI/Python/CMake 包）只做加性演进；
- 发布流程复用现有 tag → wheel + GPU 应用包 → GitHub Release → PyPI 自动化；
- `SOVERSION` 跟随主版本（1.0.0 → `libmandelbrot_explorer.so.1`）。

## 非目标（1.0 前不考虑）

- 自定义分形公式（Mandelbrot 之外）
- 移动端 / Web 端
