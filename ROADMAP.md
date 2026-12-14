# MandelbrotExplorer 路线图

本文档列出通往 1.0 的计划。1.0 的目标：**稳定的公开面（CLI / C ABI / Python / CMake 包）+ GUI +
GPU 加速（CPU 预览、GPU 实时渲染）**。GUI 与 GPU 都是可选组件：核心库保持零依赖，headless、Python
wheel 与现有 CI 不受影响。

## 当前状态（2026-12-14）

- `v0.6.0` 已发布：GitHub Release + PyPI（`mandelbrot-explorer`，Trusted Publishing）；CLI、C ABI
  共享库、视频 API、Python 绑定、自定义视角、CMake 包与 CPack 均已就绪。
- 当前代码/包版本为 **0.7.0**（`CMakeLists.txt`、Python `__version__`、`CHANGELOG` 已更新），
  tag 与 PyPI 发布暂未执行。
- CPU 新增 float32 内层计算选项（`--precision float32`），全部架构内核提供 float32 入口。
- 里程碑 A 已基本完成：可选 Vulkan compute 与 CUDA compute 后端（`MANDELBROT_EXPLORER_WITH_GPU` /
  `MANDELBROT_EXPLORER_WITH_CUDA`，默认 OFF）、CLI/C ABI/Python 后端选择、float32/float64 内核、
  设备选择/回退、多 GPU 设备参数（`--device`/C ABI/Python）、显存受限的行带分块、FP64 实测警告、
  GPU 失败后禁用并回退 CPU、float32 坐标 ULP 诊断、软件 Vulkan/CUDA 编译 CI 与
  `gpu_backend`/`cli_vulkan`/`cli_cuda` 测试。
- **0.7 范围决定**：double-single、扰动理论/系列近似与渐进细化移到 0.8；0.7 的 wheel 带 Vulkan
  （Linux/Windows，macOS wheel 仍为 CPU）；CI 只做软件 Vulkan（lavapipe）+ CUDA 编译验证，不包含
  真实 GPU。
- CI 全绿：Linux x64/ARM64（gcc/clang，含 ASan/UBSan 与覆盖率报告，不设硬门槛）、Windows MSVC、
  macOS arm64（`macos-15`，`macos-14` 已退役）；`v*` tag 自动构建 wheel、创建 Release 并发布 PyPI。
- 加性演进机制已就位：`struct_size`、`SOVERSION`、语义化版本政策（见 README「公开 API 与版本策略」）。

## 里程碑 A：GPU 后端（0.7）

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

- [ ] double-single 仿真（两个 FP32，约 48 位）与 double-double 参考轨道，用于消费级 GPU 的精度折中
- [ ] 扰动理论 + 系列近似：高精度参考轨道、glitch 检测与 rebasing、BLA，支撑超深缩放
- [ ] 渐进细化渲染路径：低分辨率草稿 → 逐级细化，支持随时取消/更换视角（复用现有取消机制）
- [ ] CPU 预览：窗口内观看缩放动画，可暂停/继续/跳转
- [ ] GPU 实时渲染：交互帧率下的平移/缩放（受精度限制的深度上限；超出时提示或切 CPU 精细渲染）
- [ ] 交互：拖动平移、滚轮缩放、即时调整 maxiter/后端/配色
- [ ] 性能 HUD：帧率、单帧耗时、后端与设备信息
- [ ] GUI / CLI / 库共用同一份配置结构（单一来源，避免行为漂移）

## 里程碑 C：GUI（0.9）

- [ ] 框架选型：建议 **Dear ImGui + GLFW**（轻量、跨平台、可直接复用 GPU 上下文显示纹理）；
      备选 Qt（重）、OpenCV highgui（仅做最小原型）；CMake 加 `MANDELBROT_EXPLORER_WITH_GUI`（默认关）
- [ ] 功能：视角与动画参数（中心、起止缩放、时长、fps）、质量（maxiter）、后端选择、预览窗、
      渲染/导出视频（编码器/质量）、导出单帧图片、进度与取消、错误提示
- [ ] 配置持久化：上次设置、预设点（书签）；内置著名坐标预设库
- [ ] 应用细节：Windows DPI 感知、窗口图标、标题栏进度
- [ ] 打包：GUI 作为可选组件（不影响 core/wheel/headless）；CPack 含 GUI；Windows 随包 GUI 运行库；
      （可选）Windows 安装器（NSIS/WiX）
- [ ] 测试：GUI 逻辑与渲染解耦，CI 仅编译 + headless 冒烟，人工验收清单
- [ ] （可选）中英双语界面

## 0.7 发布条件

- [x] 版本升到 `0.7.0`：`CMakeLists.txt`、Python `__version__`、`CHANGELOG` 已更新
- [ ] 打 `v0.7.0` tag（触发 Release + PyPI；暂缓执行）
- [x] wheel 带 Vulkan：Linux/Windows 构建启用 `MANDELBROT_EXPLORER_WITH_GPU=ON` 并打包 loader；
      macOS wheel 明确为 CPU-only
- [x] 多 GPU 设备参数与显存分块
- [x] 精度/深度对照表（FP32/FP64，`docs/precision.md`）
- [x] CI 边界写入 README/AGENTS：只做软件 Vulkan + 编译验证，真实 GPU 由手动/自建 runner 验证
- [ ] 全平台 CI 绿灯后由 tag 触发 Release + PyPI


## 其他 1.0 前可做（加性）

- [ ] 缓动/速率选项（`smoothstep` | `linear`，CLI/C ABI/Python 同步）——匀速动画与 2x 帧复用需要
- [ ] 统一配置：GUI/CLI 共用配置文件（导出/导入），便于复现某次渲染
- [ ] 配色系统：调色板选择/自定义、平滑迭代着色、内部色；GUI 与 CLI 同步
- [ ] （可选）2x 帧复用：仅当线性缓动且逐帧倍率恰为 2、宽高为偶数时启用；输出逐位一致
- [ ] （可选）vcpkg 端口
- [ ] 文档：GUI 使用说明（含截图/GIF 供 README 使用）、GPU 后端与精度/深度限制说明

## 1.0 判定

- 里程碑 A/B/C 完成，公开面（CLI/C ABI/Python/CMake 包）只做加性演进；
- 发布流程复用现有 tag → wheel/Release/PyPI 自动化；
- `SOVERSION` 跟随主版本（1.0.0 → `libmandelbrot_explorer.so.1`）。

## 非目标（1.0 前不考虑）

- 自定义分形公式（Mandelbrot 之外）
- 移动端 / Web 端
