# 高精度中心与参考轨道

本文说明深缩放路径的精度设计、依赖和当前实现。它补充
[FP32/FP64 精度与深度对照表](precision.md)：对照表回答“double 能到多深”，本文回答
“超过 double 之后怎么办”。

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
   实现上把 \(C\) 拆成 double 取整部分 \(C_{hi}\) 和残余 \(C_{lo}\)：参考轨道围绕
   \(C_{hi}\) 计算并存储为 double，\(C_{lo}\) 加到每个像素的偏移量上。这样中心可保留约
   double-double 级别（~32 位十进制）的精度，而不必用高精度存储整条轨道。
2. 对像素 \(c=C+\delta c\)，令 \(z_n=Z_n+\delta z_n\)，则
   \[
   \delta z_0=0,\qquad
   \delta z_{n+1}=2Z_n\delta z_n+\delta z_n^2+\delta c
   \]
3. 每像素只用 `double` 迭代 \(\delta z_n\)，逃逸判断用 \(|Z_n+\delta z_n|\ge 2\)。

参考轨道只需要一条，且当前动画中心固定，所以整段视频可以复用同一条轨道。
高精度库的成本只发生在启动时的一次轨道计算，而不是每帧、每像素。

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
MPFR/GMP，Windows 复制 vcpkg DLL，macOS 使用 Homebrew 的 `mpfr`/`gmp`。当前的 v0.7.0
发布资产早于该集成，不包含高精度路径。

## 命令行行为

- `--center <X,Y>` 接受十进制字符串，保留完整有效数字，例如：
  ```bash
  MandelbrotExplorer --center \
    "-0.743643887037158704752191506114774,0.131825904205311970493132056385139" \
    --start-zoom 1e6 --end-zoom 1e14 -o deep.mp4
  ```
- 中心仍限制在 `[-10, 10]`；超出 `double` 精度的位数只有在需要深缩放时才会被使用。
  当前默认中心字符串约 51 位十进制数字；更深的缩放需要显式传入更多位数的 `--center`。
- `--end-zoom` 的上限已提高到 `1e300`，但实际可用深度还取决于中心字符串的位数、
  MPFR 位数和参考轨道长度。当前扰动偏移仍是 `double`，因此中心残余 \(C_{lo}\) 只能保留
  约 32 位十进制精度，实际可靠深度约 **1e30**；更深的视角需要后续的 double-double 或
  高精度偏移后端。
- 精度位数按最深视角自动选择：
  \[
  \text{bits}=\lceil\log_2(\text{zoom})\rceil+
  \lceil\log_2(\max(1,|\text{center}|))\rceil+64
  \]
  并限制在 `[64, 4096]`。64 位是保护位；实际误差仍需通过对比测试验证。
- 启动时计算一次参考轨道，之后每一帧根据当前视角判断：
  - `float64` 的相邻像素坐标间距 `< 4 ULP` 时，使用扰动路径；
  - 否则使用现有 `float64` SIMD 内核（或 GPU 后端）。
- `--precision float32` 只影响浅层直接渲染；扰动路径固定使用 `double` 偏移量。
- 参考轨道长度覆盖 `Z_0..Z_maxiter`；中心在集合内时轨道覆盖所有迭代。

## 当前实现与限制

当前实现（0.8 基础设施）包括：

- 高精度中心字符串解析和自动位数选择；
- `mpfr_float` 参考轨道计算，以及 `Mandelbrot` 的参考轨道接入；
- 标量 CPU 扰动渲染路径，按行复用现有线程池和颜色表；
- 高精度测试：中心字符串解析、参考轨道数值与逃逸行为、扰动与直接 f64 渲染对比。

尚未实现：

- **glitch 检测与 rebasing**：极深视角、参考轨道选择不佳时可能出现块状伪影；
- **级数近似 / BLA**：深缩放每像素仍要跑完整迭代；
- **SIMD / GPU 扰动内核**：目前是标量 double，比普通 f64 内核慢；GPU 后端只在浅层帧使用；
- **C ABI / Python 的高精度字符串中心 API**：目前只有 CLI 和 C++ 核心接口；库调用者仍使用
  `double` 中心；
- **逐像素变精度**：不打算实现，精度按序列固定，必要时按帧切换；
- **double-double / double-single 内核**：后续用于消费级 GPU 的性能路径。

## 固定精度还是变精度

对渲染序列建议**固定精度**：

- 一段动画的缩放范围已知，按最深的 `end_zoom` 选一次 MPFR 位数；
- 参考轨道用这个固定位数计算一次，所有帧复用；
- 浅层帧走 double 内核，深层帧走扰动；这是“按帧切换路径”，不是“按像素变精度”。

不推荐在同一帧内按像素改变精度：分支会破坏 SIMD，且不同精度的结果难以保持一致。
交互式预览可以在跨过深度阈值时切换精度层并重算参考轨道，但这属于后续的预览/实时渲染工作。

## 性能预期

- 参考轨道：一次 MPFR 迭代，长度最多 `maxiter`；相对于整段视频可忽略。
- 扰动路径：每像素一次 double 迭代链，但每次迭代要读参考轨道并多做几次乘加；
  当前标量实现预计比普通 f64 内核慢，具体倍数需在目标机器上测量。
- 浅层帧仍走原有 SIMD/GPU 路径，不会被高精度库拖慢。
- 真正的性能提升来自后续的 glitch 处理、级数近似、SIMD 扰动内核和 double-single GPU 路径。

## 复现与测试

启用 HP 后：

```bash
cmake --preset linux-gcc -DMANDELBROT_EXPLORER_WITH_HP=ON
cmake --build --preset linux-gcc-release
ctest --test-dir build/linux-gcc --output-on-failure -R high_precision
```

测试覆盖：

- 十进制中心字符串解析与 double 近似；
- 参考轨道前若干项与直接迭代的语义/数值一致；
- 集合内中心（如 `0`、`-1`）的轨道长度和逃逸标志；
- 浅层/中等深度下扰动渲染与直接 f64 渲染的迭代数差异在容差内。
