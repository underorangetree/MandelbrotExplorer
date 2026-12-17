# FP32 / FP64 精度与深度对照表

> 超过 `double` 的深缩放路径见 [高精度中心与参考轨道](high-precision.md)；GPU 后端与限制总览见
> [GPU 后端与限制说明](gpu.md)；GUI 操作见 [预览窗口使用指南](gui.md)。

## 快速选择：精度与深度

下表给出 1920×1080、默认中心 `(-0.7436, 0.1318)` 量级下的经验范围；实际可用深度由坐标量级和
分辨率决定，精确判断请看下方 A/B/C 表或运行时 ULP 诊断。

| 模式 | 实现/可用环境 | 适用深度（经验值） | 取舍与限制 |
| --- | --- | --- | --- |
| `float32` | CPU AVX2/AVX-512/NEON 或 GPU direct | 浅层，约到 `1e3`；中心离原点越远越早失效 | 最快，适合预览草稿/实时交互；边界像素差异可能出现，不能作为深缩放最终质量 |
| `float64` | CPU 多线程或 GPU direct（需要 GPU FP64） | 约 `1e12`–`1e13` 以内直接渲染 | 默认标准精度；GPU FP64 慢时 `auto` 回退 CPU；低于扰动阈值且有 HP 构建时自动转参考轨道扰动，否则报错/提示精度受限 |
| `double-single`（`ds`） | Vulkan/CUDA GPU direct；CPU 自动回退 float64 | 约 48 位精度；预览在 256 个 double ULP 以下视为精度受限 | 不依赖 GPU FP64，消费卡上兼顾速度与精度；深于其阈值后需 CPU HP 或降低缩放 |
| **HP**（`WITH_HP=ON`） | CPU MPFR/GMP 参考轨道 + 扰动/BLA/SA；CLI/测试构建，C ABI/Python 无高精度字符串中心 API | `1e13` 以上直至 `1e35+`（需足够位数的 `--center` 十进制文本） | 深层唯一完整精度路径；参考轨道构建成本一次摊销，C ABI/Python 保持无 MPFR 依赖 |

选择建议：

- **浅层/实时预览草稿**：`double-single`（GPU 默认）或 `float32`（最快）；不舍得精度时直接用
  `float64` CPU。
- **普通导出（到约 `1e12`）**：`float64` CPU，或 FP64 较快的 GPU。
- **深层导出（超过 `float64` 坐标分辨率）**：使用 `-DMANDELBROT_EXPLORER_WITH_HP=ON` 构建，
  提供足够长的 `--center` 文本，并接受 CPU 参考轨道/BLA/SA（GPU BLA 仅在参考轨道未提前逃逸且
  策略判定更快时使用）。
- **只需要 C ABI/Python 库**：库目前只接受 `double` 中心并使用 `float64`/`float32`/`double-single`
  能表达的范围；需要超高精度中心时使用 CLI 或自行在 C++ 中安装参考轨道。

## 总体限制与注意事项

- **精度不是由 zoom 单独决定**：坐标是否可以区分取决于 `delta / ulp(|c|)`；中心坐标量级越大，
  或分辨率越高，同一 zoom 下的 `step_ulps` 越小。运行时以 `float32_min_step_ulps()` /
  `float64_min_step_ulps()` 和实际坐标数组诊断为准；CLI 在 float32 间距 `< 2 ULP` 或 `0 ULP`
  时打印警告，float64 低于 `--perturbation-threshold`（默认 4）时按 HP/扰动策略处理。
- **浮点边界敏感性**：即使中央像素间距大于 2 ULP，边界像素仍可能因舍入差异改变逃逸迭代数；
  表 C 的 `diff_frac`/`serious_frac` 是实测统计，不是保证。深层/最终输出请用 `float64` 或 HP，
  `float32` 只建议做交互草稿或快速预览。
- **double 直接路径的深度上限**：超过约 `1e12`–`1e13`（取决于中心和分辨率）后，double 坐标
  间距不足 4 ULP；有 HP 时 CLI/预览切换参考轨道扰动/BLA/SA，没有 HP 时 CLI 会报错要求 HP
  构建，预览标记 `precision limited` 或停在直接精度。
- **double-single 不是无限精度**：GPU 上用 `(hi, lo)` 两个 float 表示坐标约 48 位；预览将
  `< 256` 个 double ULP 视为双单精度受限并转 CPU HP 或提示；CPU 上 `--precision double-single`
  只是回退 float64（不是软件 double-single 计算）。
- **HP 是可选编译组件**：只链接到 CLI 和 HP 测试，核心库、C ABI、Python wheel 保持
  MPFR-free；C ABI/Python 没有高精度字符串中心 API。HP 位数按最深视角选择并限制在
  `[64, 4096]`，`--center` 字符串需提供约 `log10(zoom)` 位以上有效数字；`--end-zoom` 上限
  `1e300`。参考轨道提前逃逸或无法覆盖 `max_iterations` 时会回退标量/直接路径。
- **GPU 限制**：无 CPU+GPU 混合调度；GPU 失败按路径回退 CPU；CUDA 需要构建期 CUDA Toolkit
  （运行期只需 NVIDIA 驱动），Vulkan 需要 loader 与 Vulkan 1.2 + `storageBuffer8BitAccess`；
  macOS wheel 为 CPU-only；CI 无真实 GPU；GPU direct/BLA 路径暂不使用有理帧复用。
- **有理帧复用**：仅在 CPU direct 路径启用（默认 3% 实测逐位吻合阈值，`MB_FRAME_REUSE=off`
  可关闭）；GPU/BLA 扰动帧仍完整渲染。
- **视频输出**：`mandelbrot_explorer_video`/CLI 视频编码依赖 OpenCV 4.x `core` + `videoio`
  及可用编码后端；`-DMANDELBROT_EXPLORER_WITH_VIDEO=OFF` 时只有核心库/C ABI 可用。

本文回答两个不同的问题：

1. **坐标分辨率**：在当前中心和分辨率下，float32 / float64 的相邻像素坐标还能不能区分？
   这是下表 A 的“坐标上限”。
2. **实际渲染差异**：在坐标还能区分时，float32 与 float64 的逃逸迭代差多少？
   这是下表 C 的实测结果。坐标精度只是**必要条件**，内层迭代的舍入也会影响边界像素。

## 指标定义

`Mandelbrot::setView` 的像素间距为：

```
delta = 4 / max(width, height) / zoom
```

即横向视野宽度为 `4 / zoom`。对视角内最大坐标绝对值 `M`：

```
ulp(M)     = nextafter(M) - M       // 目标精度
step_ulps  = delta / ulp(M)
```

- `step_ulps >= 2`：坐标分辨率足够，通常可用；
- `1 <= step_ulps < 2`：量化明显；
- `0`：相邻像素落到同一个浮点数，坐标塌缩。

`M` 近似为：

```
M = max(|center_x| + 2/zoom,
        |center_y| + 2*height/(width*zoom))
```

深缩放时 `M ≈ max(|center_x|, |center_y|)`，所以**中心坐标量级比 zoom 更关键**。
中心在 `1e6` 附近时，float32 即使 `zoom = 1` 也可能无法区分相邻像素。

> 表中的 `2 ULP` 是警告阈值，不是数学正确性保证。坐标可分辨不代表边界迭代完全一致；
> 反之，坐标已经塌缩时边界必然不可靠。

## 表 A：坐标分辨率上限（≥ 2 ULP）

中心取 `(c, 0)`；数字是该分辨率下保持 `step_ulps >= 2` 的最大 zoom。由
`tools/precision_table.py` 生成（float32 已通过 `--check` 与库的
`float32_min_step_ulps` 对齐）。

| 中心 \|c\| | 精度 | 1280×720 | 1920×1080 | 3840×2160 |
|---:|---:|---:|---:|---:|
| 0 | f32 | 边缘限制 | 边缘限制 | 边缘限制 |
| 0 | f64 | 边缘限制 | 边缘限制 | 边缘限制 |
| 0.25 | f32 | 5.2e+04 | 3.5e+04 | 1.7e+04 |
| 0.25 | f64 | 2.8e+13 | 1.9e+13 | 9.4e+12 |
| 0.5 | f32 | 2.6e+04 | 1.7e+04 | 8.7e+03 |
| 0.5 | f64 | 1.4e+13 | 9.4e+12 | 4.7e+12 |
| 0.75 | f32 | 2.6e+04 | 1.7e+04 | 8.7e+03 |
| 0.75 | f64 | 1.4e+13 | 9.4e+12 | 4.7e+12 |
| 1 | f32 | 1.3e+04 | 8.7e+03 | 4.4e+03 |
| 1 | f64 | 7e+12 | 4.7e+12 | 2.3e+12 |
| 10 | f32 | 1.6e+03 | 1.1e+03 | 5.5e+02 |
| 10 | f64 | 8.8e+11 | 5.9e+11 | 2.9e+11 |
| 1e+03 | f32 | 26 | 17 | 8.5 |
| 1e+03 | f64 | 1.4e+10 | 9.2e+09 | 4.6e+09 |
| 1e+06 | f32 | < 1 | < 1 | < 1 |
| 1e+06 | f64 | 1.3e+07 | 9e+06 | 4.5e+06 |
| 1e+09 | f32 | < 1 | < 1 | < 1 |
| 1e+09 | f64 | 1.3e+04 | 8.7e+03 | 4.4e+03 |

要点：

- **中心量级是主因**：`|c|` 增大 10 倍，允许的 zoom 约缩小 10 倍；分辨率翻倍也会减半。
- `0.5 ≤ |c| < 1` 的 ULP 相同，所以 0.5 与 0.75 的上限相同；到 `|c| = 1`（进入下一个
  binade）上限减半。
- `边缘限制`：中心为 0 时，视角边缘坐标 `≈ 2/zoom` 随 zoom 一起缩小，其 ULP 也同步缩小，
  `step_ulps` 近似恒为 `2^24/width`（f32）或 `2^53/width`（f64），在这些分辨率下没有坐标塌缩。
  实际深度由迭代舍入和边界混沌决定，需要实测。
- 典型动画中心 `|c| ≈ 0.75`、1920×1080：f32 约 `1.7e4`，f64 约 `9.4e12`；4K 约减半。

## 表 B：默认动画中心的运行时 ULP 间距

默认动画中心 `(-0.743644, 0.131826)`，1920×1080：

| zoom | f32 最小 ULP | f64 最小 ULP |
|---:|---:|---:|
| 1e+02 | 349 | 1.88e+11 |
| 1e+03 | 34 | 1.88e+10 |
| 5e+03 | 6 | 3.75e+09 |
| 1e+04 | 3 | 1.88e+09 |
| 2e+04 | 1 | 9.38e+08 |
| 1e+05 | 0 | 1.88e+08 |
| 1e+06 | 0 | 1.88e+07 |

这组数字与 `float32_min_step_ulps` 的运行时警告一致：f32 在 `2e4` 左右降到 1 ULP，
`1e5` 开始塌缩；f64 在同一视角仍有上亿 ULP 的余量。

## 表 C：float32 vs float64 实测差异

640×360，`maxiter = 1000`，默认动画中心；由 `tools/precision_compare.py` 生成：

| zoom | diff_frac | serious_frac | max \|Δiter\| | boundary_avg |
|---:|---:|---:|---:|---:|
| 1e+02 | 4.786% | 0.741% | 865 | 7.57 |
| 1e+03 | 6.713% | 0.013% | 838 | 4.07 |
| 5e+03 | 24.379% | 0.041% | 901 | 15.3 |
| 1e+04 | 30.160% | 0.047% | 866 | 18.9 |
| 2e+04 | 23.012% | 0.033% | 885 | 14.4 |
| 5e+04 | 34.852% | 0.058% | 877 | 22.2 |
| 1e+05 | 45.030% | 0.128% | 885 | 29 |
| 1e+06 | 40.442% | 3.171% | 784 | 79.2 |

- `diff_frac`：迭代值不同的像素比例（边界 ±1 也会计入）。
- `serious_frac`：一边在集合内（`iter == maxiter`）、另一边逃逸的像素比例，视觉上最严重。
- 即使 zoom 较低、坐标有几百 ULP 余量，f32 的**内层迭代舍入**仍会让边界像素出现较大差异；
  因此 f32 只适合预览/草稿，导出应使用 f64。
- 随着 zoom 增加，坐标塌缩与迭代误差叠加，`serious_frac` 明显上升；表 A 是坐标上限，
  表 C 是实际视觉风险。

## 如何复现

```bash
# 表 A + 表 B（不需要编译）
python tools/precision_table.py

# 校验脚本的 float32 值与库的运行时诊断一致
python tools/precision_table.py --check --library build/.../mandelbrot_explorer.dll

# 表 C（需要 numpy 与已构建的 C ABI 库）
python tools/precision_compare.py --width 640 --height 360 --max-iterations 1000
```

`--check` 是手动校验（不注册为 CTest，避免不同 Python/平台的 fma 差异影响 CI）；
表 C 同样是手动/基准脚本，不作为 CI 门槛。

## 限制与后续

- 表 A 只描述**坐标分辨率**；f64 的迭代舍入和边界混沌可能在更浅的深度就开始影响像素。
  可以用 `mpmath` 对少量边界像素做 50 位参考迭代，作为 f64 的实测补充（尚未加入仓库）。
- 表 C 依赖具体视角的边界密度与 `maxiter`；换视角/提高 maxiter 后比例会变化，但趋势一致。
- 超过 f64 的深缩放见 [高精度中心与参考轨道](high-precision.md)：可选 HP 构建使用
  Boost.Multiprecision `mpfr_float` 参考轨道 + `double` 扰动；glitch/rebasing、级数近似与
  double-single 仍在计划中。当前 f64 仍是默认导出精度。
- 运行时请以 `float32_min_step_ulps` 的警告为准；本文表格用于选型和文档，不替代实际检查。
