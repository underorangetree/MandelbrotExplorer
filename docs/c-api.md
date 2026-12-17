# C ABI 使用教程

MandelbrotExplorer 提供两个 C ABI 共享库，任何支持 FFI 的语言都可以调用：

| 库 | 头文件 | 职责 | 运行期依赖 |
| --- | --- | --- | --- |
| `mandelbrot_explorer` | `include/mandelbrot_explorer/mandelbrot_explorer.h` | 渲染（颜色/迭代）、写图、取消 | 无（仅系统线程库） |
| `mandelbrot_explorer_video` | `include/mandelbrot_explorer/video.h` | 缩放动画导出视频 | OpenCV（core + videoio） |

导出的 C 符号以 `mb_` 开头，错误通过 `mb_status` 返回；C++ 异常不会穿过库边界。

## 构建

正常构建（见 README）会生成：

- Linux/macOS：`build/<平台-构建方式-模块>/libmandelbrot_explorer.so`、
  `build/<平台-构建方式-模块>/libmandelbrot_explorer_video.so`（macOS 为 `.dylib`，带
  `SOVERSION` 符号链接）；
- Windows：`build/<平台-构建方式-模块>/<config>/mandelbrot_explorer.dll` 与导入库 `.lib`
  （`<config>` 如 `Release`）。

头文件在 `include/mandelbrot_explorer/`。也可以 `cmake --install <build> --prefix <dir> --config Release`
安装：`bin/`（两个共享库、CLI 应用 `MandelbrotExplorerCLI` 与可选 GUI `MandelbrotExplorer`）、
`include/`、`lib/cmake/MandelbrotExplorer/`（CMake 包）。
Windows 上使用 vcpkg 预设时，OpenCV 运行库及其第三方依赖会一并安装到 `bin/`。

Windows 上核心库没有额外运行期依赖；`mandelbrot_explorer_video` 需要 OpenCV 的 DLL 位于
`PATH` 或 exe 同目录。

### 在 CMake 项目中使用

安装后可以直接被 CMake 项目消费：

```cmake
find_package(MandelbrotExplorer CONFIG REQUIRED)
target_link_libraries(app PRIVATE MandelbrotExplorer::mandelbrot_explorer)        # 无依赖的核心库
target_link_libraries(app PRIVATE MandelbrotExplorer::mandelbrot_explorer_video)  # 可选：OpenCV 版视频库
```

用 `-DCMAKE_PREFIX_PATH=<安装前缀>`（或 `MandelbrotExplorer_DIR=<前缀>/lib/cmake/MandelbrotExplorer`）
指向安装位置；以 `MANDELBROT_EXPLORER_WITH_VIDEO=OFF` 构建的安装只提供核心目标。CMake 会按
`SameMinorVersion` 校验版本（0.x 期间次版本变化视为可能不兼容）。Windows 上运行期还需要把
`bin/` 下的 DLL 放到可执行文件旁或 `PATH` 中。

## 核心概念

### 上下文与线程

`mb_create(width, height, max_iterations, threads)` 创建自带工作线程池的渲染上下文；
`threads = 0` 表示自动（按硬件并发数）。**一个 context 不要跨线程并发调用**，建议每个线程
使用独立 context；`mb_cancel` 是唯一例外，可从任意线程调用。

### 尺寸与填充

- `mb_width()` / `mb_height()`：请求的（有效）尺寸；
- `mb_storage_width()`：实际行宽，按 32 列对齐（SIMD 内核按整块渲染）。

每行缓冲区至少要有 `mb_storage_width() * 3` 字节，但只有前 `mb_width()` 列有意义。

### 频道顺序

默认 `MB_BGR`（OpenCV/FFmpeg 顺序）；`mb_set_pixel_order(ctx, MB_RGB)` 切换到 RGB
（numpy/PIL 顺序）。切换只影响后续渲染。

### 配色

默认 `blackbody`；`mb_set_palette(ctx, "blackbody"|"grayscale"|"classic"|"custom")` 切换调色板。
自定义渐变用 `mb_set_palette_stops(ctx, "#000000@0,#ff0000@0.25,#ffffff@1")`（2–16 个色标；
也支持均匀的 `#RRGGBB,...`，两种写法不可混用；设置后自动切到 `custom`）。
`mb_set_palette_cycle(ctx, n)` 设置自定义渐变周期（`0` = 按 `max_iterations` 归一化，`>0` 每
`n` 次迭代循环）；`mb_set_smooth_color(ctx, 0|1)` 开关平滑着色（默认关闭，使用分段线性查表）；
`mb_set_interior_color(ctx, 0xRRGGBB)` 设置内部色。对应的 `mb_palette`、`mb_palette_stops`、
`mb_palette_cycle`、`mb_smooth_color`、`mb_interior_color` 返回当前值；非法色标、循环或开关值
返回 `MB_INVALID_ARGUMENT`。`mb_palette_stops` 返回的字符串指针在下次调用同一 context 的该函数
或销毁 context 前有效。

```c
mb_set_palette_stops(ctx, "#000000@0,#ff0000@0.25,#ffffff@1");
mb_set_palette_cycle(ctx, 64);
mb_set_smooth_color(ctx, 1);
mb_set_interior_color(ctx, 0x102030);
```

### 计算精度

默认 `MB_FLOAT64`；`mb_set_precision(ctx, MB_FLOAT32)` 切换到单精度内层迭代，SIMD 每次可处理
两倍像素（吞吐通常提升 1.3–2×），但 float 坐标只有约 7 位有效十进制数字，只适合浅层缩放。
实际可用深度取决于坐标量级的 float ULP（中心离 0 越远越差），不只是像素间距。
`mb_get_precision(ctx)` 查询当前值（`MB_FLOAT64` / `MB_FLOAT32`，`NULL` 返回 -1）。
一次性 API 使用 `mb_render_params.precision`，视频 API 使用 `mb_video_params.precision`
（两者都是后加字段，仅当 `struct_size` 覆盖时读取，默认 `MB_FLOAT64`）。
`mb_float32_min_step_ulps(ctx)` 返回当前视角下相邻 float32 坐标在 ULP 度量下的最小间距：
`0` 表示相邻像素落到同一个 float（画面块状），小于约 `2` 表示量化明显；`NULL` 返回 -1。

超过 `double` 的深缩放（高精度中心 + 参考轨道 + 扰动）目前只在 CLI 中提供，需要
`-DMANDELBROT_EXPLORER_WITH_HP=ON`；C ABI/Python 的 `center_x/center_y` 仍是 `double`，
尚未暴露高精度字符串中心 API。设计见 [high-precision.md](high-precision.md)。

### GPU

默认 `MB_BACKEND_CPU`；`mb_set_backend(ctx, backend)` 选择 `MB_BACKEND_CPU`、`MB_BACKEND_GPU`
（优先 CUDA 再 Vulkan）、`MB_BACKEND_VULKAN`、`MB_BACKEND_CUDA` 或 `MB_BACKEND_AUTO`
（不可用/FP64 过慢时回退 CPU）。显式 GPU 不可用返回 `MB_GPU_UNAVAILABLE`，未知枚举返回
`MB_INVALID_ARGUMENT`。

```c
mb_set_backend(ctx, MB_BACKEND_AUTO);
if (mb_get_backend(ctx) == MB_BACKEND_CUDA) {
    printf("CUDA: %s, FP64 ratio %.3f\n", mb_device_name(ctx), mb_fp64_ratio(ctx));
}
/* 或显式选择 */
mb_set_backend(ctx, MB_BACKEND_VULKAN);
```

查询接口：`mb_get_backend`（实际生效的 CPU/Vulkan/CUDA）、`mb_backend_name`、
`mb_set_device`/`mb_get_device`、`mb_device_name`、`mb_supports_fp64`、`mb_fp64_ratio`
（首次调用可能运行短 GPU 基准）。`mb_set_device(ctx, index)` 选择 GPU 设备（0 起，-1 = 默认：
先看 `MB_GPU_DEVICE`/`MB_CUDA_DEVICE`，再按独显优先）；已有 GPU 后端会用新索引重建，失败时
保留原后端并返回 `MB_GPU_UNAVAILABLE`。
渲染失败时后端会禁用并回退 CPU；`mb_backend_failed`/`mb_backend_error` 查询原因，之后需再次
调用 `mb_set_backend` 才会重试 GPU。一次性 API 使用 `mb_render_params.backend`/`.device`，视频 API
使用 `mb_video_params.backend`/`.device`；它们都是追加的可选字段，仅当 `struct_size` 覆盖时读取，
`backend` 默认 `MB_BACKEND_CPU`，`device` 默认 `-1`（一次性结构体若整体清零则 device 为 0）。

### 迭代数组

`mb_render_outputs()` 可以同时输出颜色和 int32 的每像素逃逸代数：集合内部为
`max_iterations`。两个 stride 的单位都是**字节**。

### 错误处理

所有可能失败的调用返回 `mb_status`：

| 状态码 | 含义 |
| --- | --- |
| `MB_OK` | 成功 |
| `MB_INVALID_ARGUMENT` | 参数或上下文非法 |
| `MB_INTERNAL_ERROR` | 内存或文件等内部错误 |
| `MB_CANCELLED` | 渲染被取消，帧为部分渲染 |
| `MB_VIDEO_ERROR` | 编码器打不开（仅视频 API） |
| `MB_GPU_UNAVAILABLE` | 显式请求的 GPU 后端不可用或不支持所需精度 |

`mb_last_error()` 返回**当前线程**最近一次失败的消息；`mb_create()` 失败返回 `NULL`
（用 `mb_last_error()` 取原因），其余函数对 `NULL` context 分别返回
`MB_INVALID_ARGUMENT` / `0` / `NULL`（`mb_get_precision` 返回 -1）。

### 取消

`mb_cancel(ctx)` 请求取消进行中的渲染：调用在已启动的行渲染完后返回 `MB_CANCELLED`，
帧是部分渲染的。标志是粘性的，**下一次渲染开始时会自动清除**。

## 最小示例（C）

```c
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "mandelbrot_explorer/mandelbrot_explorer.h"

int main(void) {
    mb_context* ctx = mb_create(1280, 720, 1000, 0); /* threads 0 = auto */
    if (ctx == NULL) {
        fprintf(stderr, "%s\n", mb_last_error());
        return 1;
    }

    /* 深焦点，与 CLI/视频动画的目标中心一致 */
    mb_set_view(ctx, 4.0, -0.743643887037158704752191506114774,
                         0.131825904205311970493132056385139);

    const size_t color_stride = (size_t)mb_storage_width(ctx) * 3;
    const size_t iter_stride  = (size_t)mb_storage_width(ctx) * sizeof(int32_t);
    uint8_t* colors     = malloc((size_t)mb_height(ctx) * color_stride);
    int32_t* iterations = malloc((size_t)mb_height(ctx) * iter_stride);
    if (colors == NULL || iterations == NULL) {
        return 1;
    }

    const mb_status status = mb_render_outputs(ctx, colors, color_stride, iterations, iter_stride);
    if (status != MB_OK) {
        fprintf(stderr, "%s\n", mb_last_error());
        return 1;
    }

    /* 迭代数组按 storage_width 索引（不是 mb_width） */
    printf("center iteration count: %d\n",
           iterations[(size_t)(mb_height(ctx) / 2) * mb_storage_width(ctx) + mb_width(ctx) / 2]);

    free(iterations);
    free(colors);
    mb_destroy(ctx);
    return 0;
}
```

编译运行（Linux）：

```bash
gcc example.c -Iinclude -Lbuild -lmandelbrot_explorer -Wl,-rpath,$PWD/build -o example
./example
```

Windows（MSVC 开发者命令行）：

```bat
cl example.c /Iinclude /link build\windows-msvc-vs2026-base\Release\mandelbrot_explorer.lib
```

把 `mandelbrot_explorer.dll` 放到 exe 同目录或加入 `PATH` 后运行。

## 一次性参数 API

不管理 context 时，用 `mb_render_params`（必须填 `struct_size`）+ `mb_render_frame` /
`mb_render_image` 渲染单帧。注意：一次性 API 不返回 `mb_storage_width()`，行宽需自行按
32 列对齐推算：

```c
#include <stdint.h>
#include <stdlib.h>
#include "mandelbrot_explorer/mandelbrot_explorer.h"

int main(void) {
    mb_render_params params = {0};
    params.struct_size = sizeof(params);
    params.width = 1280;
    params.height = 720;
    params.max_iterations = 1000;
    params.zoom = 2.0;
    params.center_x = -0.5;
    params.center_y = 0.0;
    params.kernel = "scalar";   /* NULL 或 "auto" = 运行时选择 */
    params.pixel_order = MB_BGR;
    params.precision = MB_FLOAT32; /* 可选：更快，仅浅层缩放适用；默认 MB_FLOAT64 */
    params.backend = MB_BACKEND_AUTO; /* 可选：cpu|gpu|vulkan|cuda|auto；默认 MB_BACKEND_CPU */
    params.device = -1;         /* 可选：GPU 设备索引，-1 = 默认 */

    /* 行宽的填充规则与 mb_storage_width() 相同：对齐到 32 的倍数 */
    const size_t storage_width = ((size_t)params.width + 31u) & ~(size_t)31u;
    uint8_t* colors = (uint8_t*)malloc((size_t)params.height * storage_width * 3);
    if (colors == NULL) {
        return 1;
    }

    const mb_status status = mb_render_frame(&params, colors, storage_width * 3, NULL, 0);
    /* mb_render_image(&params, "frame.bmp", MB_IMAGE_BMP) 可直接写图，无需自己分配 */
    free(colors);
    return status == MB_OK ? 0 : 1;
}
```

`width` / `height` / `max_iterations` / `threads` / `pixel_order` / `precision` / `backend` / `device`
非法都会返回 `MB_INVALID_ARGUMENT`；`iterations` 输出与颜色输出至少要设置一个。

## 导出动画视频

```c
#include <stdio.h>
#include "mandelbrot_explorer/video.h"

int main(void) {
    mb_video_params vp = {0};
    vp.struct_size = sizeof(vp);
    vp.width = 1280;
    vp.height = 720;
    vp.max_iterations = 1000;
    vp.threads = 0;              /* 0 = auto */
    vp.fps = 60;
    vp.duration_seconds = 10;
    vp.kernel = "auto";          /* NULL = auto */
    vp.pixel_order = MB_BGR;
    vp.codec = "h264";           /* NULL 或空串 = "mp4v" */
    vp.quality = -1;             /* < 0 = 编码器默认 */
    vp.precision = MB_FLOAT64;   /* 可选：MB_FLOAT32 更快，仅浅层缩放适用 */
    vp.backend = MB_BACKEND_AUTO;/* 可选：cpu|gpu|vulkan|cuda|auto */
    vp.device = -1;              /* 可选：GPU 设备索引，-1 = 默认 */
    vp.easing = MB_EASING_SMOOTHSTEP; /* 可选：MB_EASING_SMOOTHSTEP 或 MB_EASING_LINEAR */
    /* 可选配色（最新追加字段；全 0 = 默认 blackbody/无平滑/黑色内部色） */
    vp.palette = "custom";       /* NULL/空 = blackbody */
    vp.palette_stops = "#000000@0,#ff0000@0.25,#ffffff@1";
    vp.palette_cycle = 64;       /* 0 = 按 max_iterations 归一化 */
    vp.smooth_color = 1;         /* 默认 0 */
    vp.interior_color = 0x102030;/* 0xRRGGBB */
    /* 可选的自定义视角（0.7.0 追加；全 0 即默认动画） */
    vp.center_x = -0.743643887037158704752191506114774;
    vp.center_y = 0.131825904205311970493132056385139;
    vp.start_zoom = 0.8;         /* <= 0 = 默认 0.8 */
    vp.end_zoom = 0;             /* <= 0 = 默认推进倍率；等于 start_zoom 即静态视角 */

    const mb_status status = mb_write_video(&vp, "zoom.mp4");
    if (status == MB_VIDEO_ERROR) {
        fprintf(stderr, "no usable video backend: %s\n", mb_video_last_error());
        return 3; /* 可据此把用例标记为跳过 */
    }
    if (status != MB_OK) {
        fprintf(stderr, "failed: %s\n", mb_video_last_error());
        return 1;
    }
    return 0;
}
```

要点：

- 动画曲线与 CLI 完全一致（共用 `src/ViewSequence.h`）：每帧倍率由帧数推算，最后一帧精确到达
  `end_zoom`；`easing` 默认为 `MB_EASING_SMOOTHSTEP`（三次贝塞尔缓动），设为
  `MB_EASING_LINEAR` 时使用恒定逐帧倍率的线性推进。编码器名称集合也一致
  （`mp4v|h264|avc1|h265|hevc|vp9|av1|mjpg`，见 `src/VideoCodec.h`）；视频帧间还会在 CPU direct
  路径自动启用有理缩放比帧复用（输出逐位一致，GPU/BLA 扰动帧不启用）；
- `center_x/center_y/start_zoom/end_zoom` 是 0.7.0 追加的**可选**字段：只有 `struct_size` 覆盖
  这些字段时才会被读取，旧调用者传 0.6.0 大小的结构体会自动使用默认动画；`start_zoom <= 0`
  用默认 0.8，`end_zoom <= 0` 用默认推进倍率（`start_zoom × 1.05^280`）；
- `precision` 同样是后加的可选字段（`MB_FLOAT32` 更快，但深缩放会失真）；`struct_size` 未覆盖时
  保持 `MB_FLOAT64`；
- `backend` 也是后加的可选字段（`MB_BACKEND_AUTO` 在 GPU 不可用或 FP64 过慢时回退 CPU）；
- `device` 是后加的可选字段（GPU 设备索引，`-1` = 默认；见 `mb_set_device`）；
- `easing` 是后加的可选字段（位于 `device` 之后的 `reserved3` 对齐字段之后）：只有
  `struct_size` 覆盖 `easing` 时才会被读取，旧调用者保持 `MB_EASING_SMOOTHSTEP`；非法枚举值
  返回 `MB_INVALID_ARGUMENT`；
- `palette`、`palette_stops`、`palette_cycle`、`smooth_color`、`interior_color` 是最新追加的
  可选配色字段（位于 `easing` 之后的 `reserved4` 对齐字段之后），语义与核心配色 API 相同；
  `smooth_color` 默认 0，`interior_color` 为 `0xRRGGBB`，非法值返回 `MB_INVALID_ARGUMENT`；
- `fps` 与 `duration_seconds` 必须有限且为正，且 `fps * duration >= 1` 帧；
- `MB_VIDEO_ERROR` 只表示"没有可用编码器"，与参数错误（`MB_INVALID_ARGUMENT`）区分开。

## 从其他语言调用

- **Python**：本仓库自带绑定（`bindings/python`，ctypes + numpy 零拷贝）：
  `import mandelbrot_explorer as me`，用法见该目录的 README。
- **C# P/Invoke**（节选，`mandelbrot_explorer.dll` 需在搜索路径中）：

  ```csharp
  using System;
  using System.Runtime.InteropServices;

  internal static class Native {
      [DllImport("mandelbrot_explorer", CallingConvention = CallingConvention.Cdecl)]
      internal static extern IntPtr mb_create(int width, int height, int maxIterations, int threads);

      [DllImport("mandelbrot_explorer", CallingConvention = CallingConvention.Cdecl)]
      internal static extern void mb_destroy(IntPtr ctx);

      [DllImport("mandelbrot_explorer", CallingConvention = CallingConvention.Cdecl)]
      internal static extern int mb_set_view(IntPtr ctx, double zoom, double centerX, double centerY);

      [DllImport("mandelbrot_explorer", CallingConvention = CallingConvention.Cdecl)]
      internal static extern int mb_storage_width(IntPtr ctx);

      [DllImport("mandelbrot_explorer", CallingConvention = CallingConvention.Cdecl)]
      internal static extern int mb_height(IntPtr ctx);

      [DllImport("mandelbrot_explorer", CallingConvention = CallingConvention.Cdecl)]
      internal static extern int mb_render_into(IntPtr ctx, byte[] bgr, nuint stride);
  }
  ```

- **Rust / Go / Java（Panama）等**：按头文件声明绑定即可；注意 `size_t`/指针宽度、C 调用约定，
  以及 `mb_*` 的导出符号名。

## ABI 兼容性

- 句柄（`mb_context`）不透明；导出的 `mb_*` 符号及其语义是公开约定，语义变更按破坏性变更处理；
- `mb_render_params` / `mb_video_params` 均以 `struct_size` 开头，按以下规则演进：
  - 调用者始终填写自己头文件版本的 `sizeof`；
  - 后续版本只在**结构体末尾追加字段**，库只读取 `struct_size` 覆盖到的字段，未覆盖的新字段使用
    默认值，因此旧调用者仍可工作（例如 `mb_video_params` 的视角字段与 `precision`、
    `mb_render_params.precision`）；
  - `struct_size` 至少要覆盖 0.6.0 的原始字段，否则返回 `MB_INVALID_ARGUMENT`，尽早暴露头文件
    与库不匹配；
  - `mb_render_params.reserved0` 是保留字段（置 0 即可，库不会读取），用于把 `precision` 放到
    旧结构体尾部填充之后，避免旧调用者的未初始化填充被误读；`reserved1`/`reserved2`/`reserved3`
    同理保护追加的 `backend`/`device`/配色字段（`mb_video_params` 对应 `reserved1`..`reserved4`）；
- 一次性 `mb_render_params` 也追加了 `palette`、`palette_stops`、`palette_cycle`、
  `smooth_color`、`interior_color` 可选配色字段（位于 `reserved3` 之后），语义同上下文 API；
- 未知枚举值会被拒绝（返回 `MB_INVALID_ARGUMENT`），不会触发未定义行为；
- 弃用流程：先在头文件注释与 `CHANGELOG.md` 标注，至少保留一个次版本号后再移除；
- 版本与 `SOVERSION`：0.x 期间次版本号递增可能破坏 ABI（`SOVERSION` 保持 `0`），请固定使用具体
  版本；1.0 起 `SOVERSION` 跟随主版本号，破坏性变更只随主版本发生。

## 常见陷阱

- **stride 的单位是字节**（颜色行与迭代行都是），不是像素；
- 只读取前 `mb_width()` 列，其余是填充列——但缓冲区必须容纳整个
  `mb_storage_width()`，否则内核会越界写；
- 渲染调用返回前不要从其他线程触碰输出缓冲区；
- 一个 context 不要并发调用；
- `mb_last_error()` 是线程局部的，另一个线程读不到本线程的错误；
- `mb_render_frame` 的颜色/迭代输出可以只给一个，但不能同时为 NULL；
- `mb_cancel` 后的帧是部分渲染的，不要当作有效结果使用。

## 相关文件

- `include/mandelbrot_explorer/mandelbrot_explorer.h`、`include/mandelbrot_explorer/video.h`：
  带注释的 API 参考；
- `tests/c_api_smoke.c`、`tests/video_api_smoke.c`：可运行的用法示例（ctest 会执行）；
- `bindings/python`：Python 绑定与自测；
- `README.md`：构建与 CLI 使用。
