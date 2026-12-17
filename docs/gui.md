# 预览窗口使用指南（GUI）

`MandelbrotExplorer` 是可选构建的实时预览窗口（命令行程序为 `MandelbrotExplorerCLI`），基于
GLFW + Dear ImGui（OpenGL3）显示，并与 CLI 共用渲染核心、SIMD 内核、颜色系统和可选 GPU/HP
后端。它默认不构建，核心库、C ABI、Python wheel 与 headless 构建不依赖 GUI 库。

![MandelbrotExplorer 预览窗口](images/preview-window.png)

下图是用 CLI 渲染的缩放动画示例（480×270，classic 调色板 + 平滑着色）：

![缩放动画示例](images/preview-zoom.gif)

构建方法、依赖安装、无窗口冒烟测试和架构细节见
[README 的“启用预览窗口”一节](../README.md#启用预览窗口可选) 与
[docs/preview.md](preview.md)。本文面向使用者的日常操作、界面区域、导出流程和故障排查。

## 1. 启动

构建完成后直接运行：

```bash
# Windows 示例（构建目录名按 preset 变化）
build\windows-msvc-vs2026-gui\Release\MandelbrotExplorer.exe

# Linux / macOS
./build/linux-gcc-gui/MandelbrotExplorer
```

常用启动方式：

```bash
# 启动时导入一份统一 TOML 渲染配置（CLI/GUI 共用 schema）
MandelbrotExplorer --config deep.toml

# 不创建窗口，只做自检（CI 冒烟测试）
MandelbrotExplorer --selftest
```

- 若平台默认的 `preview.toml` 存在，启动时会自动恢复上次的视图、动画/渲染/导出设置、
  侧边栏宽度与书签；文件不存在时保留默认值（预览默认 `double-single`、随窗口大小渲染）。
- 环境变量 `MB_PREVIEW_CONFIG` 可指定另一份配置路径，例如：
  ```bash
  MB_PREVIEW_CONFIG=/tmp/my-preview.toml ./MandelbrotExplorer
  ```
- 若构建启用了 CUDA/Vulkan/HP，预览窗口会自动链接对应后端；没有 GPU 或 GPU 失败时自动按
  `auto` 策略回退 CPU。

## 2. 界面总览

窗口客户区全部作为渲染画布；左侧边栏是叠加在画布上的 ImGui 面板，因此显示/隐藏侧边栏或拖动
调整其宽度都不会改变渲染分辨率、画面缩放或中心坐标。侧边栏内部可上下滚动，最右侧有滚动条。

| 区域 | 主要作用与控件 |
| --- | --- |
| **Interface / 界面** | `Language / 语言`：自动跟随系统、English、中文；切换立即生效并持久化 |
| **Config file / 配置文件** | 输入 TOML 路径；`Export config` 导出当前渲染/动画/颜色/导出参数；`Import config` 导入；导入会保留当前视口、侧边栏、语言、书签与单帧输出路径 |
| **Render / 渲染** | 后端 `auto/cpu/gpu/vulkan/cuda`、精度 `double-single/float32/float64`、内核、最大迭代次数、线程数、多参考 rebasing、强制 GPU BLA、重试 GPU 后端 |
| **Color / 配色** | Palette 下拉框（`blackbody/grayscale/classic/custom`）；`custom` 下可增删色标、取色、编辑 `[0,1]` 位置；`Smooth coloring` 平滑着色（默认关闭）；`Interior color` 内部色 |
| **View / 视图** | 当前缩放、中心 X/Y 与高精度中心文本；`Reset view (R)` 重置到默认海马谷视角 |
| **Presets & bookmarks / 预设与书签** | 内置著名坐标预设（Seahorse Valley、深缩放、Misiurewicz 1e35 等）；保存/跳转/删除书签 |
| **Animation / 动画** | 缓动 `smoothstep/linear`、起始/结束缩放、时长（秒）、帧率；播放/暂停、逐帧、时间轴；`Set current as end` 将当前视角设为动画终点 |
| **Export resolution / 导出分辨率** | 默认 `1920×1080`，图片和视频导出共用；视频会向下取偶 |
| **Frame export / 单帧导出** | 填写输出路径（默认 `mandelbrot_preview.png`）并点击 `Export current frame`；按扩展名写 PNG/BMP；可取消 |
| **Video export / 视频导出** | 填写输出路径、选择编码器和质量，点击 `Generate video`；显示帧进度/渲染 FPS/ETA，支持 `Cancel export` |
| **Overlay / 叠加显示** | `Show sidebar (H)` 显示/隐藏整个左侧边栏 |

侧边栏宽度默认 360 像素，只能通过拖动其右边缘的 8 像素拖拽条修改（不会与内部滚动条重叠），
范围约 260 像素到窗口宽度减 120 像素，并随配置保存。

## 3. 画布操作与快捷键

| 操作 | 功能 |
| --- | --- |
| 左键拖动 | 平移视图；拖动按子像素累积，松开后只补渲染新暴露的条带，状态显示 `pan reuse` / `cached frame` |
| 滚轮 | 以鼠标光标位置为中心缩放（每格倍率 1.25） |
| 双击左键 / `R` | 重置到默认视角（`R` 在非文本输入时生效） |
| `Space` | 播放/暂停动画预览 |
| `←` / `→` | 轻按切换一帧；按住按动画 FPS 连续逐帧播放，松开后请求最终帧细化 |
| 鼠标拖时间轴 | 跳转到任意动画进度 |
| `H` | 显示/隐藏侧边栏 |
| `F11` | 切换无边框窗口式全屏（铺满当前显示器工作区，不改变显示模式，可恢复原窗口位置/大小） |

补充行为：

- 侧边栏覆盖区域内的鼠标事件不会透传到画布；要操作图像请从画布右侧可见区域拖动/缩放。
- 缩放时先用显示变换缩放/平移上一帧旧纹理，直到新帧到达；当前缩放与旧帧缩放相差超过 4 倍时
  弃用旧纹理并显示加载占位，避免把少量旧像素拉伸到全屏。
- 动画播放期间只在渲染线程空闲时排队下一帧草稿，慢机器不会因为草稿不断过期而卡在同一帧。
- 深层缩放的拖动/缩放使用 MPFR 维护高精度中心（HP 构建），不会因 `double` 中心加减丢精度。
- Windows 下没有文本输入焦点时窗口会解除 IME 关联，保证中文输入法开启时单键快捷键可用；
  点击 ImGui 输入框时会恢复 IME。

## 4. 渲染设置与状态提示

- **Backend / 后端**：默认 `auto`，按 CUDA → Vulkan 尝试 GPU，不可用或 FP64 太慢时回退 CPU；
  C ABI/Python 默认仍是 CPU。显式选择 `gpu`/`vulkan`/`cuda` 时失败会报告原因，可在修复后点击
  `Retry GPU backend` 重试。
- **Precision / 精度**：
  - `double-single`（默认）：GPU 上约 48 位精度，消费级低 FP64 显卡上也能实时平移/缩放；
    超出其精度阈值时预览会转 CPU HP 或显示 `precision limited`；CPU 上自动使用 float64。
  - `float32`：最快，但只适合浅层缩放；坐标量级的 ULP 不足时会出现块状/量化，预览会给出精度提示。
  - `float64`：CPU/GPU 标准双精度；`auto` 在 GPU FP64 吞吐过低时回退 CPU，显式选 GPU 会警告但仍执行。
- **Renderer 状态字符串**（侧边栏底部）：
  - `GPU realtime`：GPU 直接整帧实时路径；
  - `stage 1/4`、`stage 1/2`、`stage 1/1`：CPU 渐进细化阶段；
  - `pan reuse`、`cached frame`：平移条带增量渲染/复用缓存；
  - `CPU HP/BLA+SA`、`CPU HP perturbation`：深层 CPU 高精度参考轨道 + BLA/SA/扰动路径；
  - `precision limited`：当前精度不足且没有可用 HP 路径；
  - 其他错误/回退消息会在状态区显示。
- **Multi-reference rebasing**：深层 HP 路径下为主参考附加 4 个视口角辅参考，用于 glitch 像素
  重算；默认开启。
- **Force GPU BLA**：有参考轨道/BLA 表时强制 GPU BLA/SA；失败会自动禁用 GPU 扰动并回退 CPU BLA。
- **Max iterations** 是可编辑的数值框（点击后直接输入并回车），修改即时触发重渲染；线程数
  设为 0 表示自动使用硬件线程。

性能建议：

- 浅层/中层优先 GPU + `double-single`（或 `float32` 仅用于快速草稿）；FP64 较慢的消费卡不要
  强行选 `float64` GPU。
- 深层缩放请使用带 HP 的构建（`-DMANDELBROT_EXPLORER_WITH_HP=ON`），等待交互停止后会自动
  转入 CPU HP/BLA/SA 细化帧。
- 调整预览窗口大小只改变预览视口渲染分辨率；导出图片/视频使用另外设置的 `Export resolution`。

## 5. 颜色与自定义调色板

- 内置调色板：`blackbody`（默认）、`grayscale`、`classic`。
- `custom`：2–16 个色标，可点击增删、编辑 RGB 与归一化位置 `[0,1]`；位置严格递增，相邻色标
  按 RGB 通道线性插值。
- `Smooth coloring` 默认关闭；开启后使用 512 段分段线性修正表在相邻迭代颜色间插值，避免
  像素循环中的 `log(log(...))`；CPU/GPU 共用同一张表。
- `Interior color` 独立于调色板，控制达到 `max_iterations` 的像素颜色（默认黑色）。
- 颜色设置随 `preview.toml`、GUI 导出配置和统一 TOML 配置保存；CLI 对应参数是
  `--palette`、`--palette-stops`、`--palette-cycle`、`--smooth-color`、`--interior-color`。

## 6. 统一配置与持久化

预览配置路径：

| 平台 | 默认路径 |
| --- | --- |
| Windows | `%APPDATA%\MandelbrotExplorer\preview.toml` |
| Linux | `$XDG_CONFIG_HOME/mandelbrot-explorer/preview.toml` 或 `~/.config/mandelbrot-explorer/preview.toml` |
| macOS | `~/Library/Application Support/MandelbrotExplorer/preview.toml` |

- 配置格式是 TOML（`version = 1`），包含 `[render]`、`[animation]`、`[color]`、`[export]`、
  `[preview]` 和 `[[bookmarks]]` 节；与 CLI `--config` / `--export-config` 使用同一套 schema
  和读写库。
- GUI 导出只写入渲染/动画/颜色/导出相关字段；导入会更新这些设置，同时保留当前视口、侧边栏、
  语言、书签与单帧输出路径。
- 退出时自动保存当前设置、视图、导出分辨率、侧边栏开关/宽度/语言与书签；配置写入采用临时
  文件替换。
- 测试版不读取旧的 `preview.ini`（1.0 前再考虑兼容）；`PreviewConfig` 默认文件名是
  `preview.toml`。

## 7. 图片与视频导出

### 单帧图片

1. 在 `Export resolution` 填写宽度/高度（默认 `1920×1080`）。
2. 在 `Frame export` 填写输出路径；默认 `mandelbrot_preview.png`。
3. 点击 `Export current frame`，后台线程按当前视角和渲染设置重新渲染最终帧并写出：
   - 扩展名 `.bmp`：24 位 BMP；
   - 其他/无扩展名：PNG（内置依赖无关实现，stored deflate，不需要 OpenCV）；
   - 可点击 `Cancel image export` 取消；按钮在渲染期间禁用。

图片导出的是最终全分辨率帧，不是窗口里缓存的交互草稿；完成前预览画面可继续交互。

### 视频导出

1. 在 Animation 区域确认中心、起止缩放、缓动、时长和 FPS。
2. 在 Video export 区域填写输出路径（默认 `mandelbrot_preview.mp4`），选择编码器
   （如 `mp4v`、`h264`、`h265`、`vp9`、`av1`、`mjpg`，具体可用编码器取决于 OpenCV/FFmpeg
   后端）和质量：默认使用编码器默认质量，或启用自定义质量 `0–100`。
3. 点击 `Generate video`；进度条、帧数、渲染 FPS、已用时间/ETA 与标题栏百分比实时更新，
   可点击 `Cancel export`。
4. 导出先写入同目录 `.part` 临时文件，全部成功后才替换目标文件；取消或失败会删除临时文件，
   不会留下半成品，也不会破坏原有目标文件。

补充：

- 视频分辨率为 `Export resolution` 并向下取偶；任务使用开始导出时的动画与渲染设置快照。
- 带高精度构建时，深层/HP 动画会使用参考轨道、BLA/SA 和多参考 rebasing；CPU direct 路径
  对相邻帧的有理缩放比自动启用帧复用（逐位一致），GPU/BLA 扰动帧完整渲染。
- 若界面提示视频导出不可用（构建时 `MANDELBROT_EXPLORER_WITH_VIDEO=OFF`），图片导出、预设与
  配置仍可使用；需要视频导出请用带视频库的构建（OpenCV 4.x `core` + `videoio`）。

## 8. 常见问题

| 现象 | 处理 |
| --- | --- |
| 启动后只有占位/一直加载 | 看侧边栏底部状态；深层视图在构建 HP 时会先计算参考轨道；首次 GPU 帧需要着色器/上下文初始化 |
| GPU 报错或自动变慢 | 查看状态栏回退原因，修复驱动后点 `Retry GPU backend`；也可手动切 `cpu` 或 `double-single` |
| 深层画面块状/显示 `precision limited` | 使用带 HP 的构建并等待细化，或降低结束缩放/改用 `float64` CPU 路径 |
| 中文输入法开启后 H/R/Space 无效 | 确认没有点中 ImGui 文本框；应用在无文本输入焦点时会解除 IME 关联，点击输入框后自动恢复 |
| 界面中文显示为方块/默认字体 | 系统缺少 CJK 字体；安装微软雅黑/Noto CJK/文泉驿等任一 CJK 字体后重启 |
| 视频导出按钮为空或提示播放库不可用 | 当前构建没有视频库；重新配置 `MANDELBROT_EXPLORER_WITH_VIDEO=ON`（或安装 OpenCV） |
| 旧的 `preview.ini` 没被读取 | 测试版只支持 `preview.toml`；旧文件需手动迁移或删除后重新保存 |
| 想复现 CLI 的同一视角/配置 | 在 GUI 中 Export config，再用 `MandelbrotExplorerCLI --config <file> -o out.mp4` |

更底层的渐进渲染状态机、增量平移/缩放占位、显示变换、HP/BLA 精度策略和组件测试见
[docs/preview.md](preview.md)；精度/深度限制见 [docs/precision.md](precision.md) 与
[docs/high-precision.md](high-precision.md)；GPU 后端细节见 [docs/gpu.md](gpu.md)。
