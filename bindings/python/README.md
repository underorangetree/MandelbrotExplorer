# Python 绑定

对 C ABI 共享库（`mandelbrot_explorer.dll` / `libmandelbrot_explorer.so` / `libmandelbrot_explorer.dylib`）的轻量
封装：ctypes + numpy，**无需编译步骤**，颜色与迭代数组都是零拷贝（库直接写入 numpy 缓冲）。

## 安装

### 使用 wheel

CI（`.github/workflows/python-wheels.yml`）为 Linux x86_64 / Windows x64 / macOS 15+ arm64 构建 wheel，
wheel 内已捆绑对应平台的核心库；Linux wheel 在 manylinux_2_28 容器内构建，兼容较旧的 glibc。
当前源码版本为 **0.8.0**；推送 `v*` tag 时会自动创建 Release，并在 Release 资产上传完成后
发布到 PyPI（Trusted Publishing）：

```bash
pip install mandelbrot-explorer==0.8.0           # 从 PyPI 安装（0.6.0 起）
# 或从 Release 下载对应平台的 wheel：
pip install mandelbrot_explorer-*-py3-none-*.whl
```

从 0.7.0 起，Linux 与 Windows 的 wheel 包含 Vulkan 后端：Linux 由 auditwheel 把 Vulkan loader
打包进 wheel，Windows 随包 `vulkan-1.dll`。没有可用 GPU 驱动/ICD 时 `backend="auto"` 仍回退 CPU；
wheel 不包含 CUDA（需源码构建 + nvcc）；macOS wheel 为 CPU-only（macOS 15+ arm64，
GPU 需要源码构建并安装 MoltenVK）。

wheel 不包含 OpenCV 版的视频库；`write_video` 需要另行构建 `mandelbrot_explorer_video` 并用环境变量
`MANDELBROT_EXPLORER_VIDEO_LIBRARY` 指向它（见第 4、5 节）。

### 从源码安装

先按仓库 README 构建共享库，再把库拷进包目录并安装：

```bash
cmake --build build --config Release
python bindings/python/stage_libraries.py --build-dir build/<平台-构建方式-模块>   # 需要视频库时加 --video
pip install bindings/python
```

也可以完全不安装：在仓库内直接运行（把 `bindings/python` 加入 `sys.path` 或从该目录运行），
绑定会自动在 `build/` 下查找库（见下节）。

## 使用

先构建共享库（`mandelbrot_explorer` 目标），然后：

```python
import mandelbrot_explorer as me

with me.Mandelbrot(1280, 720, max_iterations=1000, backend="auto") as m:   # threads 0 = auto
    m.set_view(4.0, -0.743643887037158704752191506114774,
               0.131825904205311970493132056385139)
    colors, iterations = m.render(colors=True, iterations=True)    # (h, w, 3) uint8 / (h, w) int32
    m.set_pixel_order("rgb")
    rgb = m.render()
    m.write_image("frame.bmp")                                      # bmp / pnm，无外部依赖
    m.set_precision("float32")                                      # 可选：更快，仅适合浅层缩放
    print(m.backend, m.device_name, m.supports_fp64, m.fp64_ratio)
```

`Mandelbrot(..., precision="float32")`、`render_frame(..., precision="float32")`、
`render_image(..., precision="float32")` 与 `write_video(..., precision="float32")` 可切换到
float32 内层计算（默认 `"float64"`；float32 的坐标精度约 7 位有效十进制数字，深缩放会失真）。

GPU 后端默认不启用：`Mandelbrot(..., backend="gpu"|"vulkan"|"cuda"|"auto")` 或
`set_backend()`；`gpu` 优先 CUDA 再 Vulkan，`auto` 在不可用或 GPU float64 过慢时回退 CPU，
默认 `"cpu"`。`render_frame` / `render_image` / `write_video` 也接受 `backend=` 参数。
`m.backend`、`m.device_name`、`m.supports_fp64`、`m.fp64_ratio` 可查询实际后端；
`m.device` 返回 GPU 设备索引（CPU 激活时返回请求的索引），`set_device(index)` 选择设备
（`-1` = 默认，先看 `MB_GPU_DEVICE`/`MB_CUDA_DEVICE`）；`Mandelbrot(..., device=...)`、
`render_frame`/`render_image`/`write_video(..., device=...)` 同样支持。
`m.float32_min_step_ulps` 返回当前视角相邻 float32 坐标的 ULP 间距（0 表示已塌缩，小于约 2
表示量化明显）。如果渲染中 GPU 失败，`m.backend_failed` 变为 True、`m.backend` 回退到
`"cpu"`，原因见 `m.backend_error`；再次调用 `set_backend()` 才会重试 GPU。需要构建时启用
`MANDELBROT_EXPLORER_WITH_GPU` / `MANDELBROT_EXPLORER_WITH_CUDA`；Linux/Windows 的 0.7.0+
wheel 已包含 Vulkan，macOS wheel 仍为 CPU-only。

一次调用（不需要 context）：

```python
colors = me.render_frame(1920, 1080, max_iterations=2000, zoom=2.0, center=(-0.5, 0.0),
                         backend="cuda")
me.render_image("frame.ppm", 1920, 1080, max_iterations=2000, format="pnm",
                precision="float32", backend="auto")
```

自定义缓冲（零拷贝，可复用）：

```python
import numpy as np
colors = np.empty((720, m.storage_width, 3), dtype=np.uint8)   # storage_width 是按 32 对齐的宽度
iterations = np.empty((720, m.storage_width), dtype=np.int32)
m.render_into(colors, iterations)                              # 使用 colors[:, :m.width] 得到有效区域
```

视频导出（需要 OpenCV 版的 `mandelbrot_explorer_video` 库；找不到库抛 `FileNotFoundError`，
没有可用编码器抛 `me.VideoError`）：

```python
me.write_video("zoom.mp4", 1920, 1080, max_iterations=2000, threads=0,
                        fps=60, duration=10, codec="h264", quality=-1,
                        backend="auto")
# 自定义视角：center 为中心点，start_zoom/end_zoom 为两端缩放（相等即静态视角）
# easing 可为 smoothstep（默认，三次贝塞尔缓动）或 linear（恒定逐帧倍率的线性推进）
me.write_video("custom.mp4", 1280, 720, fps=30, duration=5,
                        center=(-0.7436, 0.1318), start_zoom=1.0, end_zoom=1000.0,
                        easing="linear")
```

不传 `center`/`start_zoom`/`end_zoom`/`easing` 时使用与 CLI 相同的默认动画（默认缓动
`smoothstep`）；每帧倍率由帧数推算，最后一帧精确到达 `end_zoom`。

配色（上下文方法与属性，以及 `render_frame` / `render_image` / `write_video` 的关键字参数）：

```python
with me.Mandelbrot(640, 360) as m:
    m.set_palette_stops("#000000@0,#ff0000@0.25,#ffffff@1")  # 同时选中 custom
    # 均匀写法也可以：m.set_palette_stops("#000000,#ff0000,#ffffff")
    m.set_palette_cycle(64)       # 0 = 按 max_iterations 归一化
    m.set_smooth_color(True)      # 默认关闭
    m.set_interior_color("#102030")
    colors = m.render()

    print(m.palette, m.palette_stops, m.palette_cycle,
          m.smooth_color, m.interior_color)

colors = me.render_frame(
    640, 360, palette="custom",
    palette_stops="#000000@0,#ff0000@0.25,#ffffff@1",
    palette_cycle=64, smooth_color=True, interior_color="#102030")
```

`palette` 可为 `blackbody|grayscale|classic|custom`；自定义色标 2–16 个，位置在 `[0,1]` 内严格
递增，或全部省略位置自动均匀分布（两种写法不可混用）。平滑着色默认关闭，使用与 C++/GPU 相同的
512 段分段线性修正表（不做逐像素 `log(log(...))`）。

超过 `double` 的深缩放（高精度中心 + `mpfr_float` 参考轨道 + 扰动）目前只在 CLI 中提供
（`-DMANDELBROT_EXPLORER_WITH_HP=ON`）；Python/C ABI 的 `center` 仍是 `double`，尚未暴露
高精度字符串中心 API。

## 库的查找顺序

`m.set_...` 之前无需设置路径，绑定按以下顺序查找：

1. `mandelbrot.load_library("path")` 或构造函数 / 函数参数 `library=...`
2. 环境变量 `MANDELBROT_EXPLORER_LIBRARY`（视频库为 `MANDELBROT_EXPLORER_VIDEO_LIBRARY`）
3. 包目录（与 `__init__.py` 同级）
4. 仓库构建目录（`build/*/Release/mandelbrot_explorer.dll`、`build/*/libmandelbrot_explorer.so` 等）
5. 系统搜索路径（`mandelbrot_explorer.dll` / `libmandelbrot_explorer.so` / `libmandelbrot_explorer.dylib`）

## 自测与示例

```bash
python3 bindings/python/selftest.py --library build/<平台-构建方式-模块>/libmandelbrot_explorer.so
python3 bindings/python/examples/render_image.py --size 1280x720 --iterations out.bmp
```

`selftest.py` 需要 numpy；缺少 numpy 时以退出码 3 跳过（与 ctest 的 `SKIP_RETURN_CODE` 一致），
`cmake` 找到 Python 解释器时会自动把它注册为 `python_binding` 测试。
