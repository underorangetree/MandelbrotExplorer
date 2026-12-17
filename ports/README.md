# vcpkg overlay port

`ports/mandelbrot-explorer/` is an overlay port for building and consuming
MandelbrotExplorer through vcpkg. It points at the released GitHub tag matching
`vcpkg.json` (`version` + `v${VERSION}`); when a new release is tagged, update
`version` and the `vcpkg_from_github` `SHA512` in `portfile.cmake`.

Note: `portfile.cmake` applies a compatibility replacement for v0.8.0's exported
target include directory (the next tagged release fixes it in `CMakeLists.txt`);
remove that replacement when the port is bumped past 0.8.0.

## Install locally

From PowerShell:

```powershell
vcpkg install mandelbrot-explorer:x64-windows `
    --overlay-ports="D:\Source\MandelbrotExplorer\ports" --clean-after-build
```

Features map to the CMake options:

| Feature | CMake option | Contents |
| --- | --- | --- |
| (default) | `MANDELBROT_EXPLORER_WITH_VIDEO=OFF` + all optional modules off | Dependency-free `MandelbrotExplorer::mandelbrot_explorer` C ABI library |
| `video` | `MANDELBROT_EXPLORER_WITH_VIDEO=ON` | `MandelbrotExplorer::mandelbrot_explorer_video` and `MandelbrotExplorerCLI` |
| `gpu` | `MANDELBROT_EXPLORER_WITH_GPU=ON` | Optional Vulkan compute backend |
| `hp` | `MANDELBROT_EXPLORER_WITH_HP=ON` | Optional Boost.Multiprecision + MPFR/GMP high-precision path |
| `gui` | `MANDELBROT_EXPLORER_WITH_GUI=ON` | Optional GLFW + Dear ImGui `MandelbrotExplorer` window |

Example with the video library/CLI:

```powershell
vcpkg install "mandelbrot-explorer[video]:x64-windows" `
    --overlay-ports="D:\Source\MandelbrotExplorer\ports" --clean-after-build
```

Additional features can be combined, for example
`"mandelbrot-explorer[video,gpu,hp]:x64-windows"` or
`"mandelbrot-explorer[video,gui]:x64-windows"`.

The port currently targets dynamic-linkage desktop triplets (`!static`,
`!uwp`, Windows/Linux/macOS). CUDA is intentionally not a vcpkg feature because
it needs the NVIDIA CUDA Toolkit/nvcc; build from source with
`-DMANDELBROT_EXPLORER_WITH_CUDA=ON` when needed.

## Consume from a CMake project

With a manifest project, add the dependency to `vcpkg.json`:

```json
{
  "name": "my-app",
  "version-string": "0.1.0",
  "dependencies": [
    "mandelbrot-explorer[video]"
  ]
}
```

Then configure with vcpkg and `--overlay-ports`, or add an overlay path to
`vcpkg-configuration.json`:

```json
{
  "overlay-ports": [
    "../MandelbrotExplorer/ports"
  ]
}
```

Consumer CMake:

```cmake
find_package(MandelbrotExplorer CONFIG REQUIRED)
target_link_libraries(app PRIVATE MandelbrotExplorer::mandelbrot_explorer)
# With the video feature:
# target_link_libraries(app PRIVATE MandelbrotExplorer::mandelbrot_explorer_video)
```

## Submitting to upstream vcpkg

For the official `microsoft/vcpkg` registry, copy
`ports/mandelbrot-explorer/` into `ports/mandelbrot-explorer/` in a fork of
`microsoft/vcpkg`, run `vcpkg x-add-version mandelbrot-explorer`, and open a PR
with the generated `versions/m-/mandelbrot-explorer.json` and
`versions/baseline.json` changes.
