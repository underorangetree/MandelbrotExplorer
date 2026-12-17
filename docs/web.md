# 浏览器内 WASM 静态页面

`web/` 是 MandelbrotExplorer 的纯静态 Web 页面：浏览器通过 WebAssembly 运行裁剪后的
`mandelbrot_explorer_core`，在本地完成交互渲染、调色板/动画控制，并可将图片或视频保存到本地。
页面不需要后端服务、账号或数据库，可直接部署到 GitHub Pages、Cloudflare Pages 等静态托管。

![Web 静态页面](images/web-static.png)

## 功能

- **浏览器内交互渲染**：拖动平移、滚轮以光标为中心缩放、双击/`R` 重置、预设视角；
- **渲染设置**：float64/float32、最大迭代次数、内置/自定义调色板（2–16 个色标、位置、
  循环周期）、平滑着色、内部色；
- **动画**：`smoothstep`/`linear` 缓动、起止缩放、时长、FPS、播放/停止/时间轴；
- **保存图片到本地**：PNG（无损）、JPEG/WebP（可调质量），导出分辨率可设置（默认
  1920×1080，上限 4096 边长 / 16 MP）；
- **保存视频到本地**：
  - 优先使用 WebCodecs + `webm-muxer` 逐帧编码 WebM（VP9，回退 VP8），支持进度与取消；
  - 浏览器不支持 WebCodecs 时回退 `MediaRecorder`（实时录制 WebM；渲染慢时视频时长会拉长）；
  - 导出使用当前中心、动画起止缩放/缓动/时长/FPS、视频比特率和导出分辨率（视频宽高向下取偶）；
- **多 Worker 并行**：每个 Web Worker 持有一份单线程 WASM 实例，主线程按 256×256 瓦片调度；
  先渲染稀疏粗瓦片再补全，交互期间旧 generation 的结果会被丢弃；
- **纯静态部署**：不依赖 `SharedArrayBuffer`/pthreads，不需要 COOP/COEP 响应头，GitHub Pages
  可直接运行。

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
3. 把 `web/` 静态资源复制到 `web/dist/`（包含 `wasm/`）。

如果 `emcc`/`emcmake` 已在 PATH 中，脚本会自动使用；Windows 也可通过 `-Emsdk <emsdk目录>`
指定路径。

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
└── wasm_api.cpp         # C ABI：create/destroy/set_view/color/render_region/动画查询

web/
├── index.html
├── styles.css
├── src/
│   ├── main.js          # UI、Canvas、瓦片调度、图片/视频导出
│   ├── worker.js        # Web Worker 内的 WASM 上下文与区域渲染
│   ├── pool.js          # Worker 池、任务队列、过期 generation 丢弃
│   └── video.js         # WebCodecs/MediaRecorder 视频编码
├── vendor/
│   ├── webm-muxer.mjs   # vendored webm-muxer v5.1.4（MIT）
│   └── webm-muxer.LICENSE
└── tests/wasm_test.mjs  # Node 冒烟测试（不依赖浏览器）
```

WASM 核心只编译：

- `ColorPalette.cpp`
- `Mandelbrot.cpp`
- `MandelbrotKernel.cpp` + `MandelbrotKernel_scalar.cpp`
- `MandelbrotPerturbation.cpp`（符号依赖）
- `SeriesApproximation.cpp`（符号依赖）

并定义 `MANDELBROT_EXPLORER_SINGLE_THREAD`，让 `ThreadPool` 在单线程 WASM 实例内联执行任务；
并行度由多个 Web Worker 提供，因此无需 pthreads/SharedArrayBuffer。

## 浏览器支持与限制

- **精度**：仅 CPU direct 的 `float64`/`float32`，不含 MPFR/HP 高精度参考轨道、double-single、
  Vulkan/CUDA、OpenCV 视频编码。深层缩放受 double/float32 坐标 ULP 限制；页面会在坐标间距
  低于阈值时显示精度警告。需要极深缩放时请使用桌面 CLI/HP 构建或后续离线瓦片方案。
- **图片**：PNG/JPEG/WebP 由浏览器 Canvas 编码；导出时按瓦片重新渲染最终分辨率，不会放大
  交互预览。
- **视频**：
  - 输出格式为 WebM；WebCodecs 路径可逐帧离线渲染，MediaRecorder 路径为实时录制。
  - 不保证所有浏览器都有 MP4 编码器；纯静态页面没有服务端转码，因此默认导出 WebM。
  - 视频最大帧数 1800；建议先在 1280×720 左右分辨率导出，长视频/高分辨率会明显变慢。
- **浏览器差异**：WebCodecs（VP9/VP8）在较新的 Chromium/Firefox 上可用；Safari 或旧浏览器可能
  回退到 MediaRecorder 或提示无法编码。导出前页面会显示当前检测到的编码方式。
- **本地保存**：通过浏览器下载（Blob + `<a download>`）保存；没有文件系统权限要求。若部署在
  HTTPS 静态站点，WebCodecs 与浏览器安全 API 可正常使用。

## 测试

Node 环境可直接验证 WASM 模块（不启动浏览器）：

```bash
node web/tests/wasm_test.mjs build/wasm-emscripten-web/mandelbrot_core.js
```

测试覆盖：上下文创建、视图设置、自定义调色板/内部色、整帧与子区域瓦片一致性、
`ViewSequence.h` 动画缩放公式一致性。

浏览器手动/自动化检查：

1. 打开静态页，确认交互平移/缩放与瓦片渲染正常；
2. 切换 `classic`/`smooth`/自定义色标与预设；
3. 设置较小导出分辨率保存 PNG/JPEG/WebP，确认下载文件尺寸正确；
4. 设置较短时长（如 0.5 秒、8 FPS）保存 WebM，确认可播放（可用 `ffprobe`/`ffmpeg` 验证）；
5. 检查浏览器控制台无错误。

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
