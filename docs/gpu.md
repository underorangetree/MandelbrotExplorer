# GPU 后端与限制说明

本文说明 MandelbrotExplorer 的可选 GPU 后端（Vulkan / CUDA）的构建方式、精度路径、选择策略、
显存/回退行为和已知限制；精度与深缩放的整体选择见 [precision.md](precision.md) 和
[high-precision.md](high-precision.md)，GUI 操作见 [gui.md](gui.md)。

## 1. 后端概览

| 后端 | 构建方式 | 运行时要求 | 支持的渲染路径 |
| --- | --- | --- | --- |
| **Vulkan** | `-DMANDELBROT_EXPLORER_WITH_GPU=ON`（可选；使用 vcpkg 时选择 `vulkan-headers` + `vulkan-loader`，或系统 Vulkan SDK） | Vulkan 1.2 + `storageBuffer8BitAccess`；运行时加载 Vulkan loader | direct float64 / float32 / double-single；BLA + SA 扰动；多参考 glitch rebasing；FP64 微基准 |
| **CUDA** | `-DMANDELBROT_EXPLORER_WITH_CUDA=ON`（需要 NVIDIA CUDA Toolkit/nvcc 编译 PTX；运行期不链接 cudart） | 仅需要 NVIDIA 驱动 | direct float64 / float32 / double-single；`mandelbrot_bla_f64` + SA 扰动；多参考 glitch rebasing |
| **CPU** | 始终可用 | 任意 C++20 CPU；AVX2/AVX-512/NEON 按运行时探测 | 全部路径；高精度 MPFR 参考轨道、扰动/BLA/SA、多线程；深层唯一完整精度路径 |

- SPIR-V 着色器源码在 `shaders/`，编译后的 `src/VulkanShaderData.h` 已签入；重新生成需要
  glslang（`vulkan_shaders` target）。
- CUDA 内核在构建期由 `nvcc -ptx -arch=compute_75` 编译并嵌入 `CudaKernel.cu` 生成的 PTX；
  可用 `MANDELBROT_CUDA_PTX_ARCH` 覆盖架构。运行期通过 CUDA Driver API 动态加载，不依赖
  `cudart` DLL。
- 两者均使用设备本地缓冲 + staging 上传/回读；CUDA 使用 pinned host 内存。

## 2. 选择策略与开关

### CLI 与 GUI

- CLI 默认 `--backend auto`：先尝试 CUDA，再尝试 Vulkan；都不可用或 `float64` 的 GPU FP64
  吞吐过低时自动回退 CPU。
- 显式 `--backend gpu` 同样按 CUDA → Vulkan 尝试，但两者都不可用时返回错误；显式
  `--backend cuda` / `--backend vulkan` 只使用指定后端，不自动切换。
- C ABI / Python 的默认后端是 CPU（保证库调用确定性）；可通过 `mb_set_backend` /
  `set_backend` 或参数 `backend` 显式选择 `auto`/`gpu`/`vulkan`/`cuda`。
- 预览 GUI 默认也是 `auto`；可在 Render 区域切换后端，并在 GPU 失败后点击
  `Retry GPU backend`。

### 设备选择

- `--device <index>` / `mb_set_device` / Python `device=` 选择 0 起始的设备索引；`-1` 表示默认。
- 默认 `-1` 时先读取 `MB_GPU_DEVICE`（Vulkan）或 `MB_CUDA_DEVICE`（CUDA），再按离散 GPU
  优先等启发式选择。索引可用 `vulkaninfo --summary` 或 NVIDIA 工具查看。
- 后端当前设备可通过 `mb_get_device` / `device_name` 查询。

### FP64 与自动回退策略

- `--backend auto` 在 `float64` 下会实测 GPU 的 FP64/FP32 吞吐比；低于 **1/8** 时回退 CPU。
  显式 `gpu`/`cuda`/`vulkan` 会打印实测比例与警告但仍使用 GPU。
- `float32` 与 `double-single` 不需要原生 FP64，跳过该策略。
- GPU BLA/SA 自动策略（`GpuPolicy.h`，CLI 默认 `MB_GPU_BLA=auto`）更保守：仅当
  `measure_fp64_ratio() >= 1/4` 且帧为 4K（8K 要求 >= 1/2）或更大时选 GPU，否则使用 CPU BLA；
  `--gpu-bla` / `MB_GPU_BLA=on` 强制 GPU，`MB_GPU_BLA=off` 关闭。
- RTX 5060 Laptop（FP64/FP32 ≈ 0.0556）在 1080p/4K/8K 实测中 CPU BLA/SA 仍快于 CUDA，因此自动
  策略保持 CPU；这是消费级 GPU 的预期行为，不是错误。

## 3. 精度与可用深度

详细数字对照表、ULP 定义和复现命令见 [precision.md](precision.md)。按场景选择：

| 模式 | 数值精度 | 适用深度（1080p，默认中心量级） | 说明 |
| --- | --- | --- | --- |
| `float32` | 约 7 位十进制 / 24 位有效位 | 浅层/实时草稿，通常到约 `1e3`；中心离原点越远越早失效 | 最快；实际限制是坐标量级的 float ULP，不是固定 zoom；过深会出现量化/块状 |
| `float64` | 53 位有效位 | 约 `1e12`–`1e13` 以内直接渲染 | 默认 CPU/GPU 常规精度；超过后 CLI/GUI 在可用 HP 构建中切换参考轨道扰动，否则报错/提示 `precision limited` |
| `double-single`（`ds`） | 两条 FP32 ≈ 48 位 | 中层缩放，约介于 `float32` 与 HP 之间 | Vulkan/CUDA 直接路径；不要求 GPU FP64；CPU 上回退 float64；预览在 256 个 double ULP 阈值以下视为精度受限 |
| **HP** `mpfr_float` + 扰动/BLA/SA | MPFR 64–4096 位中心/参考轨道 + double 偏移，约 1e35+ 可验证 | 深层缩放（`--center` 需足够十进制位） | 仅启用 `MANDELBROT_EXPLORER_WITH_HP=ON` 的 CLI/测试构建；CPU 路径；C ABI/Python 无高精度中心字符串 API |

注意：

- 坐标可用深度取决于中心坐标量级与分辨率；例如 `|c| ≈ 1e6` 时浅层 `float32` 也可能已经
  失效。`float32_min_step_ulps()` / CLI 警告基于实际坐标数组计算，不要用固定 zoom 猜测。
- `double-single` 只是 GPU 直接渲染精度增强，不会自动变成任意深度的解；超出其阈值时预览转入
  CPU HP（若已构建 HP）或标记 `precision limited`。
- 深层高精度参考轨道只在动画开始时构建一次；每帧根据当前视角的坐标 ULP 决定 direct 还是
  扰动路径。完整设计见 [high-precision.md](high-precision.md)。
- 需要真正超过 double 坐标分辨率的精度时，应使用 HP 构建 + 足够位数的 `--center` 十进制
  字符串；C ABI/Python 当前没有高精度中心字符串接口。

## 4. GPU 渲染路径细节

### 直接路径

- 后端读取 CPU 预计算的 `r_data`/`i_data` 坐标数组，执行逐像素 escape-time 循环，回读 RGB
  颜色与可选 int32 迭代计数。
- `float64` 只在 GPU 支持原生双精度时使用；`double-single` 把每个 double 坐标拆成 `(hi, lo)`
  两个 FP32 上传：
  - Vulkan `shaders/mandelbrot_ds.comp` 使用 `precise` 算术和 Dekker/Veltkamp two-product，
    不依赖 `shaderFloat64`；不要改回裸 GLSL `fma`（曾观察到 lavapipe 降低为 FP32 精度）。
  - CUDA `mandelbrot_ds` 使用 `float2` + `__fmaf_rn`。
- 颜色表与平滑修正表打包上传；平滑着色在所有 direct 后端与 CPU 逐位一致（测试覆盖）。

### GPU BLA / SA 扰动

- `BlaTable` 构建在 CPU；上传扁平 `entries`/`entry_offsets` CSR、参考轨道、可选 SA
  (`SeriesApproximationGpu`, 136 字节)、多参考点/元数据（`SecondaryReferenceGpu`）。
- Vulkan 使用 `mandelbrot_bla.comp`；CUDA 使用 `mandelbrot_bla_f64`。每像素先做 SA Horner
  近似跳到跳点，再进入 BLA 块；发现 glitch 时在核内依次尝试 4 个辅参考，全部失败回退
  direct double 迭代。
- 要求主参考轨道未提前逃逸且覆盖 `max_iterations`；提前逃逸的深层帧走 CPU 标量回退路径，
  GPU BLA 不会强行运行。
- 参考轨道/BLA/SA/辅参考是动画级数据，后端在一次上传后跨帧复用设备缓冲。

### Direct 与扰动的关系

- `RenderBackend::render()` 与 `render_perturbation()` 是分开的接口；GPU direct 与 GPU BLA
  各自管理设备资源。
- `render_perturbation()` 返回 false 只设置 `perturbation_backend_failed()`，之后 CPU BLA
  接管；不会禁用 GPU direct。
- `render()` 失败（device lost、内存不足、驱动错误）会禁用整个后端并回退 CPU，直到重新
  `set_backend` / `mb_set_backend`（GUI 中 `Retry GPU backend`）。

## 5. 显存、分块与性能

- 后端通过 `RenderBackend::tile_rows(width, height)` 按设备显存预算返回行带高度；框架把
  `i_data`、颜色和迭代缓冲按带切片调用 `render()`。Vulkan/CUDA 的 BLA 缓冲按完整帧高分配，
  尾带复用同一缓冲。`MB_GPU_TILE_ROWS=<n>` 可强制行带高度用于调试。
- 显存不足或单带失败时：direct 回退 CPU 整帧重渲染；GPU BLA 失败回退 CPU BLA。
- RTX 5060 Laptop（CUDA，FP64/FP32 ≈ 0.056）实测参考（1920×1080，`maxiter=1000`，默认
  中心，`zoom=1e6`）：GPU float32 4.50 ms；GPU double-single 20.98 ms；CPU float64 52.00 ms；
  GPU float64 121.94 ms。相对 MPFR 的 exact 比例：GPU float32 53.03%、double-single 99.68%、
  float64 99.93%。更多 BLA/SA 多分辨率表格见 [high-precision.md](high-precision.md)。
- CI 中没有真实 GPU：Vulkan 只在 Mesa lavapipe（`MB_GPU_ALLOW_SOFTWARE=1`）上跑一致性测试，
  CUDA 只做编译/C ABI 验证；真实设备、驱动/device-lost 和性能基线需要在本地或专用 GPU
  runner 上验证。

## 6. 诊断与测量

```bash
# 强制 Vulkan float32 渲染
MandelbrotExplorerCLI --backend vulkan --precision float32 -s 1920x1080 --fps 30 --duration 5 -o vk.mp4

# 查看每帧上传/提交/回读耗时
MB_VULKAN_PROFILE=1 MandelbrotExplorerCLI --backend vulkan --precision double-single -o vk_ds.mp4
MB_CUDA_PROFILE=1   MandelbrotExplorerCLI --backend cuda   --precision double-single -o cu_ds.mp4

# 在 CI/诊断中允许 Mesa lavapipe 软件 Vulkan
MB_GPU_ALLOW_SOFTWARE=1 MandelbrotExplorerCLI --backend vulkan --precision float32 -o soft.mp4

# GPU/CPU 一致性测试和性能代码
./build/windows-msvc-vs2026-cuda-hp-gui/Release/gpu_tests.exe
MB_BACKEND=cuda ./build/.../strategy_benchmark perf 1920 1080 1000 3 1e6 \
  "-0.743643887037158704752191506114774" "0.131825904205311970493132056385139"
```

相关环境变量：`MB_GPU_DEVICE`、`MB_CUDA_DEVICE`、`MB_GPU_BLA=auto|on|off`、
`MB_GPU_ALLOW_SOFTWARE=1`、`MB_GPU_TILE_ROWS`、`MB_VULKAN_PROFILE`、`MB_CUDA_PROFILE`。

## 7. 已知限制

- **没有 CPU+GPU 混合调度**：当前是整条路径选择 GPU 或 CPU 回退；不会把同一帧拆分给 CPU 和
  GPU 同时计算。
- **GPU 帧复用未实现**：有理缩放比帧复用目前只在 CPU direct 路径启用（GUI 预览也只在停止
  交互后的 CPU 路径受益；预览视频导出和 CLI 视频的 CPU direct 帧会自动启用）；GPU direct 和
  GPU BLA/扰动帧仍完整渲染。
- **CUDA 不随 wheel/普通包分发**：需要在有 CUDA Toolkit/nvcc 的环境源码构建；运行机器只需要
  NVIDIA 驱动，不需要 CUDA 运行时 DLL。Linux/Windows Python wheel 默认带 Vulkan 后端；
  macOS wheel 为 CPU-only；源码构建 macOS GPU 应用包使用 MoltenVK。
- **Vulkan 依赖运行时 loader 与驱动**：需要 Vulkan 1.2 + `storageBuffer8BitAccess`；软件
  lavapipe 默认不参与自动设备选择。
- **深层高精度只能在 CPU**：MPFR/GMP 参考轨道、C ABI/Python 高精度字符串中心均不在 GPU 上；
  深缩放的 GPU 只用于能由 double/double-single 坐标表达的直接帧。
- **GPU 对低迭代/浅缩放不一定更快**：传输、着色器启动和回读开销可能使 GPU 不如 CPU；按实际
  视角、精度和硬件用 `strategy_benchmark` 判断。
- **CI 无真实 GPU**：Vulkan 由 lavapipe 验证，CUDA 仅编译/C ABI 检查；真实设备/驱动兼容性
  和性能需手动或用自建 GPU runner 验证。
- **GPU 资源失败按整条路径回退**：显式 GPU 后端失败后要重新设置后端才会重试；不会每帧重复
  尝试导致抖动。
