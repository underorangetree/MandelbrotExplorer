# 浏览器内 WASM 静态页面

`web/` 是 MandelbrotExplorer 的纯静态 Web 页面：浏览器通过 WebAssembly 运行裁剪后的
`mandelbrot_explorer_core`，可选使用 WebGPU/WebGL2 运行 double-single（约 48 位坐标精度）
GPU 渲染，并在深层缩放时自动切换到 MPFR/HP 高精度 WASM 路径；在本地完成交互渲染、
调色板/动画控制，并可将图片或视频保存到本地。
页面不需要后端服务、账号或数据库，可直接部署到 GitHub Pages、Cloudflare Pages 等静态托管。

![Web 静态页面](images/web-static.png)

## 功能

- **浏览器内交互渲染**：拖动/单指平移、双指捏合缩放（以双指中点为中心并同时支持平移）、
  滚轮以光标为中心缩放、双击/`R` 重置、预设视角；侧边栏折叠后左上角浮动按钮可重新打开；
- **视角链接与历史**：当前完整十进制中心、zoom、精度/后端、调色板/平滑/内部色/循环周期会同步到
  URL hash；打开链接可恢复视角，“分享 / 复制链接”支持移动端系统分享与剪贴板复制，预设切换
  使用 `pushState`，支持浏览器后退/前进；
- **PWA / 离线**：`manifest.webmanifest` + Service Worker（`sw.js`）预缓存页面壳、脚本与
  WASM 模块；支持“添加到主屏幕”，在线使用 network-first 获取最新构建，离线回退缓存；
  `?no-sw=1` 可临时跳过 Service Worker 注册；
- **渲染设置**：float64/float32（WASM CPU）、double-single（WebGPU/WebGL2 GPU 模拟）、
  渲染后端选择（自动/WebGPU/WebGL2/WASM CPU）、最大迭代次数、内置/自定义调色板
  （2–16 个色标、位置、循环周期）、平滑着色、内部色；
- **MPFR/HP 深层缩放**：
  - 当 float64/double-single 坐标间距低于阈值（深层缩放）时，自动切换到独立的 MPFR/HP WASM
    模块（`mandelbrot_hp.wasm`，直接使用 MPFR C API 计算参考轨道 + BLA/SA 标量扰动），
    在交互预览和图片/视频导出中都可使用；
  - HP 帧按 64×64 瓦片分给 HP Worker 池并行渲染（默认 `CPU 逻辑核心数 - 1`，上限 24；
    可用 `?hpWorkers=N` 覆盖，1–32），每个 Worker 复用持久化的 `Mandelbrot` 对象并按视角
    缓存参考轨道/BLA/SA，瓦片结果与整帧渲染逐字节一致；
  - 若中心点位于附近子分形之外导致主参考轨道提前逃逸，会在视野网格内搜索不逃逸的高精度
    参考点作为辅助参考轨道（从 iter 0 重试），避免子分形内部像素被回退到 double 中心色；
    该逻辑同样已同步到 native HP 的 `compute_reference_orbit_set_in_view()`，供 CLI/预览/
    视频导出使用；
  - 级数近似（SA）构建时会校验截断尾部递减性与样本点逃逸迭代一致性，在排斥轨道/近
    Misiurewicz 视角下拒绝不安全的 SA，回退 BLA 或标量扰动；
  - 模块缺失或失败时自动回退到直接渲染并显示精度警告；
  - 深层拖动/滚轮缩放时用 BigInt 十进制定点更新中心坐标文本（不经过 double），保持 1e15 等深度的平移/缩放精度；
  - MPFR/GMP 由 `tools/build_wasm_hp_deps.sh` 交叉编译为静态 WASM 库（可选跳过）；
- **double-single GPU 渲染**：
  - 用两个 float32（hi/lo）模拟约 48 位坐标精度，复用与原生 Vulkan/CUDA double-single
    路径相同的迭代算法（Dekker/Veltkamp 乘法与 TwoSum 加法）；
  - **WebGPU** 计算着色器（WGSL）与 **WebGL2** 片元着色器（GLSL ES 3.00）双后端；
  - 后端“自动”按 WebGPU → WebGL2 顺序尝试；GPU 初始化/渲染失败或显式选择 WASM CPU 时，
    自动回退到 WASM CPU `float64`，状态栏/提示会显示实际使用的后端与回退原因；
  - 坐标在 CPU 上按列/行用 double 预计算后拆成 (hi, lo) 上传；调色板/平滑表由 JS 镜像
    `ColorPalette.cpp` 生成（Node 测试校验哈希与 C++ 逐字节一致）；
  - WebGL2 通过 1×1 零值纹理作为不透明屏障，避免 ANGLE/D3D11 编译器把 double-single 的
    误差项代数化简掉；
- **动画**：`smoothstep`/`linear` 缓动、起止缩放、时长、FPS、播放/停止/时间轴；
- **保存图片到本地**：PNG（无损）、JPEG/WebP（可调质量），导出分辨率可设置（默认
  1920×1080，提供 720p/1080p/1440p/4K 预设，上限 4096 边长 / 16 MP）；GPU 导出按 1024×1024
  瓦片渲染；支持“复制图片”到剪贴板（PNG）；
- **保存视频到本地**：
  - 优先使用 WebCodecs + `webm-muxer` 逐帧编码 WebM（VP9，回退 VP8），支持进度与取消；
  - 浏览器不支持 WebCodecs 时回退 `MediaRecorder`（实时录制 WebM；渲染慢时视频时长会拉长）；
  - 导出使用当前中心、动画起止缩放/缓动/时长/FPS、视频比特率和导出分辨率（视频宽高向下取偶）；
- **移动端导出**：支持的移动浏览器生成文件后显示“分享 / 保存”按钮，通过 Web Share API
  （文件分享）保存到相册或发送；不支持时仍按普通下载处理；导出期间尝试申请 Screen Wake Lock
  避免锁屏；
- **多 Worker 并行**：每个 Web Worker 持有一份单线程 WASM 实例；CPU 直接渲染由主线程按
  256×256 瓦片调度（先渲染稀疏粗瓦片再补全），MPFR/HP 路径使用同一套 Worker 池机制按
  64×64 瓦片并行；交互期间旧 generation 的结果会被丢弃；
- **纯静态部署**：不依赖 `SharedArrayBuffer`/pthreads，不需要 COOP/COEP 响应头，GitHub Pages
  可直接运行。

## 精度与后端

| 精度 | 后端 | 说明 |
|---|---|---|
| `float64` | WASM CPU | 默认；约 53 位有效精度，深层缩放仍受 double 坐标 ULP 限制 |
| `float32` | WASM CPU | 更快，浅层缩放；坐标量化在深层会明显失真 |
| `double-single` | WebGPU / WebGL2 | 两个 float32 模拟约 48 位精度，适合中等深度（约 `1e6`–`1e9`）；失败时回退 WASM CPU `float64` |
| 深层自动 MPFR/HP | HP WASM Worker 池（64px 瓦片） | 坐标间距低于阈值时自动启用（按视角选择 64–4096 bits），约 278 KB raw WASM；Worker 数默认 `CPU 核心数 - 1`（上限 24），模块不可用时回退直接渲染 |

- GPU 后端只实现 `double-single`；`float64`/`float32` 始终使用 WASM CPU，此时后端下拉框禁用。
- double-single 与 CPU `float64` 在分形边界像素上可能存在少量差异（与原生 GPU double-single
  测试的容差一致），非边界区域/配色一致。
- MPFR/HP 路径使用 `Mandelbrot` 参考轨道 + BLA/SA 标量扰动（主参考轨道提前逃逸时搜索
  不逃逸的辅助参考点，SA 不可靠时自动跳过），并按 64×64 瓦片分给 HP Worker 池并行（每
  Worker 独立 WASM 实例、约 8 MB 初始内存，按需增长）；WebGL/WebGPU 的 double-single
  在更深缩放下会自动让位于 MPFR/HP。
- 浏览器端仍**不包含原生 Vulkan/CUDA 后端或 OpenCV 视频编码**；需要极深缩放时自动走
  MPFR/HP（或桌面 CLI/GUI 的 HP 构建）。
- **PWA 缓存更新**：Service Worker 对同源请求使用 network-first，在线时获取最新页面/脚本/
  WASM 并更新缓存，离线时回退缓存；如更改静态资源清单需更新 `web/sw.js` 的缓存版本与
  `PRECACHE` 列表。

## 本地构建

需要 CMake 3.23+、Ninja（可选；没有时使用 Makefiles）和 Emscripten SDK。

```bash
# 安装/激活 Emscripten SDK（示例）
git clone https://github.com/emscripten-core/emsdk.git
cd emsdk
./emsdk install latest
./emsdk activate latest
source ./emsdk_env.sh    # Windows 使用 emsdk_env.bat
```

Windows（PowerShell）：

```powershell
.\tools\build_web.ps1
```

Linux / macOS / WSL：

```bash
bash tools/build_web.sh
```

脚本会：

1. 用 Emscripten 工具链配置 `wasm/CMakeLists.txt` 到 `build/wasm-emscripten-web`；
2. 生成 `mandelbrot_core.js` + `mandelbrot_core.wasm`；
3. 交叉编译 GMP/MPFR 到 `build/wasm-deps/prefix-wasm`（首次下载源码并编译；已存在则复用），
   再构建 `mandelbrot_hp.js/.wasm`（设置 `MANDELBROT_WEB_HP=0` 可跳过）；
4. 把 `web/` 静态资源（含 `manifest.webmanifest`、`sw.js`、`icons/`）复制到 `web/dist/`（包含 `wasm/`）。

如果 `emcc`/`emcmake` 已在 PATH 中，脚本会自动使用；Windows 也可通过 `-Emsdk <emsdk目录>`
指定路径。`tools/build_web.ps1` 只构建核心模块；没有 HP 模块时页面会自动回退到直接渲染。

## 本地预览

WASM/ES module 需要通过 HTTP 访问，不能直接双击 `index.html`（`file://` 会被浏览器限制）：

```powershell
# Windows
py -m http.server 8000 --directory web\dist
# Linux / macOS / WSL
python3 -m http.server 8000 --directory web/dist
```

打开 <http://127.0.0.1:8000/>。页面中的“保存图片到本地”/“保存视频到本地”会触发浏览器下载，
文件保存位置由浏览器下载设置或“另存为”决定。

## 结构

```text
wasm/
├── CMakeLists.txt       # Emscripten 构建目标 mandelbrot_core
├── wasm_api.cpp         # C ABI：create/destroy/set_view/color/render_region/动画查询
└── hp_render.cpp        # MPFR C API 参考轨道 + BLA/SA 高精度整帧/区域渲染模块

web/
├── index.html
├── styles.css
├── manifest.webmanifest # PWA 清单（standalone、主题色、192/512/maskable 图标）
├── sw.js                # Service Worker（network-first + 离线缓存）
├── icons/               # PWA 图标 PNG
├── src/
│   ├── main.js          # UI、URL hash、Canvas、瓦片调度、GPU/CPU/HP 路径选择、导出/分享
│   ├── worker.js        # Web Worker 内的 WASM 上下文与区域渲染
│   ├── hp-worker.js     # MPFR/HP WASM Worker（由 HP Worker 池复用，渲染 64px 瓦片）
│   ├── pool.js          # Worker 池、任务队列、过期 generation 丢弃
│   ├── gpu.js           # WebGPU 计算着色器 + WebGL2 片元着色器 double-single 后端
│   ├── palette.js       # ColorPalette.cpp 的 JS 镜像（GPU 调色板/平滑表）
│   └── video.js         # WebCodecs/MediaRecorder 视频编码
├── vendor/
│   ├── webm-muxer.mjs   # vendored webm-muxer v5.1.4（MIT）
│   └── webm-muxer.LICENSE
└── tests/
    ├── wasm_test.mjs    # Node WASM 冒烟测试（不依赖浏览器）
    └── palette_test.mjs # Node 调色板/平滑表与 C++ 哈希一致性测试
```

WASM 核心只编译：

- `ColorPalette.cpp`
- `Mandelbrot.cpp`
- `MandelbrotKernel.cpp` + `MandelbrotKernel_scalar.cpp`
- `MandelbrotPerturbation.cpp`（符号依赖）
- `SeriesApproximation.cpp`（符号依赖）

并定义 `MANDELBROT_EXPLORER_SINGLE_THREAD`，让 `ThreadPool` 在单线程 WASM 实例内联执行任务；
并行度由多个 Web Worker 提供（CPU 直接渲染与 MPFR/HP 瓦片渲染各自使用 Worker 池），因此无需
pthreads/SharedArrayBuffer。

## 浏览器支持与限制

- **GPU 支持**：WebGPU 需要较新的浏览器（Chromium/Edge 最成熟，Firefox/Safari 逐步支持）；
  WebGL2 兼容面更广。页面启动时检测两者支持情况，渲染失败会自动回退 WASM CPU。
- **精度**：WASM CPU 仅 direct `float64`/`float32`；GPU double-single 约 48 位；深层缩放
  自动切换到 MPFR/HP WASM 模块（64–4096 bits，视视角而定），模块缺失/失败时回退并提示。
  不含原生 Vulkan/CUDA、OpenCV 视频编码。
- **侧边栏与撕裂**：侧边栏以浮层覆盖在 Canvas 上，折叠不会改变 Canvas 分辨率或触发重渲染；
  折叠后通过左上角浮动 `☰` 按钮重新打开（移动端同样可用）；CPU 瓦片先写入后台缓冲并整帧提交，
  交互时使用低分辨率整帧预览 + 旧帧 CSS 变换，避免部分瓦片更新造成撕裂；
- **移动端触控**：Canvas 使用 `touch-action: none` 并禁用页面缩放；Pointer Events 支持单指
  平移与双指捏合缩放（以双指中点为中心，同时处理双指平移），触控操作同样走高精度中心文本更新与
  低分辨率预览/完整帧渲染流程。
- **图片**：PNG/JPEG/WebP 由浏览器 Canvas 编码；导出时按瓦片重新渲染最终分辨率，不会放大
  交互预览。GPU 导出失败时自动回退 WASM CPU 完成导出。
- **视频**：
  - 输出格式为 WebM；WebCodecs 路径可逐帧离线渲染，MediaRecorder 路径为实时录制。
  - 不保证所有浏览器都有 MP4 编码器；纯静态页面没有服务端转码，因此默认导出 WebM。
  - 视频最大帧数 1800；建议先在 1280×720 左右分辨率导出，长视频/高分辨率会明显变慢。
- **浏览器差异**：WebCodecs（VP9/VP8）在较新的 Chromium/Firefox 上可用；Safari 或旧浏览器可能
  回退到 MediaRecorder 或提示无法编码。导出前页面会显示当前检测到的编码方式。
- **本地保存**：通过浏览器下载（Blob + `<a download>`）保存；没有文件系统权限要求。若部署在
  HTTPS 静态站点，WebCodecs 与浏览器安全 API 可正常使用。

## 测试

Node 环境可直接验证 WASM 模块与 JS 调色板（不启动浏览器）：

```bash
node web/tests/wasm_test.mjs build/wasm-emscripten-web/mandelbrot_core.js
node web/tests/palette_test.mjs
```

`wasm_test.mjs` 覆盖上下文创建、视图设置、自定义调色板/内部色、整帧与子区域瓦片一致性、
`ViewSequence.h` 动画缩放公式一致性；`palette_test.mjs` 用 C++ 生成的 SHA-256 哈希校验
内置/自定义调色板与平滑表。

浏览器手动/自动化检查：

1. 打开静态页，确认交互平移/缩放与瓦片渲染正常；修改视角/设置后 URL hash 同步，刷新可恢复；
   复制/分享链接按钮可用；预设切换后浏览器后退/前进可恢复视角；
2. 切换 `classic`/`smooth`/自定义色标与预设；
3. 精度选 `double-single`，分别选择 WebGPU、WebGL2、自动与 WASM CPU，确认状态栏显示实际后端，
   并检查深层预设（如 `1e6`、`1e9`）与精度警告；
4. 缩放到约 `1e15` 以上（如 Misiurewicz 预设），确认自动切换 `high-precision (MPFR/HP)` 且
   画面无块状；状态栏显示 HP Worker 池并行渲染，可用 `?hpWorkers=4` 对比单/多 Worker 速度；
   检查侧边栏折叠不改变 Canvas 尺寸、不触发重渲染；
5. 移动端：单指拖动平移、双指捏合缩放（含双指平移）；折叠侧边栏后左上角 `☰` 按钮可重新打开；
6. 深层子分形检查：如 zoom `2.95455315769e28`、中心 `-0.1010963638456203519695216404525553259513969035448492, 0.9562865108091391905156731636799029591112557464958198` 附近，
   中心在子分形外时子分形内部应为内部色而非中心色，中心移到子分形内时画面不应全黑；
7. 设置较小导出分辨率保存 PNG/JPEG/WebP，确认下载文件尺寸正确且 GPU 与 CPU 结果一致/接近；
   测试导出分辨率预设（720p/1080p/1440p/4K）与自定义尺寸，测试“复制图片”到剪贴板；
8. 设置较短时长（如 0.5 秒、8 FPS）保存 WebM，确认可播放（可用 `ffprobe`/`ffmpeg` 验证），
   并测试取消导出；移动端支持文件分享时确认出现“分享 / 保存”按钮并能调起系统分享；
9. PWA：首次在线打开后确认 Service Worker 激活并缓存资源，刷新/离线重新打开仍可渲染；
   支持安装到主屏幕的浏览器确认 manifest 与图标可用；
10. 检查浏览器控制台无错误。

## 部署

`web/dist/` 是完整静态产物，可直接部署到任意静态服务器/CDN，例如 GitHub Pages：

- 仓库提供 `.github/workflows/web.yml`：构建 WASM、运行 Node 测试，并在 `main` 分支发布
  `web/dist` 到 GitHub Pages；
- 也可以手动把 `web/dist/` 上传到 Cloudflare Pages/Netlify/对象存储静态网站；
- 建议为 `.wasm` 配置长期缓存和 gzip/brotli；页面资源使用相对路径，可部署在子路径下。

## 第三方组件

- `web/vendor/webm-muxer.mjs`：vendored [webm-muxer](https://github.com/Vanilagy/webm-muxer)
  v5.1.4，MIT License（见 `web/vendor/webm-muxer.LICENSE`），用于把 WebCodecs 输出的 VP9/VP8
  数据封装为 WebM。
- 可选的深层缩放 MPFR/HP WASM 模块静态链接 GMP 6.3.0（LGPLv3+/GPLv2+）与 MPFR 4.2.2
  （LGPLv3+）；构建脚本 `tools/build_wasm_hp_deps.sh` 从源码构建。静态分发 WASM 时需遵守
  对应 LGPL 的源码/重新链接要求；不需要时可设置 `MANDELBROT_WEB_HP=0` 跳过构建（页面自动回退）。
