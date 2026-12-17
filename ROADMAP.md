# MandelbrotExplorer 路线图

目标：**稳定的公开面（CLI / C ABI / Python / CMake 包）+ 可选 GUI + 可选 GPU 加速**。
核心库保持零依赖，GUI 与 GPU 可关闭，不影响 headless、Python wheel 与现有 CI。

历史功能与详细验收记录见 [CHANGELOG.md](CHANGELOG.md)、[README.md](README.md)、
[docs/preview.md](docs/preview.md)、[docs/gui.md](docs/gui.md)、[docs/gpu.md](docs/gpu.md)、
[docs/precision.md](docs/precision.md) 和 [docs/high-precision.md](docs/high-precision.md)。

## 当前状态

- `v0.8.0` 已发布：GitHub Release、PyPI（Trusted Publishing）、Linux/Windows/macOS wheel、
  三平台 GPU 应用包、Windows NSIS 安装器与 `SHA256SUMS-*.txt`。里程碑 A（GPU 后端）、
  B（预览/实时渲染/高精度）与 C（GUI，并入 0.8）均已完成。
- 当前 `main` 已包含 0.8.0 之后的增量，待推送并通过 CI 后纳入下一版本：
  - 线性缓动 `linear`；
  - 统一 TOML 配置（内置 toml++，`preview.toml` 取代 `preview.ini`）；
  - 自定义调色板、512 段查表平滑着色与内部色；
  - CPU direct 有理缩放比帧复用（默认 3% 阈值，输出逐位一致）；
  - 仓库内 vcpkg overlay port（`ports/mandelbrot-explorer/`）；
  - 浏览器内 WASM 静态页面（`web/` + `wasm/`：交互渲染、配色/动画、WebGPU/WebGL2 double-single GPU 后端（失败回退 WASM CPU）、深层自动 MPFR/HP WASM 模块、保存 PNG/JPEG/WebP 图片与 WebM 视频到本地，纯静态部署）；
  - GUI/GPU/精度/深度/Web 文档与截图/GIF（`docs/gui.md`、`docs/gpu.md`、`docs/web.md`）。
- 公开 API 的加性演进机制已具备：`struct_size`、`SOVERSION` 与语义化版本策略。

## 1.0 前必须完成

- [ ] 推送当前本地提交，确认 Linux/Windows/macOS、wheel、GPU/HP/GUI 工作流全部通过。
- [x] 在新构建上完成 `docs/preview.md` 末尾的 GUI 手动验收清单，并更新验证记录。
- [ ] 发布 1.0.0：更新版本号、`SOVERSION`（1.0.0 → `libmandelbrot_explorer.so.1`）、
      `CHANGELOG.md` 与路线图状态，按现有流程打 tag → wheel + GPU 应用包 → GitHub Release → PyPI。

## 可选与后续

以下项目不阻塞 1.0 发布：

- [ ] 在 FP64 较快的 GPU 上补充更多视角/8K 基准，验证 `auto` 与 GPU BLA/SA 自动策略
      （本机无该硬件，需额外设备；发布说明中注明验证范围）。
- 仅维护仓库内 `ports/mandelbrot-explorer/` overlay port，不提交官方 `microsoft/vcpkg` registry。
- 后续可选优化（1.0 后）：GPU direct / BLA 扰动帧复用、预览实时 CPU 动画帧复用、
  CPU+GPU 混合调度、浏览器端更高精度（如 WebGPU 扩展/WebAssembly 移植）或深层预生成瓦片，以及更多多项式 SA 扩展项。

## 1.0 判定

- 公开面（CLI / C ABI / Python / CMake 包）稳定，1.0 后只做加性演进；
- 发布流程复用现有 tag → wheel + GPU 应用包 → GitHub Release → PyPI 自动化；
- 核心库与 C ABI 保持无 OpenCV/MPFR 依赖（HP 仅 CLI/测试可选链接）。

## 非目标（1.0 前不考虑）

- 自定义分形公式（Mandelbrot 之外）
- 移动端 App / 服务端 Web 服务（纯静态 WASM 页面已提供）
- 代码签名
