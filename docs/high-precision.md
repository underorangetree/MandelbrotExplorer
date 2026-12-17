# 高精度中心与参考轨道

本文说明深缩放路径的精度设计、依赖和当前实现；精度/深度快速选择见
[precision.md](precision.md)，GPU 后端总览见 [gpu.md](gpu.md)，GUI 操作见
[gui.md](gui.md)。本文回答“超过 `double` 之后怎么办”，precision 文档回答“double 能到多深”。

## 结论

- 浅层使用现有 `float64` 内核，不引入任何新依赖。
- 深缩放使用 **高精度中心 + 参考轨道 + 扰动迭代**：
  - 中心坐标用十进制字符串输入，按需解析为高精度浮点数；
  - 参考轨道用 **Boost.Multiprecision 的 `mpfr_float` 后端**（MPFR + GMP）计算；
  - 每像素的偏移量仍在 `double` 中迭代，参考轨道只计算一次，成本可以摊销。
- 高精度是**可选构建**（`MANDELBROT_EXPLORER_WITH_HP=ON`），核心库和 C ABI 仍保持零依赖；
  不启用时深缩放会给出明确错误，而不是静默降级。

## 为什么不是“每像素高精度”

double 的 53 位有效位在 1080p、中心量级 ~1 时大约只能支撑到 `1e13` 的缩放。
把每个像素都换成 MPFR 会让渲染慢几个数量级，而且 GPU 无法直接执行。

标准做法是扰动理论：

1. 对中心 \(C\) 用高精度计算一条参考轨道
   \[
   Z_0 = 0,\qquad Z_{n+1}=Z_n^2+C
   \]
   实现上直接用完整十进制中心 \(C\) 在 MPFR 中迭代，每个 \(Z_n\) 取整为 double 存储；
   每像素只把自己的视口偏移 \(\delta c\) 用于扰动递推，不再把中心残余加到偏移上。这样即使
   缩放超过 `1e30`、像素偏移远小于中心残差的 double 精度，偏移仍能独立表示，而不必用
   高精度或 double-double 存储整条轨道。`ReferenceOrbit` 仍保存 double 取整中心与
   `center_residual` 残差供诊断，但不参与扰动迭代。
2. 对像素 \(c=C+\delta c\)，令 \(z_n=Z_n+\delta z_n\)，则
   \[
   \delta z_0=0,\qquad
   \delta z_{n+1}=2Z_n\delta z_n+\delta z_n^2+\delta c
   \]
3. 每像素只用 `double` 迭代 \(\delta z_n\)，逃逸判断用 \(|Z_n+\delta z_n|\ge 2\)。
4. 主参考出现 glitch（\(|Z_n+\delta z_n|^2<10^{-8}|Z_n|^2\)）时，用辅参考重心：
   HP 模块围绕 \(C+\text{offset}\) 额外计算视口四角的 4 条高精度参考轨道；标量 BLA
   内核用该像素相对辅参考中心的偏移从 `iter=0` 重跑普通扰动，全部辅参考都失败后才
   回退直接 double。AVX2/AVX-512/NEON 的 glitch 组本来就会交给标量 BLA 处理。

主参考和辅参考只在启动时计算一次，当前动画中心固定，所以整段视频可以复用同一组
轨道。高精度库的成本只发生在启动时的轨道计算，而不是每帧、每像素。

## 依赖与构建

后端的头文件来自 Boost.Multiprecision，数值计算由 MPFR/GMP 提供：

| 平台 | 安装依赖 | 配置 |
| --- | --- | --- |
| Windows（vcpkg） | `vcpkg install boost-multiprecision:x64-windows mpfr:x64-windows` | `-DMANDELBROT_EXPLORER_WITH_HP=ON` |
| Linux | `sudo apt install libboost-dev libmpfr-dev libgmp-dev` | `-DMANDELBROT_EXPLORER_WITH_HP=ON` |
| macOS（Homebrew） | `brew install boost mpfr gmp` | `-DMANDELBROT_EXPLORER_WITH_HP=ON` |

`mpfr` 会带入 `gmp` 运行时。启用后，CLI 会链接一个独立的 `mandelbrot_explorer_hp`
静态库；C ABI/共享库不链接 MPFR，因此 Python wheel 和库使用者不会新增运行时依赖。
主分支/后续 tag 的应用打包 job 已启用该选项：Linux 由 `package_linux_app.sh` 自动收集
MPFR/GMP，Windows 复制 vcpkg DLL，macOS 使用 Homebrew 的 `mpfr`/`gmp`。v0.7.0
旧发布资产早于该集成，不包含高精度路径；v0.8.0 发布包包含该路径。

## 命令行行为

- `--center <X,Y>` 接受十进制字符串，保留完整有效数字，例如：
  ```bash
  MandelbrotExplorerCLI --center \
    "-0.743643887037158704752191506114774,0.131825904205311970493132056385139" \
    --start-zoom 1e6 --end-zoom 1e14 -o deep.mp4
  ```
- 中心仍限制在 `[-10, 10]`；超出 `double` 精度的位数只有在需要深缩放时才会被使用。
  当前默认中心字符串约 51 位十进制数字；更深的缩放需要显式传入更多位数的 `--center`。
- `--end-zoom` 的上限已提高到 `1e300`，实际可用深度取决于中心字符串的位数、
  MPFR 位数和参考轨道长度。参考轨道围绕完整高精度中心计算，像素偏移仍是 `double`；
  在提供足够十进制位数并使用 MPFR 参考时，高精度测试覆盖 `1e35`（`high_precision_tests`
  的 Misiurewicz 边界视角），`strategy_benchmark` 在 `1e30`/`1e45` 等边界视角与 MPFR
  逐像素一致。中心字符串需保留约 `log10(zoom)` 位以上有效数字；若主参考提前逃逸，
  标量扰动会先尝试 4 个四角辅参考从 `iter=0` 重算，全部失败才回退直接 double，仍受
  直接 double 精度限制。
- 精度位数按最深视角自动选择：
  \[
  \text{bits}=\lceil\log_2(\text{zoom})\rceil+
  \lceil\log_2(\max(1,|\text{center}|))\rceil+64
  \]
  并限制在 `[64, 4096]`。64 位是保护位；实际误差仍需通过对比测试验证。
- 启动时计算一次参考轨道，之后每一帧根据当前视角判断：
  - `float64` 的相邻像素坐标间距低于 `--perturbation-threshold`（默认 4）ULP 时，使用扰动路径；
  - 否则使用现有 `float64` SIMD 内核（或 GPU 后端）。
- `--precision float32` 只影响浅层直接渲染；扰动路径固定使用 `double` 偏移量。
- 参考轨道长度覆盖 `Z_0..Z_maxiter`；中心在集合内时轨道覆盖所有迭代。
- 多参考默认启用（主参考 + 4 个视口四角辅参考，偏移按最深视角计算）；
  `MB_MULTI_REFERENCE=0|off|false` 关闭辅参考（例如强制使用 GPU BLA 时）。
- 环境变量 `MB_PERTURBATION_KERNEL=bla|bla-scalar|bla-avx2|bla-avx512|bla-neon|avx2|scalar`
  可覆盖自动选择的扰动内核；`maxiter >= 256`、参考轨道未提前逃逸时默认使用 BLA
  （x86 自动选 AVX2 四路，AArch64 自动选 NEON 两路，否则标量；AVX-512 需显式
  `bla-avx512`）。

## 当前实现与限制

当前实现（0.8 基础设施）包括：

- 高精度中心字符串解析和自动位数选择；
- `mpfr_float` 参考轨道计算，以及 `Mandelbrot` 的参考轨道接入；
- AVX2 CPU 扰动渲染路径（标量参考实现/回退），按行复用现有线程池和颜色表；
- BLA（bivariate linear approximation）表与 CPU BLA 行内核：标量参考、AVX2 四路
  （x86 默认）、AVX-512 八路（`bla-avx512` opt-in）、NEON 两路（AArch64 默认）；
  长参考轨道且 `maxiter >= 256` 时自动启用，跳过线性近似有效的迭代块；
- BLA 路径的 glitch 检测（`|Z+z|^2 < 1e-8 |Z|^2`）与多参考 rebasing：HP 生成主参考 +
  4 个视口四角辅参考；CPU 标量 BLA 与 Vulkan/CUDA GPU BLA 都对 glitch 像素按辅参考从
  `iter=0` 重算，全部失败才回退直接 double；AVX2/AVX-512/NEON 的 glitch 组交给标量 BLA
  处理；GPU 通过扁平化点/元数据缓冲上传所有辅参考（`MB_MULTI_REFERENCE=0` 关闭辅参考）；
- 多项式级数近似（SA）：`SeriesApproximation.{h,cpp}` 支持固定项数和自动项数/skip 选择
  （4..8 项、最大有效 skip，误差 `epsilon` 默认 1e-8）；标量、AVX2、AVX-512、NEON
  以及 Vulkan/CUDA GPU BLA 均已接入；CLI 默认自动启用（`MB_SERIES_APPROX=0` 关闭，
  `MB_SERIES_APPROX_EPS`/`_TERMS` 调参）；
- 提前逃逸回退：主参考轨道未覆盖 `max_iterations` 时，标量扰动先遍历辅参考从 `iter=0`
  重算；只要求辅参考覆盖全部迭代，任一辅参考无 glitch 即返回结果，全部失败才直接 double；
  AVX2/BLA SIMD 入口在参考轨道提前逃逸时原本就回退标量路径。`high_precision_tests` 中
  `c=0.26` 逃离、四角辅参考覆盖的视角与 MPFR 逐像素一致；
- 高精度测试：中心字符串解析、参考轨道数值与逃逸行为、扰动/AVX2/BLA 与直接 f64 渲染对比，
  提前逃逸辅参考回退，以及 AVX2/AVX-512/NEON BLA、SA+BLA（含自动 SA）与标量 BLA 的
  逐像素迭代数一致性。

尚未实现：

- **C ABI / Python 的高精度字符串中心 API**：目前只有 CLI 和 C++ 核心接口；库调用者仍使用
  `double` 中心；
- **逐像素变精度**：不打算实现，精度按序列固定，必要时按帧切换；
- **提前逃逸且全部辅参考失败**：仍回退直接 double；极深边界视角可能仍受限制。

## double-single GPU 直接路径

Vulkan 与 CUDA 都提供不依赖 FP64 的双 float（double-single，约 48 位）直接渲染路径，
用于消费级 GPU 在 `float32` 精度不足、CPU 又偏慢的中等深度视角实现实时交互：

- 坐标在 CPU 拆成 `hi + lo` 两份 float 后上传；Vulkan `shaders/mandelbrot_ds.comp` 用
  结构化 DS 运算，`precise` 限定防止重排，乘法采用 Dekker/Veltkamp two-product（不依赖
  驱动对 `fma()` 的 lowering；lavapipe 上普通 `fma` 会导致明显精度退化），不要求
  `shaderFloat64`；CUDA `mandelbrot_ds` 使用 `float2` 与 `__fmaf_rn`。
- `Mandelbrot::Precision::DoubleSingle` 走 GPU direct `FrameJob.double_single`；没有 GPU
  或 `--backend cpu` 时 CPU 路径自动按 `float64` 渲染，CLI 打印提示。
- 精度上限：double-single 的舍入误差约为几十个 double ULP；当每像素坐标间距低于
  `double_single_precision_threshold_ulps = 256` 个 double ULP 时，预览将其视为精度受限并
  在停止交互后转 CPU HP 扰动（未构建 HP 时继续 GPU 渲染但标出 `precision limited`）。
- 测试：`gpu_tests` 在 64×64、`maxiter=1024`、zoom `1e6`/`1e9` 与 CPU float64 对比，
  Vulkan（lavapipe + 7 行行带）与 CUDA（RTX 5060 + 7 行行带）均通过；`1e6` 下 DS 与
  float64 分别相差 59/53 像素，而同视角 GPU float32 相差 2259 像素；`1e9` 下 DS 0 差异、
  float32 1270 差异。
- RTX 5060 Laptop（CUDA，FP64/FP32≈0.056）`strategy_benchmark perf 1920 1080 1000 3 1e6`
  （默认中心）：GPU direct float32 4.50 ms，GPU double-single 20.98 ms，CPU direct float64
  52.00 ms，GPU direct float64 121.94 ms；`accuracy 64 64 512 1e6` 相对 MPFR：exact
  比例 GPU double-single 99.68%（serious=3）、GPU float32 53.03%（serious=328）、
  GPU float64 99.93%（serious=1）、CPU 扰动 100%。在 1080p `maxiter=1000` 下 DS 约为
  GPU FP32 的 4.7× 耗时，但仍比 CPU float64 快约 2.5×，适合作为预览默认精度。

## GPU BLA/SA（Vulkan/CUDA 已实现，自动选择）

GPU BLA 不能复用 direct shader/kernel，需要独立数据通路。核心与两个后端均已实现：

- `BlaTable` 额外保存扁平化 `entries` 和 `entry_offsets`（CSR 风格），供 GPU 直接扫描；
- `RenderBackend` 新增 `supports_perturbation()` 与 `render_perturbation(PerturbationFrameJob)`；
  `PerturbationFrameJob.sa` 把可选 SA 传给后端，`SeriesApproximationGpu` 用 136 字节
  固定布局上传（两个 int + 两个 8 项 double 数组）；`secondary_orbits`/`secondary_orbit_count`
  把多参考集合传给后端；
- Vulkan：独立 BLA 描述符集、缓冲和 `shaders/mandelbrot_bla.comp`；binding 7 为 SA 数据，
  binding 8/9 为扁平化辅参考点数组（`SecondaryReferencePointGpu`，16 字节）和元数据数组
  （`SecondaryReferenceInfoGpu`：中心偏移、base 索引、点数，24 字节）；每线程先执行与
  CPU 相同运算顺序的 Horner 求值，再进入 BLA 块查找、跳块、逃逸检查和 glitch 多参考重算；
- CUDA：`mandelbrot_bla_f64` kernel + 驱动 API 缓冲；每线程在 BLA 循环前执行 SA Horner，
  并用同一套 `SecondaryReferenceGpu` 缓冲在 glitch 时重试辅参考；PTX 构建期嵌入，运行期
  仍只依赖 NVIDIA 驱动；
- 参考轨道/BLA 表/SA/辅参考数据每个扰动帧上传一次（几百 KB～MB 级），输出走现有
  staging/回读和行带分块；
- 无 FP64 支持、资源分配失败或设备丢失时回退 CPU BLA；
- 自动策略（`GpuPolicy.h` 的 `auto_gpu_perturbation_preferred`）：CLI 默认
  `MB_GPU_BLA=auto`，要求 `measure_fp64_ratio()` >= 1/4，且 4K（比例 >= 1/2）或 8K
  大帧才走 GPU；慢 FP64 消费级显卡自动保持 CPU BLA。`--gpu-bla` / `MB_GPU_BLA=on`
  强制 GPU，`MB_GPU_BLA=off` 强制关闭。

正确性验证：

- lavapipe（软件 Vulkan）：Vulkan BLA 与 BLA+SA（`skip=36/41`）在 64×64、`1e14`/`1e16`、
  `maxiter=256` 的内部/边界视角与 CPU 标量 BLA+SA 逐像素迭代数完全一致；7 行行带也通过；
  合成主参考 glitch 的 GPU 多参考重算与 CPU 逐像素一致；
- RTX 5060 Laptop（CUDA）：同样的 64×64 BLA、BLA+SA 与 GPU 多参考 glitch 重算对比逐像素
  一致，包含行带。

性能基准（`strategy_benchmark` 仅迭代输出，CPU 24 线程，RTX 5060 Laptop，
FP64/FP32 实测比例 0.0556；`CPU/CUDA` 小于 1 表示 GPU 更慢）：

| 视角（`maxiter`） | 分辨率 | CPU | CUDA | CPU/CUDA |
|---|---|---:|---:|---:|
| 周期 3 抛物点 SA（10000） | 1920×1080 | 0.56 ms | 2.74 ms | 0.20× |
| 周期 3 抛物点 SA（10000） | 3840×2160 | 1.96 ms | 13.42 ms | 0.15× |
| 周期 3 抛物点 SA（10000） | 7680×4320 | 10.03 ms | 61.19 ms | 0.16× |
| `c=i` 边界 BLA（2000，无 SA） | 1920×1080 | 3.39 ms | 10.22 ms | 0.33× |
| `c=i` 边界 BLA（2000，无 SA） | 3840×2160 | 11.73 ms | 40.12 ms | 0.29× |
| `c=i` 边界 BLA（2000，无 SA） | 7680×4320 | 60.61 ms | 169.61 ms | 0.36× |
| 默认中心内部 SA（2000） | 1920×1080 | 0.89 ms | 3.65 ms | 0.24× |
| 默认中心内部 SA（2000） | 3840×2160 | 2.02 ms | 13.59 ms | 0.15× |
| 默认中心内部 SA（2000） | 7680×4320 | 10.29 ms | 64.93 ms | 0.16× |
| `c=i` 边界 SA（256） | 7680×4320 | 30.21 ms | 97.10 ms | 0.31× |

RTX 5060 Laptop 的 FP64 吞吐只有 FP32 的约 1/18，因此所有测试视角（含 8K）CPU
BLA/SA 仍更快；自动策略据此保持 CPU。GPU SA/BLA 在 1080p/4K 也没有收益；未来在
FP64 较快的 GPU 上自动策略会选择 GPU，仍需更多硬件验证。

## 多项式级数近似（SA）

SA 把扰动轨道展开成 `δc` 的多项式：

\[
w_n = a_{1,n}\delta c + a_{2,n}\delta c^2 + \cdots + a_{K,n}\delta c^K + O(\delta c^{K+1})
\]

系数递推：

\[
a_{1,n+1}=2Z_n a_{1,n}+1,\qquad
a_{k,n+1}=2Z_n a_{k,n}+\sum_{i=1}^{k-1}a_{i,n}a_{k-i,n}
\]

当前实现：

- `src/SeriesApproximation.{h,cpp}`：按参考轨道计算 K 项系数，选择满足
  \(\sum_{k>K}|a_{k,n}|c_{max}^k<\epsilon\) 的最大 `n`；
- 默认要求 `skip >= max(32, maxiter/16)`，避免边界视角只有几十步时反而变慢；
- 每像素用 Horner 法求 `w(skip)`，检查 `|Z_skip + w|^2 < 4`；不满足则从 0 重新
  跑普通 perturb/BLA（防止 SA 跳过提前逃逸）；
- 自动策略：`build_auto_series_approximation` 一次递推到 8+2 项，对 4..8 项逐一检查
  尾部误差，选择最大有效 skip，并在同一 skip 下选择最少项数（例如周期 3 视角自动选
  4 项，边界 `c=i` `maxiter=256` 自动选 7 项）；CLI 在 BLA 启用时默认开启 SA，按当前
  视角 `c_max = 3/zoom` 在 `Mandelbrot::generate_frame` 中自动构建/复用（已验证半径
  不足时重建），`MB_SERIES_APPROX=0` 关闭，`MB_SERIES_APPROX_EPS` 调误差，
  `MB_SERIES_APPROX_TERMS` 固定项数；
- CPU SIMD：标量、AVX2（4 路）、AVX-512（8 路）、NEON（2 路）均用 double 路同时执行
  Horner 求值和后续 BLA 步进；任一路 `|Z_skip + w|^2 >= 4` 或非有限时，该组回退标量
  BLA 逐像素判定；运算顺序与标量参考一致（SA 求值和 BLA 幅度检查不使用 FMA 收缩）；
- GPU：Vulkan shader 与 CUDA kernel 上传同一个 `SeriesApproximationGpu`，每线程先做
  SA Horner 求值再继续 BLA/glitch 逻辑；`--gpu-bla` 或 `MB_GPU_BLA=on` 强制 GPU。

调试开关：

```bash
# 默认自动 SA（4..8 项）
./build/linux-gcc-hp/strategy_benchmark perf 640 360 2000 3 1e16 <center> ...
# 关闭 SA 或调参
MB_SERIES_APPROX=0 ... perf ...
MB_SERIES_APPROX_EPS=1e-8 MB_SERIES_APPROX_TERMS=6 ... perf ...
```

基准结果：

640×360，`maxiter=2000`，单线程，默认中心 `1e16`：

| 策略 | 时间 |
|---|---:|
| scalar BLA | 21.66 ms |
| AVX2 BLA | 5.92 ms |
| SA + scalar BLA | **2.99 ms** |

该视角 SA skip 为 1999；自动策略选择 4 项（误差约 `5e-22`），单线程约 0.56 ms。
边界 `c=i` 在 `maxiter=2000` 下 SA skip 只有约 41，被最小 skip 门槛拒绝；
`maxiter=256` 时自动选择 skip=42、7 项，64×64 SA+BLA 相对标量扰动仍为 100% exact。

640×360，`maxiter=10000`，单线程，周期 3 抛物点 `-1.7548776662466927,0`、`1e16`：

| 策略 | 时间 |
|---|---:|
| direct float64 | 766.15 ms |
| AVX2 BLA | 1903.12 ms |
| AVX2 SA+BLA | **0.52 ms**（自动 4 项） |

该视角 SA skip 为 9999，自动 4 项误差约 `1.32e-69`，SA+BLA 比 AVX2 BLA 快约 3600×。
1920×1080、600 帧、`maxiter=10000`（`1e14 -> 1e20`）视频中三种策略平均帧耗时
分别为 direct 511.8 ms、BLA 2117.2 ms、SA+BLA 1.04 ms（旧版固定 6 项；自动 4 项更快），
三份视频逐字节一致；`tools/compare_frame_times.py --sa` 可将三路耗时画在同一张对数图中。

限制：AVX-512/NEON 路径在开发期用 SDE/qemu 验证，尚未在真实硬件上做性能基准；
GPU SA 在 RTX 5060 Laptop 上慢于 CPU（见上节），主要受限于消费级 FP64 吞吐；
`epsilon`/最小 skip 仍需更多视角扫描。

## 固定精度还是变精度

对渲染序列建议**固定精度**：

- 一段动画的缩放范围已知，按最深的 `end_zoom` 选一次 MPFR 位数；
- 参考轨道用这个固定位数计算一次，所有帧复用；
- 浅层帧走 double 内核，深层帧走扰动；这是“按帧切换路径”，不是“按像素变精度”。

不推荐在同一帧内按像素改变精度：分支会破坏 SIMD，且不同精度的结果难以保持一致。
交互式预览（`ProgressiveRenderer`/`PreviewController`）按同一规则工作：平移/缩放交互时
跳过轨道重建保持低延迟；停止后若超过所选精度的深度阈值，则切换/构建高精度参考轨道并
以 CPU HP/BLA/SA 渐进细化，否则使用 GPU/CPU 直接路径，详见 [preview.md](preview.md)。

## 性能预期

- 参考轨道：一次 MPFR 迭代，长度最多 `maxiter`；相对于整段视频可忽略。
- 扰动路径：每像素一次 double 迭代链，但每次迭代要读参考轨道并多做几次乘加；
  当前 AVX2 实现相对标量扰动快约 4.5–4.9 倍，相对 SIMD f64 仍慢约 2.3–3.5 倍。
- BLA 路径在长参考轨道、长期迭代的内部视角可以跳过大量迭代：`1e16` 默认中心、
  `maxiter=1000` 时 AVX2 BLA 比 direct f64 快一个数量级；边界视角可能因回退而变慢。
- 浅层/中等深度帧走原有 SIMD/GPU 路径（含 GPU double-single），不会被高精度库拖慢。
- 性能提升来自 AVX-512/NEON BLA/扰动、级数近似、CPU/GPU glitch 多参考、提前逃逸辅参考
  回退与 GPU double-single 直接路径；FP64 较快的 GPU 上仍需更多视角/8K 基准验证自动策略。

## 策略基准

启用 HP 后还会构建 `strategy_benchmark`，用于比较直接 float64、直接 float32 和扰动路径；
设置 `MB_BACKEND` 时还会输出 GPU direct float64/float32/double-single 与 GPU 扰动行：

```bash
# 性能：同一视角、同一分辨率，重复取最小值
./build/linux-gcc-hp/strategy_benchmark perf 640 360 1000 3 1e6 \
  "-0.743643887037158704752191506114774" "0.131825904205311970493132056385139"

# 准确性：以直接 MPFR 迭代为参考，统计 exact / <=1 / serious / maxdiff / meanabs
./build/linux-gcc-hp/strategy_benchmark accuracy 32 32 128 1e16 \
  "-0.743643887037158704752191506114774" "0.131825904205311970493132056385139"
```

- `perf` 分别输出 ms/frame、相对直接 float64 的加速比、按 `width*height*maxiter`
  估算的 Miter/s，以及迭代数 checksum；参考轨道构建时间单独输出，不计入每帧时间。
  基准只写迭代数、不写颜色，用于隔离内层循环；颜色表查找对所有策略近似相同。
  设置 `MB_KERNEL=scalar` 可以把直接路径限制为标量内核，用于区分 SIMD 与扰动算法本身的开销；
  `MB_PERTURBATION_KERNEL=scalar|avx2|bla|bla-scalar|bla-avx2|bla-avx512|bla-neon`
  可以固定扰动内核（默认 auto；`bla` 在 x86 上选择 AVX2 BLA，在 AArch64 上选择 NEON BLA，
  `bla-avx512` 是八路 opt-in，`bla-scalar` 是标量参考；BLA 需要该模式自行构建表）。
- `accuracy` 的 `serious` 是一边在集合内（`iter == maxiter`）、另一边逃逸的像素数；
  `exact` / `<=1` 是相对 MPFR 参考的精确/±1 迭代比例。`meanabs` 对集合内像素也计入
  `maxiter` 差值，因此极深视角下应结合 `serious` 看。
- 参考轨道在基准中只构建一次；`perf` 的所有策略复用同一个 `Mandelbrot` 配置的线程数。

### 初始结果（Intel Core Ultra 9 275HX，WSL2，24 线程，仅作相对参考）

准确性：Misiurewicz 点 `-0.10109636384562,0.95628651080914`，32×32，`maxiter=128`，
MPFR 256 位；表中 `exact` 是百分比，`serious` 是像素数（总数 1024）：

| zoom | direct float64 | direct float32 | perturbation f64 |
|---:|---:|---:|---:|
| 1e12 | 98.73% / 2 | 0.00% / 14 | 100% / 0 |
| 1e13 | 96.09% / 10 | 0.00% / 22 | 100% / 0 |
| 1e14 | 90.23% / 18 | 0.00% / 64 | 100% / 0 |
| 1e15 | 73.54% / 71 | 0.00% / 188 | 100% / 0 |
| 1e16 | 66.41% / 209 | 0.00% / 596 | 100% / 0 |

默认中心 `1e3`、64×64 的对照：direct f64 100% / 0，direct f32 98.93% / 12，
perturbation 100% / 0。

性能：默认中心，640×360，`maxiter=1000`，线程自动（扰动默认 AVX2）：

| zoom | direct f64 | direct f32 | perturbation f64 |
|---:|---:|---:|---:|
| 1e3 | 1.46 ms | 0.89 ms (1.65×) | 3.37 ms (0.43×) |
| 1e6 | 7.23 ms | 3.55 ms (2.04×) | 20.7 ms (0.35×) |
| 1e9 | 5.62 ms | 2.64 ms (2.13×) | 16.5 ms (0.34×) |

Misiurewicz 点，640×360，`maxiter=128`，`1e16`：

| threads | direct f64 | direct f32 | perturbation f64 |
|---:|---:|---:|---:|
| 1 | 12.8 ms | 3.45 ms | 65.9 ms |
| 8 | 1.82 ms | 0.46 ms | 7.19 ms |
| auto (24) | 1.19 ms | 0.42 ms | 3.63 ms |

参考轨道构建时间在这些视角为 0.05–0.4 ms，相对于整段视频可以忽略。

这里的“内部视角”和“边界视角”描述的是有限 `maxiter` 下的帧行为，不是画面中心/边缘：

- **内部型视角**：采样帧内所有像素在 `maxiter` 内都未逃逸。测试使用默认中心、`1e16`、
  `maxiter=1000`，640×360 的 230400 个像素全部返回 `maxiter`（0 个逃逸像素）。
- **边界型视角**：视野内同时包含快速逃逸、慢速逃逸和可能未逃逸的像素，逃逸迭代数分布很宽。
  测试使用 Misiurewicz 区域中心 `-0.10109636384562,0.95628651080914`；64×64、`maxiter=128`
  时，`1e9/1e12/1e14/1e16` 的逃逸像素分别为 4094/4062/3857/1702（共 4096）。

数学上的“集合内部”仍按轨道是否有界定义；有限 `maxiter` 下看起来在内部的中心，
提高 `maxiter` 后仍可能逃逸（默认中心的参考轨道在约 8009 次迭代后逃逸）。
这些标签只用于说明基准帧的逃逸比例和 BLA 块的有效性，不代表中心点的严格拓扑位置。

BLA 结果（`MB_PERTURBATION_KERNEL=bla`，`epsilon=1e-4`，`c_max=3/zoom`）：

- 准确性：`1e16`、32×32、`maxiter=128` 相对 MPFR `100%` exact；128×128 为
  `99.99%` exact、`serious=0`、`maxdiff=1`。
- **性能对比的前提**：BLA 要求参考轨道覆盖 `maxiter`。Misiurewicz 截断中心
  `-0.10109636384562,0.95628651080914` 的参考轨道在约 130 次迭代后逃逸，所以
  `maxiter=128` 时 BLA 可用；`maxiter>=256` 时会回退到标量路径，此时测到的是回退耗时，
  不能当作 BLA 性能。等 `maxiter`、同分辨率的对比需要选参考轨道有界的边界点（如 `c=i`）。
- 内部型视角（默认中心，`1e16`，640×360，所有像素达到 `maxiter`），direct vs BLA：

  | maxiter | 线程 | direct | BLA | BLA 相对 direct |
  |---:|---:|---:|---:|---:|
  | 256 | 1 | 18.78 ms | 1.74 ms | 10.8× |
  | 1000 | 1 | 70.37 ms | 1.96 ms | 35.9× |
  | 256 | 24 | 2.60 ms | 0.58 ms | 4.46× |
  | 1000 | 24 | 8.56 ms | 0.56 ms | 15.4× |

- 边界型视角（`c=i`，`1e16`，640×360，4095/4096 像素逃逸），direct vs BLA：

  | maxiter | 线程 | direct | BLA | BLA 相对 direct |
  |---:|---:|---:|---:|---:|
  | 256 | 1 | 9.98 ms | 7.92 ms | 1.26× |
  | 1000 | 1 | 21.29 ms | 3.96 ms | 5.38× |
  | 256 | 24 | 1.19 ms | 0.83 ms | 1.42× |
  | 1000 | 24 | 1.84 ms | 0.88 ms | 2.09× |

  同视角 64×64、512-bit MPFR：direct `45.36%` exact、337 serious；BLA `99.73%` exact、
  0 serious、`maxdiff=3`。
- 截断 Misiurewicz 边界、`1e16`、640×360、`maxiter=128`（24 线程）：BLA 1.59 ms，
  direct f64 1.3–1.6 ms；该视角像素逃逸分布很硬，短 `maxiter` 下 BLA 的跳块收益不足以
  抵消开销，但 BLA 相对 MPFR 为 100% exact，而 direct f64 只有 66.4% exact。
- `1e9` 默认中心：AVX2 BLA 约 8.9 ms，与 direct f64（约 7–8 ms）基本持平；该视角
  direct f64 仍可用，不会进入扰动路径。

视频生成实测（默认 mp4v，24 线程，`maxiter=1000`，zoom `1e14→1e16`，300 帧/10 秒）：

| 分辨率 | 视角 | BLA 总时间 | 平均吞吐 | 同分辨率浅层基线（编码参考） |
|---|---|---:|---:|---:|
| 640×360 | 内部型 | 238 ms | 1261 FPS | 224 ms / 1339 FPS |
| 640×360 | 边界 `c=i` | 249 ms | 1205 FPS | 224 ms / 1339 FPS |
| 1920×1080 | 内部型 | 1851 ms | 162 FPS | 1754 ms / 171 FPS |
| 1920×1080 | 边界 `c=i` | 1459 ms | 206 FPS | 1754 ms / 171 FPS |

1080p 深帧渲染约 3.1 ms/frame；视频生成速度主要受编码器和画面内容影响，而不是
BLA 渲染。这里的 FPS 是处理吞吐，不是视频播放帧率；codec/画质设置会改变编码开销。
按 direct 的单帧渲染时间投影（direct 在深帧并不准确，仅作性能参照）：内部型在
640p/1080p 约为 117/13 FPS，BLA 快约 10–12×；边界 `c=i` 约为 543/60 FPS，
BLA 快约 2–3.4×。

全范围 `1e6→1e16`（300 帧）时，640p/1080p 分别为 939 ms（320 FPS）和 7667 ms
（39 FPS）：耗时主要来自浅层 direct 帧（1080p 约 35–42 ms/frame），BLA 深帧约
3 ms/frame。BLA 只加速深层段；如果视频从浅层开始，整体墙钟时间仍由浅层 direct
渲染和编码主导。

视频只构建一次 BLA 表（使用最深视角的 `c_max`）。如果动画跨越很宽的扰动区间，
浅层扰动帧的块 radius 是按最深视角的 `c_max` 假设的，准确性建议单独抽查；
更保守的做法是按最浅扰动帧的 `c_max` 建表或分档重建。

默认动画（`start_zoom=0.8`、`end_zoom≈6.86e5`、1920×1080、`maxiter=2000`）
不会进入扰动路径：默认终点约 1.1e8 ULP，远高于 4 ULP 阈值，因此全程 direct，
不会构建 BLA 表。BLA 要生效，默认中心下 `--end-zoom` 在 1080p 大约需要 ≥2e13，
640×360 下大约需要 ≥6e13；浅层帧仍走 direct，BLA 只加速深段。

全范围动画 `1e6→1e16`（300 帧）时，640p/1080p 分别为 939 ms（320 FPS）和
7667 ms（39 FPS）：耗时主要来自浅层 direct 帧（1080p 约 35–42 ms/frame），
BLA 深帧约 3 ms/frame。也就是说，BLA 只加速深层段；如果视频从浅层开始，
整体墙钟时间仍由浅层 direct 渲染和编码主导。

AVX2 BLA vs 标量 BLA（`MB_PERTURBATION_KERNEL=bla-scalar`，640×360，单线程，其余条件相同）：

| 视角 | 标量 BLA | AVX2 BLA | 加速 |
|---|---:|---:|---:|
| 1e16 默认中心，`maxiter=1000` | 12.2 ms | 1.92 ms | 6.4× |
| 1e16 Misiurewicz，`maxiter=128` | 82.6 ms | 10.2 ms | 8.1× |

AVX2 内核每四列一组共享参考轨道索引；只有四个仍活跃的像素都满足块的 radius 且块内不逃逸时
才提交跳块，否则这一组走普通扰动步。glitch 组回退到标量 BLA 重算。这样结果不依赖像素如何
分组；测试覆盖的内部和边界视角上，逐像素迭代数与标量 BLA 完全一致。

CLI 的自动策略：只有 `maxiter >= 256`、参考轨道未提前逃逸且 BLA 表有有效跳块时默认使用
BLA；其他深层视角使用 AVX2 扰动。glitch 检测阈值为 `|Z+z|^2 < 1e-8 |Z|^2`，命中时
标量 BLA 依次用 4 个辅参考从 `iter=0` 重算，全部失败才回退直接 double 迭代。

AVX2 扰动 vs 标量扰动（`MB_PERTURBATION_KERNEL=scalar`，其余条件相同）：

| 视角 | 标量扰动 | AVX2 扰动 | 加速 |
|---|---:|---:|---:|
| 1e9 默认中心 | 80.9 ms | 16.5 ms | 4.9× |
| 1e16 Misiurewicz | 17.2 ms | 3.84 ms | 4.5× |

对照标量直接渲染：`1e9` 时 scalar direct 61.3 ms，AVX2 扰动 16.5 ms；`1e16` 时
scalar direct 4.18 ms，AVX2 扰动 3.84 ms。也就是说，SIMD 扰动已经快于标量直接路径，
但仍比 SIMD 直接路径慢约 2.3–3.5 倍。

初步结论：

- **AVX2 扰动内核相对标量扰动快约 4.5–4.9 倍**，且与标量逐像素迭代结果完全一致；
  当前相对 SIMD 直接路径慢约 2.3–3.5 倍。
- **AVX2 BLA 内核相对标量 BLA 快约 6.4–8.1 倍**，且逐像素迭代数完全一致；
  匹配 `maxiter` 时，内部型视角比 direct f64 快约 4.5–36×，边界型视角快约 1.3–5.4×；
  但短 `maxiter`（如 128）的硬边界视角可能慢于 direct。
- **AVX-512/NEON BLA 已加入**：AVX-512 为八路 opt-in（`bla-avx512`），NEON 为 AArch64
  两路默认内核；两者沿用相同的“所有活跃 lane 都能用块才提交”规则。AVX-512 在 SDE
  仿真下、NEON 在 qemu-aarch64 下通过内部/边界视角的逐像素一致性检查，尚未在真实
  AVX-512/ARM 硬件上做性能基准。
- **BLA 的收益取决于参考轨道覆盖、`maxiter` 和帧内逃逸分布**，不是简单的“内部/边界”二分：
  长 `maxiter`、参考轨道有界、像素扰动保持在块 radius 内时收益最大；参考轨道提前逃逸
  会回退到标量路径。因此按 `maxiter/reference` 自动选择，而不是全局替换。
- 相对标量直接路径，SIMD 扰动在 `1e16` 已基本持平/略快；BLA 在适合的视角更快。
- glitch 检测已经接入 BLA 路径，并接入 CPU 与 GPU 多参考 rebasing（主参考 + 4 辅参考重算）；
  主参考提前逃逸时标量扰动先尝试辅参考回退，double-single GPU 路径与预览渐进细化也已接入。
- float32 快 1.3–2.8 倍，但在 `1e9` 的边界视角已经基本不可用；只适合预览。
- float64 的 serious 误差在坐标 ULP 塌缩之前就会出现：`1e14` 时 32×32 的坐标间距
  仍有 11 ULP，但已有 1.8% serious 像素；因此只按 4 ULP 切换偏晚。若要求低误差导出，
  阈值可能需要提高到 8–16 ULP，或改成基于误差估计的自适应策略。当前可用
  `--perturbation-threshold` 调整默认阈值，便于继续做扫描。
- 高精度偏移：参考轨道改为围绕完整高精度中心计算并存储 double，像素只加视口偏移，
  避免中心残余 `C_lo` 在 `1e30` 附近被大数吞掉；`high_precision_tests` 新增 `1e35`
  Misiurewicz 边界逐像素 MPFR 对比。
- 多参考 rebasing（CPU + GPU）：`compute_reference_orbit_set` 生成主参考 + 4 个辅参考，
  `ReferenceOrbitSet`/`Mandelbrot::set_reference_orbits` 接入，标量 BLA 与 Vulkan/CUDA
  GPU BLA 在 glitch 时用辅参考重算；合成 glitch 测试与深缩放 BLA+多参考 MPFR 对比测试覆盖。
- 下一步优先级：FP64 较快 GPU 上的 GPU BLA/SA 与 GPU double-single 更多真实视角/8K 基准
  （当前硬件只有 RTX 5060 Laptop 慢 FP64 消费卡）、不同中心/分辨率上的阈值扫描、
  C ABI/Python 高精度字符串中心 API 与 0.9 GUI 功能；SA 的 CPU SIMD/GPU 化与自动
  skip/epsilon、GPU BLA 自动策略、GPU 多参考、提前逃逸回退、double-single GPU 与
  0.8 预览窗口已完成。

## 复现与测试

启用 HP 后：

```bash
cmake --preset linux-gcc-hp
cmake --build --preset linux-gcc-hp-release
ctest --test-dir build/linux-gcc-hp --output-on-failure -R high_precision
```

测试覆盖：

- 十进制中心字符串解析与 double 近似；
- 参考轨道前若干项与直接迭代的语义/数值一致；
- 深缩放中心精度：`1e35` Misiurewicz 边界视角与 MPFR 逐像素迭代数一致（验证完整高精度
  中心参考轨道，而非仅 double 取整中心）；
- 集合内中心（如 `0`、`-1`）的轨道长度和逃逸标志；
- 浅层/中等深度下扰动渲染与直接 f64 渲染的迭代数差异在容差内；
- AVX2 扰动与对应标量内核的逐像素迭代数完全一致（内部与边界视角）；
- AVX2/AVX-512/NEON BLA 与标量 BLA 的逐像素迭代数一致（对应内核在当前 CPU 可用时运行；
  AVX-512 通过 SDE、NEON 通过 qemu-aarch64 做过开发期验证）；
- SA+BLA（含 4..8 项自动选择、当前视角半径重建/缓存）与标量扰动逐像素一致；
- 多参考集合生成、合成主参考 glitch 的辅参考 rebase（与直接 double 回退区分），以及
  `1e35` 深缩放 BLA+多参考与 MPFR 逐像素一致；
- 提前逃逸回退：主参考 `c=0.26` 提前逃逸、四角辅参考覆盖时，标量扰动与 MPFR 逐像素一致；
- double-single GPU：`gpu_tests` 在 `1e6`/`1e9` 与 CPU float64/float32 对比（含行带）；
  `strategy_benchmark accuracy` 与 MPFR 比较 exact/serious/meanabs；
- `preview_tests` 覆盖渐进阶段、取消/最新帧优先、控制器交互/动画/精度策略与 headless
  selftest；开启 GUI 时 `preview_selftest` 额外运行 `MandelbrotExplorer --selftest`；
- `gpu_tests` 在 Vulkan/CUDA 可用时比较 GPU BLA/BLA+SA/多参考 glitch 重算与 CPU 标量 BLA
  （包括小行带）；lavapipe 与 RTX 5060 下均逐像素一致；
- `strategy_benchmark` 设置 `MB_BACKEND=cuda|vulkan|gpu|auto` 会额外比较 GPU direct
  float64/float32/double-single 与 GPU 扰动帧，包括真实 GPU 内部/边界/8K 基准。
