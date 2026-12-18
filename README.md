# MandelbrotExplorer

高性能的 Mandelbrot 集合视频制作器，使用 C++20 编写，结合 SIMD、多线程与 OpenCV 库，实现视频生成。

![Static Badge](https://img.shields.io/badge/C++-20-%2300599C?logo=cplusplus)
![GitHub Release](https://img.shields.io/github/v/release/underorangetree/MandelbrotExplorer)
![PyPI](https://img.shields.io/pypi/v/mandelbrot-explorer)
![GitHub repo size](https://img.shields.io/github/repo-size/underorangetree/MandelbrotExplorer)
![License](https://img.shields.io/badge/license-MIT-blue)

~~这个仓库是个vibe coding出来的史山，请不要在这个上花费太多的时间~~

## 特性
- 🚀 运行时分派的 SIMD 加速 – 启动时按运行 CPU 自动选择标量 / AVX2 / AVX-512（x86）/ NEON（ARM）内核，每次迭代同时处理多个像素点。
- ⚡ 可选 float32 内层计算 – `--precision float32` 让每个 SIMD 向量容纳两倍像素（吞吐通常提升 1.3–2×），适合浅层缩放；默认 float64。
- 🎯 可选 double-single GPU 精度路径 – `--precision double-single`（`ds`）在 Vulkan/CUDA 上用两份 FP32 提供约 48 位坐标精度（不依赖 FP64），在消费级 GPU 上兼顾速度与中等深度精度；CPU 无 GPU 时自动回退 float64。
- 🎮 可选 Vulkan/CUDA GPU 后端 – `--backend gpu|vulkan|cuda|auto` 用计算着色器/内核渲染，CPU 内核作为回退；Vulkan/CUDA 均支持 direct（float32/float64/double-single）帧与 GPU BLA/SA，CLI 默认自动选择（FP64 较快的 GPU 在 4K/8K 大帧上使用 GPU，慢 FP64 消费卡保持 CPU BLA；`--gpu-bla` 可强制 GPU，`MB_GPU_BLA=auto|on|off` 可覆盖）；支持 `--device` 多 GPU 选择与显存受限时的行带分块；消费级显卡的 FP64 很慢时会自动警告/回退。
- 🔬 可选高精度深缩放 – 超过 `double` 坐标分辨率时，用 Boost.Multiprecision `mpfr_float` 计算参考轨道，再以 `double` 偏移量做扰动迭代；长迭代视角自动使用 BLA 跳块和多项式级数近似（SA），x86 用 AVX2、ARM 用 NEON、AVX-512 可显式启用，SA 自动选择 4–8 项系数与最大有效 skip（`-DMANDELBROT_EXPLORER_WITH_HP=ON`；见 [docs/high-precision.md](docs/high-precision.md)）。
- 🧵 多线程渲染 – 线程池配合按行的原子任务窃取，动态均衡各行的负载。
- 🎨 彩色可视化 – 内置 `blackbody|grayscale|classic` 调色板与自定义渐变调色板（`#RRGGBB` 均匀色标或 `#RRGGBB@position` 显式位置），支持默认关闭的平滑迭代着色（分段线性查表近似，无逐像素 log 套 log）与独立内部色；CLI、预览、统一配置与 C ABI/Python 同步。
- 🖥️ 可选实时预览窗口 – `-DMANDELBROT_EXPLORER_WITH_GUI=ON` 构建 `MandelbrotExplorer`（GLFW + Dear ImGui/OpenGL3）：CPU 渐进细化、动画播放/暂停/跳转、GPU 实时平移/缩放、侧边栏配色/参数即时调整与单帧/视频导出；默认关闭，不影响核心/C ABI/wheel（使用见 [docs/gui.md](docs/gui.md)，架构见 [docs/preview.md](docs/preview.md)）。
- 🌐 浏览器内 WASM 静态页面 – `web/` 纯静态站点用 Emscripten 运行裁剪后的核心，支持交互平移/缩放、配色/自定义色标/平滑着色、预设、动画播放，并可把 PNG/JPEG/WebP 图片或 WebM 视频保存到本地；可选 WebGPU/WebGL2 double-single（约 48 位坐标精度）GPU 渲染，深层缩放自动切换 MPFR/HP 高精度 WASM，失败自动回退 WASM CPU；无需后端，支持 GitHub Pages（见 [docs/web.md](docs/web.md)）。
- 🎥 视频导出 – 生成 MP4 视频，支持平滑缩放动画。

## 下载与安装

### 预编译发布包

从 [GitHub Releases](https://github.com/underorangetree/MandelbrotExplorer/releases/latest) 下载
`0.8.0` 的三平台应用包（每个包内含 `RUNNING.txt`、`README.md`、`CHANGELOG.md` 与
`THIRD_PARTY_NOTICES.txt`）：

| 平台 | 文件 | GPU 支持 |
| --- | --- | --- |
| Windows x64 | `MandelbrotExplorer-0.8.0-windows-x64.zip` / `.tar.gz` / `-setup.exe` | Vulkan，随包 `vulkan-1.dll` 与 OpenCV/VC++ 运行库；CUDA 未包含 |
| Linux x86_64 | `MandelbrotExplorer-0.8.0-linux-x86_64.tar.gz` | Vulkan，随包 loader 与 OpenCV/FFmpeg 运行库 |
| macOS 15+ arm64 | `MandelbrotExplorer-0.8.0-macos-arm64.zip` / `.tar.gz` | Vulkan via MoltenVK；需 `brew install opencv vulkan-loader molten-vk` |

发布包中的 CLI 默认 `--backend auto`，有可用 GPU 时自动尝试 CUDA/Vulkan，否则回退 CPU。
消费级 GPU 的 FP64 吞吐通常远低于 FP32，默认 `float64` 时 `auto` 可能选择 CPU；需要 GPU
渲染时加 `--precision float32`（仅适合浅层缩放）。Windows/Linux 包自带运行库，macOS 包使用
Homebrew 的 OpenCV 与 MoltenVK；Linux 包的 glibc 符号下限记录在包内 `glibc_requirement.txt`。
`0.8.0` 发布包包含高精度深缩放（MPFR/GMP、BLA/SA 与多参考）、可选 GUI 实时预览窗口与
Windows NSIS 安装器；`0.7.0` 旧发布资产早于这些集成。解压后 CLI 为
`bin/MandelbrotExplorerCLI`（Windows 为 `bin\MandelbrotExplorerCLI.exe`）；可选 GUI 实时预览
窗口为 `bin/MandelbrotExplorer`（Windows 为 `bin\MandelbrotExplorer.exe`）。

Windows 发布包与 CI 还会附带 NSIS 安装器
`MandelbrotExplorer-0.8.0-windows-x64-setup.exe`：
默认按用户安装到 `%LOCALAPPDATA%\Programs\MandelbrotExplorer`，无需管理员权限，创建开始
菜单及可选桌面快捷方式、可选 C ABI 开发文件，并在“应用和功能”中注册卸载程序；支持
`/S` 静默安装/卸载。当前未签名，下载后首次运行可能出现 SmartScreen“未知发布者”提示。

### Python

```bash
pip install mandelbrot-explorer==0.8.0
```

PyPI 提供 Linux x86_64、Windows x64 与 macOS 15+ arm64 wheel；Linux/Windows wheel 自带 Vulkan
后端（Linux 由 auditwheel 打包 loader，Windows 随包 `vulkan-1.dll`），macOS wheel 为 CPU-only。
其他平台请从源码构建。视频导出需要另外构建 `mandelbrot_explorer_video` 库，见
[`bindings/python/README.md`](bindings/python/README.md)。

## 环境要求

### 从源码构建

- 支持 C++20 的编译器
- CMake 3.23 或更高版本
- OpenCV 4.x（需包含开发文件）
- （可选）vcpkg，用于在 Windows 上获取 OpenCV
- （可选，仅预览窗口）GLFW、glad/OpenGL 与带 GLFW/OpenGL3 绑定的 Dear ImGui

使用预编译发布包或 PyPI wheel 时不需要编译环境。

## 编译

### 使用 CMake Presets（推荐）
Windows（MSVC + vcpkg）：先让 `VCPKG_ROOT` 指向 vcpkg，再在仓库根目录执行：

所有构建目录统一位于 `build/` 下，目录名按 **`平台-构建方式-携带模块`** 组织，例如：
`build/windows-msvc-vs2026-base`、`build/windows-msvc-vs2026-gui`、
`build/linux-gcc-hp`、`build/macos-brew-gpu-hp-gui`。模块名包括 `base`（默认 CLI+视频）、
`gui`、`gpu`（Vulkan）、`cuda`、`hp`，无视频构建可加 `novideo`。

```bash
cmake --preset windows-msvc-vs2026-base        # 或 windows-msvc-vs2022-base
cmake --build --preset windows-msvc-vs2026-base-release
```
`windows-msvc-ninja-base` 用法相同，但它硬编码了 `cl`，需要在 **Visual Studio 开发者命令行**（已运行 `vcvars64.bat`）里执行；`windows-msvc-vs2022-base`/`windows-msvc-vs2026-base`（VS 生成器）不需要。

`CMakeUserPresets.json`（已被 gitignore）可以定义一个带 `VCPKG_ROOT` 的本地 `default` preset。

Linux 使用系统 OpenCV（无需 vcpkg）：

```bash
sudo apt install libopencv-dev
cmake --preset linux-gcc-base
cmake --build --preset linux-gcc-base-release
```

macOS 使用 Homebrew（Apple Silicon 与 Intel 均适用）：

```bash
brew install opencv ninja cmake
cmake --preset macos-brew-base
cmake --build --preset macos-brew-base-release
```

Windows 上用 MSYS2 / MinGW（在对应的 MSYS2 shell 里执行）：

```bash
# UCRT64 示例；包名前缀按环境替换（MINGW64: mingw-w64-x86_64-，CLANG64: mingw-w64-clang-x86_64-）
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake \
                   mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-opencv
cmake --preset windows-mingw-gcc-base          # CLANG64 用 windows-mingw-clang-base
cmake --build --preset windows-mingw-gcc-base-release
```
需要 GCC 13+ 或 Clang 17+（`<format>`）。

### 手动配置
`build/` 下每个子目录对应一个完整的 `平台-构建方式-携带模块` 构建；不要把构建目录放到仓库根目录。
例如：

```bash
cmake -S . -B build/linux-gcc-base -DCMAKE_BUILD_TYPE=Release
cmake --build build/linux-gcc-base
```
Linux 上可先 `sudo apt install libopencv-dev`；Windows 上手动使用 vcpkg 时加上
`-DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake`。

### 启用 GPU 后端（可选）

GPU 后端默认关闭，核心库仍然不依赖 Vulkan/CUDA/OpenCV。可以单独或同时启用：

```bash
# Vulkan（跨厂商）
cmake --preset windows-msvc-vs2026-gpu
cmake --build --preset windows-msvc-vs2026-gpu-release

# CUDA（NVIDIA，需要 CUDA Toolkit 提供 nvcc）
cmake --preset windows-msvc-vs2026-cuda
cmake --build --preset windows-msvc-vs2026-cuda-release
```

Vulkan 需要 Vulkan 1.2 驱动、头文件和 loader（vcpkg：`vcpkg install vulkan-headers vulkan-loader`）；
Linux 另需 `libvulkan-dev`，macOS 需 MoltenVK。着色器的 SPIR-V 已生成并提交在
`src/VulkanShaderData.h`，普通构建不需要 shader 编译器；修改 `shaders/*.comp` 后可用
`vulkan_shaders` target 重新生成（需要 `glslang[tools]`，或手动运行 `shaders/embed_spirv.py`）。

CUDA 后端在构建期用 nvcc 将内核编译为 PTX 并嵌入二进制，运行期通过
`nvcuda.dll`/`libcuda.so.1` 动态加载 CUDA Driver API，因此**不需要 cudart 运行库**，只需要 NVIDIA
驱动。PTX 默认目标为 `compute_75`，可用 `-DMANDELBROT_CUDA_PTX_ARCH=compute_XX` 覆盖。

### 启用高精度中心与参考轨道（可选）

超过 `double` 坐标分辨率的深缩放需要高精度参考轨道。该功能默认关闭；启用后 CLI 使用
**Boost.Multiprecision 的 `mpfr_float` 后端**（MPFR/GMP），核心库和 C ABI 仍然不链接 MPFR：

```bash
# Windows（vcpkg）
vcpkg install boost-multiprecision:x64-windows mpfr:x64-windows
cmake --preset windows-msvc-vs2026-hp
cmake --build --preset windows-msvc-vs2026-hp-release

# Linux
sudo apt install libboost-dev libmpfr-dev libgmp-dev
cmake --preset linux-gcc-hp
cmake --build --preset linux-gcc-hp-release

# macOS
brew install boost mpfr gmp
cmake --preset macos-brew-hp
cmake --build --preset macos-brew-hp-release
```

启用后 `--center` 的十进制字符串会保留完整有效数字，启动时按最深视角计算一条参考轨道；
`float64` 坐标间距低于 4 ULP 的帧改用 CPU 扰动渲染。参考轨道长度等于 `--maxiter`，当前动画
中心固定，因此整段视频只需计算一次。`maxiter >= 256` 且参考轨道未提前逃逸时，深缩放会
自动启用 BLA 跳块（x86 用 AVX2，ARM 用 NEON；AVX-512 用
`MB_PERTURBATION_KERNEL=bla-avx512` 显式启用）。可用
`MB_PERTURBATION_KERNEL=bla|bla-scalar|bla-avx2|bla-avx512|bla-neon|avx2|scalar` 覆盖。
深缩放启用 BLA 后默认自动启用多项式级数近似（SA）：按当前视角的 `c_max = 3/zoom`
自动重建/复用近似，在 4–8 项系数中选择满足误差 `epsilon`（默认 `1e-8`）的最大有效
skip，并对同一 skip 选择最少项数。`MB_SERIES_APPROX=0`（或 `off`/`false`）关闭 SA，
`MB_SERIES_APPROX_EPS` 调整 `epsilon`，`MB_SERIES_APPROX_TERMS` 固定项数。
标量、AVX2、AVX-512、NEON BLA 内核以及 Vulkan/CUDA GPU BLA 均已接入 SA（AVX2/
AVX-512/NEON 分别用 4/8/2 路 double 同时执行 Horner 求值和后续 BLA 步进）。
GPU BLA/SA 默认自动选择：`--gpu-bla` 强制 GPU，`MB_GPU_BLA=auto|on|off` 覆盖自动/强制/
关闭；自动模式要求后端 FP64/FP32 吞吐比 >= 1/4 且帧达到 4K/8K，因此 FP64 很慢的
消费级显卡仍走 CPU BLA。
C ABI/Python 的高精度字符串中心 API 尚未提供。设计、限制和测试见
[docs/high-precision.md](docs/high-precision.md)。
启用 HP 后还会构建 `strategy_benchmark`，用于比较 float64、float32、扰动与 BLA/SA 路径的
准确性和性能；设置 `MB_BACKEND=cpu|gpu|vulkan|cuda|auto` 会额外输出 GPU direct
float64/float32/double-single 与 GPU 扰动行。

### 启用预览窗口（可选）

预览窗口 `MandelbrotExplorer` 使用 GLFW、Dear ImGui（OpenGL3 后端）和 glad/OpenGL，
默认关闭；核心库、C ABI、Python wheel 与 headless 构建不依赖这些库：

```bash
# Windows（vcpkg）
vcpkg install "imgui[glfw-binding,opengl3-binding]:x64-windows" glfw3 glad
cmake --preset windows-msvc-vs2026-gui
cmake --build --preset windows-msvc-vs2026-gui-release --target MandelbrotExplorer

# Linux/macOS：需提供 glfw3、glad 和带 imgui_impl_glfw.h / imgui_impl_opengl3.h 的 imgui 包
cmake --preset linux-gcc-gui
cmake --build --preset linux-gcc-gui-release --target MandelbrotExplorer
```

运行 `MandelbrotExplorer`；无窗口冒烟测试：`MandelbrotExplorer --selftest`
（ctest 名 `preview` / `preview_selftest`）。

![MandelbrotExplorer 预览窗口](docs/images/preview-window.png)

![缩放动画示例](docs/images/preview-zoom.gif)

常用操作：

- 鼠标左键拖动平移；滚轮以光标为中心缩放；双击或 `R` 重置视角。
- `Space` 播放/暂停动画；左右方向键轻按逐帧、长按按动画 FPS 连续播放，松开后细化。
- 侧边栏即时调整后端、精度、调色板/自定义色标、平滑着色、内部色、内核、最大迭代次数、线程、
  多参考 rebasing、强制 GPU BLA、动画参数与导出分辨率；`H` 显示/隐藏侧边栏，拖动侧边栏右边缘
  调整宽度（仅拖动，不改变画面渲染分辨率）。
- `F11` 切换无边框窗口式全屏；界面支持自动/English/中文切换与 CJK 字体回退。
- 平移/拖拽按子像素累积并可复用旧帧条带（`pan reuse` / `cached frame`），缩放期间用显示变换
  复用旧帧直到新帧到达；播放/拖动慢渲染也不会冻结在旧帧。
- 支持内置预设/书签、统一 TOML 配置导出/导入、PNG/BMP 单帧导出与带进度/取消的 MP4 等视频导出。
- 退出时自动保存视图、渲染/动画/导出设置、侧边栏宽度/开关/语言与书签；预览默认
  `double-single` 与渐进细化。

完整界面区域说明、快捷键、配色/配置/导出流程、状态字符串与常见问题见
[docs/gui.md](docs/gui.md)；渐进渲染状态机、增量平移/缩放、精度回退策略与手动验收记录见
[docs/preview.md](docs/preview.md)；精度/深度限制见 [docs/precision.md](docs/precision.md)。

### 浏览器内 WASM 静态页面（`web/`）

`web/` 提供纯静态、无后端的浏览器交互页面：Emscripten 把裁剪后的核心编译为 WASM，每个
Web Worker 持有单线程实例并按瓦片渲染；支持拖动/单指平移、滚轮/双指捏合缩放、调色板/自定义
色标/平滑着色/内部色、预设、动画播放，以及**把图片（PNG/JPEG/WebP）和视频（WebM）保存到
本地**、复制图片到剪贴板、移动端 Web Share 文件分享和导出分辨率预设。视频优先用 WebCodecs
+ vendored `webm-muxer` 逐帧编码 VP9/VP8，不支持时回退 `MediaRecorder`。当前视角保持高精度
十进制中心并同步到 URL hash（可分享/复制链接、支持前进后退）；页面带 manifest 与 Service
Worker，支持安装到主屏幕和离线打开。精度可选 `float64`/`float32`（WASM CPU）或
`double-single`（WebGPU 计算着色器 / WebGL2 片元着色器模拟约 48 位坐标精度），可显式选择
后端；GPU 不可用或失败时自动回退 WASM CPU。深层缩放（坐标间距低于阈值）会自动切换到
MPFR/HP WASM Worker 池（参考轨道 + BLA/SA 标量扰动，按 64px 瓦片按 CPU 核心数并行），
模块缺失或失败时回退直接渲染并提示。

![Web 静态页面](docs/images/web-static.png)

```bash
# 需要已激活的 Emscripten SDK
bash tools/build_web.sh              # Windows: .\tools\build_web.ps1
node web/tests/wasm_test.mjs build/wasm-emscripten-web/mandelbrot_core.js
node web/tests/palette_test.mjs
python3 -m http.server 8000 --directory web/dist
```

输出在 `web/dist/`，可直接部署到 GitHub Pages/Cloudflare Pages；`.github/workflows/web.yml`
会在 `main` 分支构建、测试并发布 Pages。`build_web.sh` 会下载并交叉编译 GMP/MPFR 以构建
`mandelbrot_hp.wasm`（`MANDELBROT_WEB_HP=0` 可跳过；Windows `build_web.ps1` 只构建核心，
页面自动回退直接渲染）。WASM 版不含原生 CUDA/Vulkan 或 OpenCV 视频编码；完整构建、浏览器
支持与限制见 [docs/web.md](docs/web.md)。

## 从源码安装

构建完成后可安装 CLI、共享库、头文件与 CMake 包：

```bash
cmake --install build/windows-msvc-vs2026-base --config Release     # 或 --prefix <dir>
cmake --install build/linux-gcc-base                                # Linux/macOS 预设同理
```

安装内容：`bin/`（CLI 应用与两个共享库）、`include/mandelbrot_explorer/`（头文件）、
`lib/cmake/MandelbrotExplorer/`（`find_package` 包配置，见 [docs/c-api.md](docs/c-api.md)）。
Windows 上用 vcpkg 预设构建时，OpenCV 运行库（含其第三方依赖）会一并安装到 `bin/`，可直接
分发；Linux/macOS 需要系统安装 OpenCV。

也可以直接在构建目录里打包整个安装树：`cpack -C Release`（Windows 生成 ZIP，其他平台生成 TGZ）。

Windows 可选 NSIS 安装器（需要安装 NSIS 3，使 `makensis.exe` 在 `PATH` 或默认安装目录；CI 使用
`choco install nsis -y`）：先把带运行时 DLL 与文档的完整安装树暂存到某目录，再执行：

```powershell
powershell -ExecutionPolicy Bypass -File tools/build_windows_installer.ps1 `
  -StageDir dist/stage/MandelbrotExplorer-0.8.0-windows-x64 `
  -OutputFile dist/MandelbrotExplorer-0.8.0-windows-x64-setup.exe `
  -Version 0.8.0
powershell -ExecutionPolicy Bypass -File tools/smoke_test_windows_installer.ps1 `
  -Installer dist/MandelbrotExplorer-0.8.0-windows-x64-setup.exe
```

安装器脚本在 `packaging/windows/installer.nsi`。

## 运行

```bash
./build/<平台-构建方式-模块>/MandelbrotExplorerCLI
# 例如 Windows: build\windows-msvc-vs2026-base\Release\MandelbrotExplorerCLI.exe
```

可选 GUI 预览窗口的可执行文件名为 `MandelbrotExplorer`（Windows 为 `MandelbrotExplorer.exe`）。

默认行为：
- 渲染分辨率 1920×1080、时长 10 秒、60 FPS 的缩放动画。
- 保存为当前目录下的 `mandelbrot.mp4`。
- 默认 `--backend auto`：优先 CUDA/Vulkan，无可用 GPU 或 FP64 过慢时回退 CPU。
- 打印所选 SIMD 内核、线程数，以及渲染进度与性能统计。

### 命令行参数
```
-h, --help            显示帮助并退出
-v, --version         显示版本并退出
-o, --output <file>   输出文件名（默认 mandelbrot.mp4）
--config <file>       先加载统一配置文件（之后的命令行选项覆盖文件内容）
--export-config <file>
                      将解析后的统一配置写入文件并退出（不渲染）
--frame-times <file>  写出每帧渲染耗时 CSV（frame,zoom,render_ms）
-s, --size <WxH>      视频尺寸 WxH（默认 1920x1080）
--width <value>       视频宽度（默认 1920）
--height <value>      视频高度（默认 1080）
--maxiter <value>     单点最大迭代次数（默认 2000）
--fps <value>         帧率（默认 60）
--duration <value>    时长，单位秒（默认 10）
--threads <value>     渲染线程数，0 = 自动（默认 0）
--kernel <name>       强制使用指定内核：auto|scalar|avx2|avx512|neon（默认 auto）
--precision <name>    算术精度：float64|float32|double-single（ds）（默认 float64；float32 更快，仅适合浅层；double-single 为 GPU float-float 直接路径，CPU 自动回退 float64）
--backend <name>      渲染后端：cpu|gpu|vulkan|cuda|auto（默认 auto；优先 CUDA 再 Vulkan，无可用 GPU 或 FP64 过慢时回退 CPU）
--device <index>      GPU 设备索引（默认 -1 = MB_GPU_DEVICE/MB_CUDA_DEVICE 或自动选择）
--codec <name>        输出编码器：mp4v|h264|h265|vp9|av1|mjpg（默认 mp4v）
--quality <value>     编码质量 0-100（默认 -1，即编码器默认值）
--center <X,Y>        动画/视角中心（默认 -0.743644,0.131826，海马谷深焦点）；
                      十进制字符串保留完整有效数字（HP 构建的深缩放需要）
--start-zoom <value>  起始缩放（默认 0.8）
--end-zoom <value>    结束缩放（默认 = 起始缩放 × 1.05^280；与起始相等即静态视角）
--easing <name>       动画缓动：smoothstep|linear（默认 smoothstep；linear 为恒定逐帧倍率）
--perturbation-threshold <ulps>
                      高精度轨道可用时，坐标间距低于该值时切换到扰动（默认 4）
--force-direct        禁用高精度/扰动，强制 direct（仅计时/调试）
--gpu-bla             强制 GPU BLA/SA（默认 auto：FP64 较快的 GPU 且 4K/8K 大帧时自动选择，否则 CPU）
--palette <name>      调色板：blackbody|grayscale|classic|custom（默认 blackbody）
--palette-stops <list>
                      自定义色标：#RRGGBB,...（均匀）或 #RRGGBB@pos,...（显式位置，2–16 个）
--palette-cycle <n>   自定义调色板循环周期（0 = 按 max_iterations 归一化，>0 = 每 n 次迭代循环）
--smooth-color        启用平滑迭代着色（默认关闭，使用分段线性查表）
--interior-color <hex>
                      内部色 #RRGGBB（默认 #000000）
```

示例：
```bash
MandelbrotExplorerCLI -s 1280x720 --maxiter 1000 --fps 30 --duration 5 -o zoom.mp4
```

逐帧耗时与折线图：
```bash
MandelbrotExplorerCLI -s 1920x1080 --maxiter 2000 --fps 60 --duration 10 \
  --start-zoom 0.5 --end-zoom 1e20 --center 0,1 \
  -o deep.mp4 --frame-times deep_times.csv
python tools/frame_time_chart.py deep_times.csv deep_times.svg
```
CSV 记录的是每帧 `generate_into` 的渲染耗时，不包括视频编码/写盘时间；
折线图脚本只依赖 Python 标准库，输出 SVG。可以用 `--mark-zoom <zoom> --mark-label <text>`
在第一个达到该 zoom 的帧处画竖线（例如标记 BLA 起点）。

对比纯 direct、BLA 与 SA+BLA：分别用 `--force-direct`、`MB_SERIES_APPROX=0` 和默认
（自动 SA）生成三个 CSV，再画在同一张图：
```bash
MandelbrotExplorerCLI ... --force-direct --frame-times direct.csv -o direct.mp4
MB_SERIES_APPROX=0 MandelbrotExplorerCLI ... --frame-times bla.csv -o bla.mp4
MandelbrotExplorerCLI ... --frame-times sa.csv -o sa.mp4
python tools/compare_frame_times.py --direct direct.csv --auto bla.csv --sa sa.csv \
  --bla-zoom 2.3456e12 --csv compare.csv --svg compare.svg
```
比较图使用对数纵轴，蓝色为纯 direct，橙色为 BLA，绿色为 SA+BLA；`--bla-zoom` 之后的帧
才计入 BLA/SA。不给 `--sa` 时仍是两路 direct/BLA 对比图（`--sa-zoom` 默认同 `--bla-zoom`）。

多个 `maxiter` 的汇总对比：
```bash
python tools/maxiter_summary.py \
  --series 2000=m2000_compare.csv \
  --series 4000=m4000_compare.csv \
  --series 8000=m8000_compare.csv \
  --csv maxiter_summary.csv --svg maxiter_summary.svg
```
左图比较平均渲染耗时，右图比较 mean/median 加速比；输入是对比工具生成的
`frame,zoom,direct_ms,bla_ms` CSV。

参数会被校验：宽/高 `[1, 32768]`、`--maxiter` `[1, 1000000]`、`--fps` `[0.001, 1000]`、
`--duration` `[0.001, 86400]`、`--threads` `[0, 1024]`、`--quality` `[0, 100]`、`--device` `[-1, 255]`、`--center` 坐标
`[-10, 10]`、`--start-zoom`/`--end-zoom` `[1e-12, 1e300]`（高精度中心字符串需提供足够位数）、`--perturbation-threshold`
`[1, 1e9]`，`--easing` 限 `smoothstep|linear`，`--codec` 限
`mp4v|h264|h265|vp9|av1|mjpg`，`--precision` 限 `float64|float32|double-single|ds`，
`--palette` 限 `blackbody|grayscale|classic|custom`，`--palette-cycle` `[0, 1000000]`，
`--palette-stops` 限 2–16 个色标且显式位置在 `[0,1]` 内严格递增，`--backend` 限
`cpu|gpu|vulkan|cuda|auto`，且 `FPS × 时长 ≥ 1` 帧；非法输入会打印错误并退出。
编码器是否可用取决于 OpenCV 的构建（FFmpeg 后端）；打不开时会报错退出，
`--quality` 不被某编码器支持时打印警告并继续。

进程退出码（`ExitStatus`）：

| 码 | 含义 |
| --- | --- |
| 0 | 成功 |
| 1 | 内部错误（正常使用不应出现） |
| 2 | 参数非法 |
| 3 | 无法打开视频编码器（无可用后端；ctest 以此为跳过标志） |
| 4 | 内存分配失败 |
| 5 | OpenCV 或运行期错误 |
| 6 | 请求了 GPU 后端但对应 Vulkan/CUDA 不可用或不支持所需精度 |

缩放动画默认围绕海马谷深焦点做指数缩放，缓动默认为三次贝塞尔（等价于 smoothstep）；
`--easing linear` 使用恒定逐帧倍率的线性推进（每帧缩放按等比递增/递减）。每帧倍率由帧数推算，
因此最后一帧精确到达 `--end-zoom`；`--start-zoom` 与 `--end-zoom` 相等即静态视角，
`--end-zoom` 小于起始值则是缩小动画。曲线与默认值定义在 `src/ViewSequence.h`。

### 帧间复用（CPU direct）

相邻帧中心、分辨率、配色和精度一致时，若缩放比 `zoom_new / zoom_old = p/q`（约分后的正整数），
新帧中相对中心的像素偏移是 `p` 的整数倍时，会对应上一帧的整数像素偏移
`old_offset = new_offset × q / p`。实现会先把这些候选坐标与上一帧坐标逐位比较，只复用完全相同
的像素；其余像素仍按原内核计算，因此输出与完整渲染逐位一致。

- 理论可复用比例约为 `1 / max(p, q)²`：`2x` / `1/2` 约 25%，`1.5x` / `2/3` / `3x` 约 11.1%，
  `4x` / `1/4` 约 6.25%，`5x` 约 4%，`8x` 约 1.56%。浮点坐标舍入可能让部分候选坐标不相等，
  实际比例以逐位验证结果为准（较低时自动跳过）。
- 默认最低可复用像素占比为 **3%**（按实际逐位验证后的像素数计算）：CPU direct 基准的盈亏平衡约
  在 2–4%（有实际迭代工作量时）：`4x`（6.25%）、`5x`（4%）以及浅层 `1.5x`/`3x` 的部分匹配
  （约 4–5%）通常有收益，`6x`（2.78%）接近持平，`8x`（1.56%）在轻量帧上略慢，因此默认关闭
  更低比例；可用 `MB_FRAME_REUSE_THRESHOLD=<0..1>` 调整，`MB_FRAME_REUSE=off` 关闭整个特性。
- CLI、预览视频导出与 C ABI `mb_write_video` 会在相邻帧间使用双缓冲/环形缓冲并自动调用
  `Mandelbrot::generate_frame_reusing()`；CLI 首次命中时会输出
  `Frame reuse: <ratio>x zoom ratio (...)`。静态视角（`1x`）直接复制整帧。
- 典型有理倍率动画可配合 `--easing linear` 设置起止缩放和帧数，例如 5 帧 `--start-zoom 1
  --end-zoom 16` 为每帧 2x，`--end-zoom 81` 为 3x，`--end-zoom 5.0625` 为 1.5x。
- 当前复用只覆盖 **CPU direct** 路径：`--backend cpu`、C ABI/Python 默认的 CPU 后端，以及 GPU
  不可用/失败后的 CPU 回退；GPU 后端激活时、高精度扰动/BLA 路径和 `double-single` 的 GPU 路径
  仍按原方式完整渲染。

### 配色系统

- 内置调色板 `blackbody`（默认）、`grayscale`、`classic` 保持原有整数查表颜色不变。
- `custom` 自定义调色板使用 2–16 个色标，支持两种写法（同一调色板不可混用）：
  - `#RRGGBB,...`：按出现顺序在 `[0, 1]` 上均匀分布；
  - `#RRGGBB@position,...`：显式归一化位置（`0 ≤ position ≤ 1` 且严格递增）。
  - 相邻色标之间按 RGB 通道线性插值；第一个色标之前/最后一个之后分别保持首尾颜色。
  - `--palette-cycle 0`（默认）把渐变按 `max_iterations` 归一化；`>0` 时每 n 次迭代循环一次
    （相位 `t = frac(iter / n)`）。
- `--smooth-color` 启用连续迭代着色，默认关闭；开启后使用分段线性修正表
  `f(|z|^2) ≈ 1 - log2(log2|z|)`（`|z|^2 ∈ [4, 256]`，512 段）在相邻颜色表项间插值，
  不在像素循环中计算 `log`/`log(log)`。CPU/GPU 共用同一张表（GPU 将其追加在颜色表缓冲区末尾）。
- `--interior-color #RRGGBB` 设置达到 `max_iterations` 的像素颜色（默认黑色）；
  平滑与自定义调色板在标量、AVX2、AVX-512、NEON、扰动/BLA、Vulkan 与 CUDA 路径上一致。
- 预览侧边栏的 Render 区域提供 Palette（含自定义色标增删/取色/位置）、Smooth coloring 与
  Interior color 控件；这些设置随 `preview.toml` 与统一配置保存/导入。
- C ABI 提供 `mb_set_palette`、`mb_set_palette_stops`、`mb_set_palette_cycle`、
  `mb_set_smooth_color`、`mb_set_interior_color` 及对应查询函数，并在 `mb_render_params` /
  `mb_video_params` 末尾追加同名可选字段；Python 提供对应属性/方法与关键字参数。

### 统一配置文件（GUI/CLI）

GUI 与 CLI 共用同一套 **TOML** 配置文件（`version = 1`；通过 vendored `toml++` 解析，独立于
核心库/C ABI 的 `mandelbrot_explorer_config` 静态库），用于保存和复现一次渲染/视频导出：

- CLI：`--config <file>` 导入配置后渲染；命令行中显式传入的其他参数会覆盖配置文件（与
  `--config` 出现位置无关）。`--export-config <file>` 将解析后的完整配置写出并退出，便于把
  一组命令行参数保存为可复用配置：
  ```bash
  MandelbrotExplorerCLI -s 1920x1080 --maxiter 3000 --fps 60 --duration 10 \
    --start-zoom 0.8 --end-zoom 100000 --easing linear --export-config deep.toml
  MandelbrotExplorerCLI --config deep.toml -o deep.mp4
  ```
- GUI：左侧 **Config file / 配置文件** 区域填写路径后点击 **Export config / 导出配置** 或
  **Import config / 导入配置**；导入会应用渲染、配色、动画与视频导出参数，并保留当前侧边栏、
  语言、书签与单帧图片输出路径。`MandelbrotExplorer --config deep.toml` 可在启动时直接导入配置。
- TOML 使用节组织：`[render]`、`[animation]`、`[color]`、`[export]`（以及预览配置的
  `[preview]` 与 `[[bookmarks]]`）；`[color]` 包含 `palette`、`smooth`、`interior_color`、
  `cycle` 与 `stops = [{ color = "#RRGGBB", position = 0.25 }, ...]`（写入时统一展开为显式
  位置）。CLI 还保存 `force_direct` 与 `frame_times_file`，GUI 会忽略这两个 CLI 专用项。
- 预览自动保存使用 `preview.toml`（同一 schema 的超集）；CLI 的 `--config` 也可直接读取它并
  使用 `[export]` 中的分辨率/输出/编码器设置。测试版不读取旧 `preview.ini`，到 1.0 再考虑兼容。

### GPU 后端

> 完整架构、Vulkan/CUDA 精度路径、显存分块、诊断和限制见 [docs/gpu.md](docs/gpu.md)；
> 精度/深度速查见 [docs/precision.md](docs/precision.md)，深层 HP 扰动/BLA/SA 见
> [docs/high-precision.md](docs/high-precision.md)。

```bash
MandelbrotExplorerCLI --backend gpu --precision float32 -s 1920x1080 --fps 30 --duration 5 -o gpu.mp4
MandelbrotExplorerCLI --backend cuda --precision float32 -o cuda.mp4
MandelbrotExplorerCLI --backend vulkan --precision float32 -o vulkan.mp4
```

- `--backend gpu`：优先 CUDA（NVIDIA），不可用时尝试 Vulkan；两者都不可用时报错退出。
- `--backend cuda` / `--backend vulkan`：只使用指定后端，不自动切换。
- `--backend auto`：与 `gpu` 相同的选择顺序，但不可用或 FP64 过慢时自动回退 CPU。
- CLI 默认使用 `auto`，会尝试 GPU；C ABI/Python 的默认仍是 `cpu`（库调用保持确定性）。
- `--device <index>` 选择 GPU 设备（0 起）；默认 `-1` 时先看 `MB_GPU_DEVICE`/`MB_CUDA_DEVICE`，
  再按“独显优先”自动选择。
- 显存受限时后端会自动把帧拆成若干行带（tile）渲染，避免整帧分配失败；带高由设备显存预算决定，
  普通分辨率通常仍是一次整帧提交。
- float64 会先实测 GPU 的 FP64/FP32 吞吐比，低于 1/8 时 `auto` 走 CPU；显式
  `gpu`/`cuda`/`vulkan` 会打印比例和警告但仍继续。
- `--precision double-single`（`ds`）用两条 FP32（约 48 位）在 Vulkan/CUDA 上直接渲染
  坐标，不要求 GPU FP64；CPU 路径自动按 float64 渲染并打印提示。RTX 5060 Laptop
  （CUDA）1080p `maxiter=1000` `1e6` 基准：GPU float32 4.50 ms、GPU double-single
  20.98 ms、CPU float64 52.00 ms、GPU float64 121.94 ms；相对 MPFR 的 exact 比例：
  double-single 99.68%、float32 53.03%、float64 99.93%。
- `MB_CUDA_DEVICE=<index>` 选择 CUDA 设备；`MB_GPU_DEVICE=<index>` 选择 Vulkan 物理设备
  （序号见 `vulkaninfo --summary`）；`--device` 优先于这两个环境变量。
- GPU 扰动路径（BLA/SA）默认 `auto`：仅当后端 FP64/FP32 吞吐比 >= 1/4 且帧达到 4K
  （比例 >= 1/2）或 8K 时选用 GPU，否则走 CPU BLA；`--gpu-bla` 强制 GPU，
  `MB_GPU_BLA=auto|on|off` 覆盖自动/强制/关闭。Vulkan/CUDA 的 BLA shader/kernel 均支持 SA。
- `MB_CUDA_PROFILE=1` / `MB_VULKAN_PROFILE=1` 打印每帧的上传、提交与回读耗时。
- `MB_GPU_ALLOW_SOFTWARE=1` 允许使用 Mesa lavapipe 等 CPU 软件 Vulkan（主要用于 CI/测试）。
- `MB_GPU_TILE_ROWS=<n>` 强制行带高度（调试/测试用）；默认按设备显存预算自动决定。
- C ABI（`mb_set_backend` / `mb_render_params.backend` / `mb_video_params.backend`）与 Python
  绑定同样支持这些后端；C ABI 还提供 `mb_get_backend`、`mb_set_device`/`mb_get_device`（以及
  `mb_render_params.device`/`mb_video_params.device` 追加字段）、`mb_device_name`、`mb_supports_fp64`
  和 `mb_fp64_ratio`。
- GPU 渲染失败（device lost、驱动错误等）时，该后端会被禁用并自动回退 CPU，CLI 只警告一次；
  C ABI 可用 `mb_backend_failed`/`mb_backend_error` 查询，Python 对应 `backend_failed`/
  `backend_error`。重新调用 `mb_set_backend`/`set_backend` 才会重试 GPU。
- **CI 边界**：CI 不包含真实 GPU。Vulkan 只跑 Mesa lavapipe 软件渲染，CUDA 只做编译/C ABI 验证；
  device lost、真实 CUDA 执行与性能基线需在本地或自建 GPU runner 上验证。
- CPU+GPU 混合调度尚未实现；Vulkan 需要 Vulkan 1.2 与 `storageBuffer8BitAccess`，CUDA 需要
  NVIDIA 驱动。不满足时显式 GPU 后端返回退出码/`MB_GPU_UNAVAILABLE`。

## 作为库使用（C ABI）
构建后会生成共享库 `mandelbrot_explorer`（`libmandelbrot_explorer.so` / `mandelbrot_explorer.dll`）和 C 头文件
`include/mandelbrot_explorer/mandelbrot_explorer.h`，可被任何支持 FFI 的语言调用（Python ctypes、C# P/Invoke、
Rust、Go、Java Panama 等）；渲染核心不依赖 OpenCV。`cmake --install` 后 CMake 项目可以
`find_package(MandelbrotExplorer CONFIG)` 并链接 `MandelbrotExplorer::mandelbrot_explorer`
（视频库为 `...::mandelbrot_explorer_video`）。完整的构建、概念、错误处理与其他语言调用教程见
[docs/c-api.md](docs/c-api.md)。

```c
#include "mandelbrot_explorer/mandelbrot_explorer.h"

mb_context* ctx = mb_create(1920, 1080, 2000, 0);      /* threads 0 = auto */
mb_set_view(ctx, 4.0, -0.743643887037158704752191506114774, 0.131825904205311970493132056385139);
mb_set_pixel_order(ctx, MB_RGB);                       /* 默认 MB_BGR（OpenCV/FFmpeg 顺序） */
mb_set_precision(ctx, MB_FLOAT32);                    /* 可选：float32 更快，仅适合浅层缩放 */
mb_set_backend(ctx, MB_BACKEND_AUTO);                 /* cpu|gpu|vulkan|cuda|auto */

size_t color_stride = (size_t)mb_storage_width(ctx) * 3;
size_t iter_stride  = (size_t)mb_width(ctx) * sizeof(int32_t);
uint8_t* colors     = malloc((size_t)mb_height(ctx) * color_stride);
int32_t* iterations = malloc((size_t)mb_height(ctx) * iter_stride);

/* 颜色与迭代数可任选其一或同时输出（迭代数即逃逸代数，可用于分析/帧复用） */
mb_status status = mb_render_outputs(ctx, colors, color_stride, iterations, iter_stride);
mb_write_image(ctx, "frame.bmp", MB_IMAGE_BMP);        /* 另有 MB_IMAGE_PNM，无外部依赖 */
mb_destroy(ctx);
```

也可以不建 context，用一次性参数 API：`mb_render_frame(params, colors, stride, iterations, stride)`
与 `mb_render_image(params, path, format)`（`mb_render_params` 需填 `struct_size`）。
一个 context 持有自己的工作线程池，**不要跨线程并发调用同一个 context**（`mb_cancel` 例外）。
精度可用 `mb_set_precision()` 切换（`mb_render_params.precision` 与 `mb_video_params.precision` 为
对应的可选字段；`mb_video_params` 需 `struct_size` 覆盖到该字段），默认 `MB_FLOAT64`。
后端可用 `mb_set_backend()` 切换（`mb_render_params.backend` 与 `mb_video_params.backend` 为
对应的追加字段），`mb_get_backend`/`mb_backend_name`/`mb_device_name`/`mb_supports_fp64`/
`mb_fp64_ratio` 用于查询；`mb_float32_min_step_ulps` 返回当前视角相邻 float32 坐标的 ULP 间距
（0 表示已塌缩）；默认 `MB_BACKEND_CPU`。

视频导出在独立的 OpenCV 版共享库 `mandelbrot_explorer_video` 中（核心 `mandelbrot_explorer` 保持无依赖）：

```c
#include "mandelbrot_explorer/video.h"

mb_video_params vp = {0};
vp.struct_size = sizeof(vp);
vp.width = 1920; vp.height = 1080; vp.max_iterations = 2000; vp.threads = 0;
vp.fps = 60; vp.duration_seconds = 10; vp.codec = "h264"; vp.quality = -1;
mb_status status = mb_write_video(&vp, "zoom.mp4");   /* 无可用编码器时返回 MB_VIDEO_ERROR */
```
动画曲线与 CLI 完全一致（共用 `src/ViewSequence.h`，支持 smoothstep/linear 缓动），编码器名称集合也一致（`src/VideoCodec.h`）。
颜色配置可通过上下文函数 `mb_set_palette` / `mb_set_palette_stops` / `mb_set_palette_cycle` /
`mb_set_smooth_color` / `mb_set_interior_color` 设置（`mb_palette` 等查询），也可使用
`mb_render_params` 与 `mb_video_params` 末尾追加的同名可选字段；`smooth_color` 默认 0。

Python 封装见 [`bindings/python`](bindings/python/README.md)（ctypes + numpy 零拷贝，无需编译）：

```python
import mandelbrot_explorer as me
with me.Mandelbrot(1280, 720, max_iterations=1000, backend="auto") as m:
    m.set_view(2.0, -0.5, 0.0)
    m.set_palette_stops("#000000@0,#ff0000@0.25,#ffffff@1")
    m.set_palette_cycle(64)
    m.set_smooth_color(True)
    m.set_interior_color("#102030")
    colors, iterations = m.render(iterations=True)   # (h, w, 3) uint8 / (h, w) int32

# 视频导出需要 OpenCV 版的 mandelbrot_explorer_video 库：
me.write_video("zoom.mp4", 1920, 1080, fps=60, duration=10, codec="h264",
               palette="custom", palette_stops="#000000@0,#ff0000@0.25,#ffffff@1",
               smooth_color=True, interior_color="#102030")
```

## 测试
```bash
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```
包含单元测试（已知点渲染、裁剪、线程池、CLI 解析、调度一致性、调色板与 double-single
CPU 回退）、渐细预览核心测试（`preview`：阶段发布、取消/最新帧优先、交互/动画/精度策略、
selftest）、HP 提前逃逸辅参考回退与 GPU double-single 精度测试，以及 CLI 冒烟测试；
需要视频后端才能录制视频的用例，在没有可用编码器时会被标记为 skipped。开启 GUI 时
ctest 还会运行 `MandelbrotExplorer --selftest`（`preview_selftest`，无窗口）。

另附带一个基准程序：
```bash
mandelbrot_benchmark             # 固定视角，对比按行与原子任务窃取调度
mandelbrot_benchmark anim ...    # 按应用同样的缩放曲线对比总耗时
```
用环境变量选择内核/精度/后端：`MB_KERNEL=avx2 MB_PRECISION=float32 MB_BACKEND=cuda mandelbrot_benchmark`
（`MB_BACKEND` 可为 `cpu|gpu|vulkan|cuda|auto`）。

## 公开 API 与版本策略

公开接口有三类，随项目版本一起发布：

1. **CLI**：参数与退出码见上；
2. **C ABI**：`include/mandelbrot_explorer/*.h` 导出的 `mb_*` 符号（见 [docs/c-api.md](docs/c-api.md)）；
3. **Python 包**：`bindings/python` 的 `mandelbrot_explorer`。

三者遵循[语义化版本](https://semver.org/lang/zh-CN/)：**0.x 期间次版本号递增表示可能包含破坏性
变更**（会记录在 [CHANGELOG.md](CHANGELOG.md)），修订号只修复问题；1.0 之后破坏性变更只随主版本号
发生。0.x 期间依赖 C ABI 的程序建议固定到具体版本（如 `mandelbrot-explorer==0.8.0`）。动态库的
`SOVERSION` 目前为 `0`，1.0 起跟随主版本号。

## 平台支持与已知限制

| 平台 | 构建/测试 | 说明 |
| --- | --- | --- |
| Windows x64（MSVC） | CI 覆盖 VS 2022；preset 另有 VS 2026 与 MinGW | `cmake --install`/`cpack` 自带 OpenCV 运行库；发布包另带 `vulkan-1.dll` |
| Linux x64 / ARM64（gcc、clang） | CI 覆盖 | 需要系统 OpenCV；ARM64 使用 NEON 内核；发布包自带 OpenCV/FFmpeg 与 Vulkan loader |
| macOS 15+ arm64（Apple Clang） | CI 覆盖 `macos-15` | Homebrew OpenCV；GPU 发布包另需 `vulkan-loader`/`molten-vk`；Intel Mac 未在 CI 覆盖 |
| 无 OpenCV 的环境 | `-DMANDELBROT_EXPLORER_WITH_VIDEO=OFF` | 只构建核心库与 C ABI |

已知限制：

- 缓动仅支持 `smoothstep`（三次贝塞尔）与 `linear`（恒定逐帧倍率），不支持自定义贝塞尔控制点或任意每帧倍率曲线；每帧倍率由帧数和起止缩放推算。
- `--precision float32` 的坐标只有约 7 位有效十进制数字。缩放深度是否可用取决于**坐标量级的
  float ULP**，而不只是像素间距：中心坐标越大，相邻像素越容易舍入到同一个 float。CLI 会扫描实际
  float32 坐标，在相邻像素落到同一 float（0 ULP）或间距小于 2 ULP 时打印警告；深缩放请用
  `float64` 或减小 `--end-zoom`。不同中心量级/分辨率的完整对照表见
  [docs/precision.md](docs/precision.md)。
- 超过 `double` 坐标分辨率的深缩放需要 `-DMANDELBROT_EXPLORER_WITH_HP=ON`（Boost.Multiprecision
  `mpfr_float` + MPFR/GMP）；未启用时 CLI 会明确报错而不是静默降级。当前扰动路径默认是
  AVX2/NEON（无 SIMD 时标量）CPU，长参考轨道/长迭代视角自动使用 BLA 跳块和 SA；参考轨道
  围绕完整高精度中心计算并存储为 double，像素只加视口偏移，高精度测试已覆盖 `1e35`
  边界视角（`1e30` 以上不再受中心残余 double 精度限制），更深的缩放需要中心字符串提供
  足够位数。多项式级数近似（SA）默认自动启用，支持标量/AVX2/AVX-512/NEON 与
  Vulkan/CUDA GPU。GPU BLA/SA 默认自动选择，但 RTX 5060 Laptop（FP64/FP32 ≈ 1/18）在
  1080p/4K/8K 内部与边界视角均慢于 CPU，因此自动模式仍选 CPU；`--gpu-bla` 可强制 GPU，
  失败则回退 CPU。高精度深缩放默认启用多参考 rebasing：主参考 + 4 个视口四角辅参考，
  CPU 标量 BLA 与 Vulkan/CUDA GPU BLA 都对 glitch 像素用辅参考重算，全部失败才回退直接
  double；`MB_MULTI_REFERENCE=0` 可关闭辅参考。主参考提前逃逸时标量扰动会先遍历辅参考
  从 `iter=0` 重算，全部失败才回退直接 double。中等深度可使用 GPU double-single 直接路径
  （`--precision double-single`，约 48 位）；深于其精度阈值时预览会转 CPU HP 或提示精度
  受限。C ABI/Python 仍没有高精度字符串中心 API。细节与限制总览见
  [docs/precision.md](docs/precision.md)、[docs/gpu.md](docs/gpu.md)、
  [docs/high-precision.md](docs/high-precision.md) 与 [docs/preview.md](docs/preview.md)。
- Vulkan/CUDA 后端当前是 GPU-only + CPU 回退，没有 CPU+GPU 混合调度；对低迭代/浅缩放场景，
  GPU 传输与回读开销可能使其不如 CPU。
- 消费级 GPU 的 FP64 吞吐通常远低于 FP32（实测比例因卡而异）；`--backend auto` 会在比例低于
  1/8 时回退 CPU，显式 GPU float64 会打印警告但仍尊重选择。
- 视频导出依赖 OpenCV 的编码后端；`--quality` 是否生效由具体编码器决定。
- Python wheel：Linux 需要 glibc >= 2.28（manylinux_2_28）；Linux/Windows wheel 从 0.7.0 起自带
  Vulkan 后端（Linux 由 auditwheel 打包 loader，Windows 随包 `vulkan-1.dll`），但仍然需要可用的
  GPU 驱动/ICD；wheel 不含 CUDA（需源码构建 + nvcc）；macOS wheel 为 macOS 15+ arm64、CPU-only，
  GPU 需源码构建 + MoltenVK；其余平台从源码构建。
- 帧复用当前仅覆盖 CPU direct 路径（详见“帧间复用”一节）；GPU 后端或高精度扰动/BLA 路径不启用。
  其余进一步优化见 `ROADMAP.md`。

## 架构简介
- `Mandelbrot.cpp` – 共享框架（不依赖 OpenCV）：生命周期、坐标预计算、颜色表、调度、取消，
  以及渲染到调用者缓冲/迭代数组（`generate_frame`、`generate_frame_reusing`）；`FrameReuse.h`
  负责小有理倍率搜索与按实际坐标逐位验证的像素复用规划。
- `include/mandelbrot_explorer/mandelbrot_explorer.h` + `MandelbrotC.cpp` – C ABI 共享库：context 与一次性参数
  API、颜色（BGR/RGB）与 int32 迭代数组输出、BMP/PNM 写图、取消。
- `MandelbrotOpenCV.h` – 可选的 OpenCV 适配（`generate_mat`/`generate_into_mat`）。
- `MandelbrotKernel_{scalar,avx2,avx512,neon}.cpp` – 每架构的内层迭代内核（每份都提供 float64 与 float32 两个入口）；`RowContext::output_columns` 支持帧复用把稀疏非复用列直接写回目标行。
- `MandelbrotPerturbation.cpp` + `MandelbrotPerturbation_{avx2,avx512,neon}.cpp` – 扰动行内核：标量参考实现/回退、标量 BLA 行内核，以及 AVX2 四路、AVX-512 八路、NEON 两路 double 内核（普通扰动与 BLA）。
- `BlaTable.{h,cpp}` – BLA 表构建（bivariate linear approximation），按参考轨道合并线性块，并生成供 GPU 使用的扁平 entries/offsets。
- `SeriesApproximation.{h,cpp}` + `SeriesApproximationGpu.h` – 多项式级数近似（SA）的固定/自动项数与 skip 选择、Horner 求值，以及 GPU 共享的 8 项系数布局。
- `src/VulkanBackend.cpp` + `shaders/` – 可选 Vulkan 计算后端：设备/内存管理、命令缓冲、direct f32/f64/`mandelbrot_ds.comp`（double-single，Dekker two-product）与 BLA+SA 扰动管线、SPIR-V 与回读；`src/RenderBackend.h` 是 CPU/GPU 共用的一帧接口（含 `render_perturbation`）。
- `src/CudaBackend.cpp` + `src/CudaKernel.cu` – 可选 CUDA 后端：Driver API 动态加载、PTX 内核嵌入、设备缓冲与 pinned 回读；支持 direct f32/f64/double-single（`mandelbrot_ds`）与 BLA+SA 扰动帧。
- `src/RenderSettings.h` – CLI/预览共用的渲染配置结构（`RenderConfig` 在此基础上追加视频编码字段）。
- `src/ColorPalette.{h,cpp}` – 共享配色模型 `ColorSettings`（内置/自定义渐变色标、循环、平滑开关、内部色）、颜色表构建与 512 段分段线性平滑修正表；`write_pixel_color` 由全部 CPU 内核复用。
- `src/ConfigFile.{h,cpp}` + `src/PreviewConfig.{h,cpp}` + `src/TomlConfigHelpers.h`（`mandelbrot_explorer_config` 静态库，私有链接 vendored `third_party/tomlplusplus/toml++/toml.hpp`）– CLI/GUI 共用 TOML 配置、校验、原子写入与 `RenderJobConfig` 转换。
- `src/ProgressiveRenderer.{h,cpp}` + `src/PreviewController.{h,cpp}` + `src/PreviewImageExport.{h,cpp}` + `src/PreviewSelftest.{h,cpp}` – 与 UI 解耦的渐进细化渲染器、交互/动画控制器、配置预设、无 OpenCV 依赖的 PNG/BMP 帧导出和 headless selftest。
- `src/PreviewApp.cpp` + `src/PreviewVideoExport.{h,cpp}` – 可选 GLFW + Dear ImGui/OpenGL3 预览窗口（`MandelbrotExplorer`），通过 OpenGL 纹理显示工作线程输出的 RGB 帧；视频导出在 `WITH_VIDEO=ON` 时可用（质量/进度/取消/原子替换），图片导出与预设/配置在无视频库时也可用。
- `wasm/` + `web/` – 可选浏览器内 WASM 静态页面：`wasm/CMakeLists.txt` + `wasm/wasm_api.cpp` 用 Emscripten 编译核心子集，`web/src/` 提供 Worker 池、Canvas 交互、配色/动画控制、WebGPU/WebGL2 double-single GPU 后端（`gpu.js` + `palette.js`，失败回退 WASM CPU）与图片/WebM 本地导出（`tools/build_web.*` 输出到忽略的 `web/dist/`；见 [docs/web.md](docs/web.md)）。
- `MandelbrotKernel.cpp` – 运行时 CPU 探测与内核选择（`__cpuid`/`_xgetbv` 或 `__builtin_cpu_supports`）。
- `ThreadPool.cpp` / `CommandLine.cpp` – 线程池与命令行解析。

## 许可证

本项目基于 [MIT 许可证](LICENSE) 发布。

第三方依赖：[OpenCV](https://opencv.org/)（Apache-2.0 许可证），发布二进制时请一并保留其许可声明。
TOML 配置使用 vendored [toml++](https://github.com/marzer/tomlplusplus) v3.4.0（MIT，单头文件，
`third_party/tomlplusplus/`）；仅 `mandelbrot_explorer_config` 静态库编译它，核心库与 C ABI 共享库不依赖 toml++。
可选 GPU 后端使用 Vulkan Headers/Loader（Apache-2.0）；`glslang` 仅在重新生成 SPIR-V 时需要。
CUDA 后端构建时需要 NVIDIA CUDA Toolkit（遵循 NVIDIA 的许可），运行期只需要 NVIDIA 驱动。
可选预览窗口使用 GLFW（zlib/libpng 许可证）、Dear ImGui（MIT）与 glad（MIT，生成代码）；这些依赖
仅在 `MANDELBROT_EXPLORER_WITH_GUI=ON` 时链接，不影响核心库、C ABI 与 wheel。
可选高精度深缩放使用 MPFR/GMP（LGPL-3.0-or-later）；应用发布包会在
`THIRD_PARTY_NOTICES.txt` 中附带说明和项目链接。
Web 静态页面的视频封装使用 vendored [webm-muxer](https://github.com/Vanilagy/webm-muxer)
v5.1.4（MIT，`web/vendor/webm-muxer.LICENSE`）。
Python wheel 内含 `THIRD_PARTY_NOTICES.txt`（Vulkan loader 的 Apache-2.0 文本）。

变更记录见 [CHANGELOG.md](CHANGELOG.md)，通往 1.0 的计划见 [ROADMAP.md](ROADMAP.md)。
