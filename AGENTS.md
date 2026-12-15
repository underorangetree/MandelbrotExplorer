# AGENTS.md

Guidance for coding agents working in this repository.

## Project
MandelbrotExplorer generates Mandelbrot set zoom animations and exports MP4, written in C++20 with OpenCV.
A single executable with runtime-dispatched SIMD (scalar / AVX2 / NEON) and multithreaded rendering.

## Requirements
- C++20 compiler (GCC 13+ / Clang 17+ / MSVC 2019+; `<format>` needs a recent standard library)
- CMake >= 3.23
- OpenCV 4.x (`core`, `videoio`)
- Optional: vcpkg (the Windows presets use it to provide OpenCV)
- Optional GPU backend: Vulkan 1.2 headers + loader (`vulkan-headers`, `vulkan-loader` in vcpkg)
- Optional CUDA backend: NVIDIA CUDA Toolkit (nvcc) at build time; runtime uses only the NVIDIA driver
- Optional high-precision deep zoom: Boost.Multiprecision headers + MPFR/GMP
  (vcpkg: `boost-multiprecision mpfr`; Linux: `libboost-dev libmpfr-dev libgmp-dev`;
  macOS: `brew install boost mpfr gmp`)

## Build and test
Prefer the CMake presets in `CMakePresets.json`.

Windows (MSVC + vcpkg; `VCPKG_ROOT` must be set):
```
cmake --preset windows-msvc-vs2026
cmake --build --preset windows-msvc-vs2026-release
ctest --test-dir build/windows-msvc-vs2026 -C Release --output-on-failure
```

Add `-DMANDELBROT_EXPLORER_WITH_GPU=ON` to the configure step to build the optional Vulkan backend; the CLI then links it. Add `-DMANDELBROT_EXPLORER_WITH_CUDA=ON` for the optional CUDA backend (requires CUDA Toolkit/nvcc; the kernel is embedded as PTX and the driver API is loaded dynamically). Vulkan/CUDA tests and `cli_vulkan`/`cli_cuda` skip when no device/backend is available.

Add `-DMANDELBROT_EXPLORER_WITH_HP=ON` for high-precision center/reference-orbit support
(Boost.Multiprecision `mpfr_float` + MPFR/GMP). It builds a separate
`mandelbrot_explorer_hp` static library linked only into the CLI and the
`high_precision` test; the core and C ABI stay free of MPFR/GMP runtime
dependencies. The CLI accepts full decimal `--center` strings and uses a
reference orbit plus AVX2 (scalar fallback) CPU perturbation when float64 pixel
spacing drops below 4 ULP.

Linux (system OpenCV):
```
cmake --preset linux-gcc
cmake --build --preset linux-gcc-release
ctest --test-dir build/linux-gcc --output-on-failure
```

macOS (Homebrew):
```
cmake --preset macos-brew
cmake --build --preset macos-brew-release
```

Other presets: `windows-msvc-ninja` (hardcodes `cl`; run it from a Visual Studio developer command prompt), `windows-mingw-gcc`, `windows-mingw-clang`.
With the Visual Studio generator, `cmake --build` needs `--config Release` (or use the matching `*-release` build preset).

RelWithDebInfo builds (optimized + symbols, e.g. for profiling) have their own presets: use
`cmake --build --preset windows-msvc-vs2026-relwithdebinfo` for VS generators, or configure
the matching `*-relwithdebinfo` configure preset first for Ninja/Linux/macOS
(`cmake --preset linux-gcc-relwithdebinfo && cmake --build --preset linux-gcc-relwithdebinfo`).

`-DMANDELBROT_EXPLORER_WITH_VIDEO=OFF` builds only the dependency-free core library and C ABI (used by the Python wheel workflow, and usable where OpenCV is unavailable).

Before handing off, make sure the build succeeds and `ctest` passes. `cli_small_render` is skipped (exit code 3) when no usable video backend is available, and `cli_vulkan`/`cli_cuda`/`gpu_backend` are skipped (exit codes 6/6/3) without the corresponding GPU backend; that is expected.

## Layout
- `src/main.cpp` - entry point (`run()` plus top-level exception handling), progress output, and the render->encode pipeline (a small frame-buffer pool feeding a writer thread).
- `src/Mandelbrot.{h,cpp}` - shared framework: allocation, validation, coordinate precomputation, color map, scheduling, cancellation, and `generate_frame(FrameTargets)` for zero-copy rendering into caller-owned color (BGR/RGB) and int32 iteration buffers. It is OpenCV-free.
- `include/mandelbrot_explorer/mandelbrot_explorer.h` + `src/MandelbrotC.cpp` - C ABI (`mb_*`) shared library target `mandelbrot_explorer` for FFI callers (Python ctypes, P/Invoke, ...): contexts plus a one-shot `mb_render_frame` parameter API, color (BGR/RGB) and int32 iteration outputs, dependency-free BMP/PNM image writing, cancellation. Handles are opaque, errors are status codes, exceptions never cross the boundary.
- `src/MandelbrotOpenCV.h` - optional OpenCV adapters (`generate_mat`, `generate_into_mat`) used by the app, tests and benchmark.
- `include/mandelbrot_explorer/video.h` + `src/MandelbrotVideoC.cpp` - OpenCV-based video export shared library `mandelbrot_explorer_video` (`mb_write_video` with the app's animation); the core `mandelbrot` library stays dependency-free.
- `src/ViewSequence.h` / `src/VideoCodec.h` - parameterized zoom animation (`ZoomAnimation`: center + start/end zoom, cubic ease, per-frame base derived from the frame count) and codec name -> fourcc mapping used by the app, the benchmark and the video API. The animation also keeps the default center as full-precision decimal text for deep zooms.
- `src/HighPrecision.{h,cpp}` - optional Boost.Multiprecision `mpfr_float` (MPFR/GMP) reference-orbit generation; CLI-only. `src/ReferenceOrbit.h` is the plain double-array orbit consumed by the core perturbation path.
- `cmake/MandelbrotExplorerConfig.cmake.in` - package config template; the install exports `MandelbrotExplorer::mandelbrot_explorer` and (with video) `MandelbrotExplorer::mandelbrot_explorer_video` for `find_package`.
- `bindings/python/` - ctypes + numpy binding for the C ABI (`selftest.py` is registered as the `python_binding` ctest when a Python interpreter is found); `pyproject.toml`, `stage_libraries.py` and `retag_wheel.py` bundle the native library into platform-tagged wheels; `manylinux_build.sh` builds the Linux wheel inside the manylinux image and `check_version.py` guards releases against version mismatches.
- `tools/precision_table.py` – generates the FP32/FP64 precision/depth table; `--check` validates its float32 values against `mb_float32_min_step_ulps` (manual check, not a CI gate). `tools/precision_compare.py` – manual f32-vs-f64 boundary-difference script; `tools/frame_time_chart.py` – renders a frame-vs-render-time SVG from `--frame-times` CSV output; `tools/compare_frame_times.py` – merges pure-direct, BLA, and optional SA+BLA (`--sa`) timing CSVs into one log-scale comparison chart; `tools/maxiter_summary.py` – summarizes direct/BLA time and speedup across several maxiter levels. `strategy_benchmark` (HP builds) accepts `MB_BACKEND` to add a GPU perturbation row and prints auto-SA skip/terms.
- `src/MandelbrotKernel.{h,cpp}` - `RowContext`, kernel declarations, runtime `select_kernel()`.
- `src/RenderBackend.h` - optional non-CPU frame backend interface (`FrameJob`/`RenderBackend`, `device_index()`, `tile_rows()`); `Mandelbrot::generate_frame` slices a frame into row bands when a backend asks for it.
- `src/BackendSelection.h` - shared backend factory/selection (`BackendChoice`, CUDA-before-Vulkan for `gpu`/`auto`), used by the C ABI and video API.
- `src/VulkanBackend.{h,cpp}` - optional Vulkan compute backend (device selection, device-local buffers + staging readback, float64/float32 direct pipelines, BLA perturbation pipeline, FP64 microbenchmark). Built only with `MANDELBROT_EXPLORER_WITH_GPU=ON`.
- `shaders/` - GLSL compute shaders and `embed_spirv.py`; `src/VulkanShaderData.h` is the checked-in SPIR-V (regenerate with the `vulkan_shaders` target after editing shaders).
- `src/CudaBackend.{h,cpp}` + `src/CudaKernel.cu` - optional CUDA backend (driver API loaded dynamically, PTX compiled at build time and embedded via `cmake/embed_cuda_ptx.cmake`, pinned readback, direct + BLA kernels). Built only with `MANDELBROT_EXPLORER_WITH_CUDA=ON`; no cudart runtime dependency.
- `src/MandelbrotKernel_{scalar,avx2,avx512,neon}.cpp` - per-architecture inner-loop kernels; each exposes a float64 and a float32 entry point.
- `src/MandelbrotPerturbation.cpp` - scalar perturbation row implementation, scalar BLA row kernel and fallback for reference orbits that escape before max_iterations; `src/MandelbrotPerturbation_avx2.cpp` - AVX2 perturbation and BLA rows (four double lanes); `src/MandelbrotPerturbation_avx512.cpp` - AVX-512 BLA row (eight lanes, opt-in); `src/MandelbrotPerturbation_neon.cpp` - NEON BLA row (two lanes, AArch64). `src/BlaTable.{h,cpp}` builds the bivariate-linear approximation table; `src/SeriesApproximation.{h,cpp}` builds fixed/automatic polynomial series approximations; `src/SeriesApproximationGpu.h` is the 136-byte SA layout shared with the Vulkan shader and CUDA kernel.
- `src/ThreadPool.{h,cpp}` - thread pool.
- `src/CommandLine.{h,cpp}` - CLI parsing and `RenderConfig`.
- `src/MandelbrotLimits.h` - single source of truth for dimension/iteration bounds.
- `src/ExitStatus.h` - process exit codes.
- `tests/mandelbrot_tests.cpp` - unit and CLI tests; `tests/benchmark.cpp` - benchmark; `tests/c_api_smoke.c` - C ABI smoke test; `tests/high_precision_tests.cpp` - HP center/orbit/perturbation/SA tests including auto SA rebuild and per-kernel SA consistency (only with `MANDELBROT_EXPLORER_WITH_HP=ON`); `tests/strategy_benchmark.cpp` - manual direct f64/f32 vs perturbation/BLA/SA accuracy/performance comparison with optional `MB_BACKEND` GPU row (HP builds); `tests/gpu_tests.cpp` - GPU/CPU output consistency test for Vulkan and CUDA direct frames plus Vulkan/CUDA BLA and BLA+SA (skips backends that are unavailable).

## Conventions and gotchas
- Comments are in English; identifiers use `lower_snake_case`; 4-space indentation; `#pragma once` in headers; keep the return-type style of the file you are editing.
- Architecture kernels: only `MandelbrotKernel_avx2.cpp` and `MandelbrotPerturbation_avx2.cpp` are compiled with `/arch:AVX2` (MSVC) or `-mavx2 -mfma` (GCC/Clang), only `MandelbrotKernel_avx512.cpp` and `MandelbrotPerturbation_avx512.cpp` with `/arch:AVX512` or `-mavx512f`, and `MandelbrotKernel_neon.cpp`/`MandelbrotPerturbation_neon.cpp` are AArch64 baseline. Every other translation unit stays on the baseline instruction set. The kernel files have no `#if` guards; CMake decides which ones are compiled.
- Runtime dispatch: when changing kernels or adding an architecture, update the CPU detection and `KernelSelection` in `MandelbrotKernel.cpp`. `KernelSelection` carries both the float64 and float32 entry points of the selected kernel.
- The scalar kernel is a bit-exact reference: `MandelbrotKernel_scalar.cpp` must mirror the SIMD kernels operation for operation (same `std::fma` usage, same association, same `< 4.0` escape test) in both precisions, otherwise `test_kernel_matches_scalar` / `test_float32_kernels_match_scalar` fail.
- The Vulkan shader mirrors the same recurrence and FMA order. GPU and CPU currently match bit-for-bit on tested devices, but `tests/gpu_tests.cpp` allows a small boundary-pixel tolerance for other drivers/vendors. The GPU backend requires Vulkan 1.2 + `storageBuffer8BitAccess`, uses device-local buffers with a staging upload/download path, and falls back to CPU whenever `RenderBackend::render` returns false. The separate `mandelbrot_bla.comp` pipeline consumes the flattened `BlaTable` CSR arrays and the reference orbit; `tests/gpu_tests.cpp` compares it against the CPU scalar BLA kernel, including tiled bands. Software Vulkan (lavapipe) is excluded from default device selection; set `MB_GPU_ALLOW_SOFTWARE=1` for CI/diagnostics.
- GPU policy: `--backend auto`/`gpu` tries CUDA first then Vulkan; `cuda`/`vulkan` are explicit. The CLI default is `auto` (GPU when usable, CPU fallback); the C ABI/Python default is `cpu`. `auto` measures the FP64/FP32 ratio for float64 and falls back to CPU below 1/8; explicit GPU float64 warns but proceeds. GPU perturbation auto policy (CLI `MB_GPU_BLA=auto` default) picks GPU only for fast FP64 (ratio >= 1/4) and 4K/8K frames; `--gpu-bla`/`MB_GPU_BLA=on` forces GPU, `off` disables. RTX 5060 Laptop (FP64/FP32 0.0556) stays CPU at 1080p/4K/8K in all tested views. `MANDELBROT_EXPLORER_WITH_GPU`/`MANDELBROT_EXPLORER_WITH_CUDA` default OFF. The same policy is exposed through `mb_set_backend`/`mb_render_params.backend`/`mb_video_params.backend` and Python `backend=`; C ABI GPU failures return `MB_GPU_UNAVAILABLE`.
- Device selection: `--device`/`mb_set_device`/Python `device=` pass a 0-based index to `create_backend(..., device_index)`; `-1` uses `MB_GPU_DEVICE`/`MB_CUDA_DEVICE` then the discrete-GPU heuristic. Backends expose `device_index()`; changing it while a GPU backend is active recreates the backend.
- VRAM tiling: `RenderBackend::tile_rows(width, height)` may return a band smaller than the frame; `Mandelbrot::generate_frame` slices `i_data`, color and iteration pointers per band and calls `render()` once per band. The BLA path calls `render_perturbation()` per band with the same `first_row`/`frame_height` centering; Vulkan BLA allocates buffers for the full frame height and reuses them for trailing bands. A failed band disables the backend and re-renders the whole frame on the CPU. Vulkan/CUDA size direct bands from their device-memory budget.
- Backend failure: when `RenderBackend::render` returns false, `Mandelbrot` records `last_error()`, sets `backend_failed()`, disables the backend for subsequent frames (CPU fallback) until `set_backend` is called again. A failed `render_perturbation()` only sets `perturbation_backend_failed()` and falls back to the CPU BLA kernels; direct GPU frames remain available. The CLI warns once; the C ABI exposes `mb_backend_failed`/`mb_backend_error` and Python exposes the matching properties. Do not re-attempt a failed backend path on every frame.
- CUDA: the kernel is compiled to PTX at build time (`nvcc -ptx -arch=compute_75`, configurable via `MANDELBROT_CUDA_PTX_ARCH`) and embedded by `cmake/embed_cuda_ptx.cmake`; `CudaBackend.cpp` loads the CUDA Driver API dynamically and must not link cudart. Runtime needs only the NVIDIA driver. Bump the PTX arch if a future toolkit drops the default target.
- float32 coordinate accuracy is limited by the ULP at the coordinate magnitude, not by the pixel delta alone: `setView` computes coordinates in double and rounds once to float, and `float32_min_step_ulps()` reports the actual adjacent-coordinate spacing (0 = collapsed, <2 = severe quantization). The CLI uses it to warn at the tightest animation view; `mb_float32_min_step_ulps`/Python `float32_min_step_ulps` expose the same diagnostic. Do not replace this with a fixed zoom threshold.
- Perturbation kernels: `render_row_perturbation_scalar` is the reference; the AVX2/AVX-512/NEON BLA rows must mirror its operation order and must pass the exact iteration-count comparison in `high_precision_tests.cpp`. SIMD perturbation only handles a reference orbit that covers max_iterations; earlier escape falls back to the scalar path (including tail columns). `Mandelbrot::set_perturbation_kernel`/`MB_PERTURBATION_KERNEL=scalar|avx2|bla|bla-scalar|bla-avx2|bla-avx512|bla-neon` are diagnostic/benchmark overrides; `--kernel` controls the direct kernels, not the perturbation kernel. The CLI automatically selects `bla` when maxiter >= 256, the reference orbit is not escaped, and the BLA table has a usable skip; on x86 `bla` picks the AVX2 BLA kernel, on AArch64 it picks NEON, otherwise scalar. AVX-512 BLA is opt-in (`bla-avx512`) because an eight-lane group is more conservative about committing blocks; `bla-scalar` forces the scalar reference. All BLA kernels fall back to scalar for early-escaping references.
- BLA/glitch: `BlaTable` entries are valid for `|z| < radius` and are built with `c_max = 3/zoom` and epsilon 1e-4; lookup uses the longest valid block and refines normally if the block result escapes. The AVX2/AVX-512/NEON BLA kernels keep 4/8/2 lanes on one shared reference index and only commit a block when every active lane is inside its radius and no lane escapes; rejected blocks take a regular perturbation step, and glitched groups are re-rendered by the scalar BLA kernel, so iteration counts match the scalar BLA kernel pixel for pixel on the tested interior and boundary views. The BLA kernel detects Pauldelbrot glitches (`|Z+z|^2 < 1e-8 |Z|^2`); CPU scalar BLA retries glitched pixels from iteration 0 with `PerturbationRowContext.secondary_orbits` (primary center + 4 corner references generated by `compute_reference_orbit_set`; `Mandelbrot::set_reference_orbits`, `MB_MULTI_REFERENCE=0` disables) and falls back to direct double only if all references fail. SIMD BLA glitch groups re-enter scalar BLA; GPU BLA uses only the primary reference (Mandelbrot disables GPU perturbation when secondary references are present). Keep BLA optional/auto-gated: it can be much faster than direct for long interior views; boundary performance depends on `maxiter` and on how many pixels stay block-valid, and SIMD BLA/perturbation require the reference orbit to cover `max_iterations` (an early-escaping reference falls back to the scalar path, so such timings are not BLA measurements). Vulkan has `mandelbrot_bla.comp` and CUDA has `mandelbrot_bla_f64`, both using flattened `BlaTable` entries/offsets, the reference orbit, and optional SA data; both fall back to CPU BLA on failure. GPU perturbation auto policy (`MB_GPU_BLA=auto`, CLI default) is in `GpuPolicy.h`: auto picks GPU only when `measure_fp64_ratio() >= 0.25` and the frame is 4K/8K (slow consumer FP64 stays CPU); `--gpu-bla`/`MB_GPU_BLA=on` force GPU, `off` disables. RTX 5060 Laptop (FP64 ratio 0.0556) is still CPU-faster at 1080p/4K/8K in all tested views.
- Series approximation (SA): `SeriesApproximation.{h,cpp}` computes polynomial coefficients of `w_n` in `delta c`; `build_auto_series_approximation` tries 4..8 terms, picks the largest skip satisfying a `c_max` tail bound, and uses the fewest terms for that skip. CLI/benchmark enable auto SA by default when BLA is active (`MB_SERIES_APPROX=0|off|false` disables; `MB_SERIES_APPROX_EPS` default 1e-8; `MB_SERIES_APPROX_TERMS` fixes terms). `Mandelbrot::set_auto_series_approximation` builds/refreshes the approximation per view in `generate_frame` keyed by `c_max = 3/zoom` (rebuilds when `radius < c_max`; `set_reference_orbit`/`set_bla_table` reset it). Scalar and AVX2/AVX-512/NEON BLA rows evaluate Horner (no FMA contraction; `SeriesApproximation.cpp` has `-ffp-contract=off`) then continue BLA; the SIMD rows process 4/8/2 lanes and fall back to the scalar BLA row for the group when any lane fails `|Z_skip + w|^2 < 4` (including non-finite) so those pixels restart from 0. Vulkan/CUDA GPU BLA upload `SeriesApproximationGpu` (136 bytes, binding 7 / CUDA buffer) and evaluate SA before the BLA loop with double `__d*_rn` ops to mirror the scalar order. `skip >= max(32, maxiter/16)` avoids using SA on short boundary views.
- High-precision deep zoom: `--center` keeps the original decimal text; `HighPrecision.cpp` computes the reference orbit \(Z_0=0, Z_{n+1}=Z_n^2+C\) at MPFR bits chosen from the deepest view (`high_precision_bits`) around the **full parsed center** and rounds each `Z_n` to double for `Mandelbrot`. Pixel perturbed offsets are just the in-view `(col/row) * delta` (legacy `center_low` fields stay zero in `PerturbationRowContext`/`PerturbationFrameJob`); `ReferenceOrbit` keeps `center_high_*` and diagnostic `center_residual_*`. This avoids losing tiny pixel offsets in a ~`1e-17` center residual beyond `1e30`; `high_precision_tests` verifies a `1e35` Misiurewicz boundary view pixel-for-pixel against MPFR (`strategy_benchmark` also checked at `1e45`). Center strings need enough decimal digits for the target zoom; MPFR bits are clamped to `[64, 4096]`. `float64_min_step_ulps()` selects the perturbation path below `--perturbation-threshold` ULP (default 4, range 1..1e9); a perturbed frame first tries the backend's `render_perturbation()` when GPU perturbation is forced (`--gpu-bla`/`MB_GPU_BLA=on`) or selected by the auto policy (`GpuPolicy.h`), then falls back to the CPU BLA/AVX2/scalar double-offset kernel (with optional SA). Glitch pixels retry with up to 4 secondary references (CPU scalar BLA) before falling back to direct double; GPU multi-reference/early-escape fallback remains unfinished. The reference orbit starts at `Z_0 = 0` (not the center) so iteration counts match the direct kernels. `--end-zoom` is capped at `1e300` and `animation_zoom` falls back to log-space interpolation only beyond the normal ratio range.
- High-precision is optional: `MANDELBROT_EXPLORER_WITH_HP` defaults OFF and only the CLI/tests link `mandelbrot_explorer_hp`; the C ABI and Python wheel must remain MPFR-free. Do not add `<boost/multiprecision/mpfr.hpp>` to core headers. The HP test is registered only when the option is ON; it checks reference-orbit values/escape behavior and compares perturbation with the direct f64 path.
- Width padding and cropping: the framework pads the width to a multiple of 32 (the widest kernel block is 16 columns for float64 and 32 columns for AVX-512 float32, so 32 stays a safe multiple); `generate()` returns an ROI cropped to the requested width (possibly a non-continuous `cv::Mat`; the video writer handles `step`).
- Frame buffers: `generate_into(buffer, stride)` needs a BGR8 buffer with `height` rows of at least `storage_width() * 3` bytes (stride in bytes); the OpenCV adapter (`MandelbrotOpenCV.h`) validates `CV_8UC3` targets. `main.cpp` rotates a small pool so the writer thread can encode one frame while the next is being rendered, and never reuses a buffer before its frame has been consumed.
- Validation: both the CLI and the `Mandelbrot` constructor validate inputs; invalid constructor arguments throw `std::invalid_argument` rather than calling `std::exit`.
- Exit codes: `ExitStatus` is used both as the process exit code and as the CLI tests' `SKIP_RETURN_CODE` (3 when no video backend is available, 6 when an explicitly requested GPU backend is unavailable).
- Timing uses `steady_clock`; `elapsed`/`total_elapsed` can be 0, so guard divisions.
- Signals: `sigint_flag` is `volatile std::sig_atomic_t`; the handler must not perform I/O.
- Python packaging: the version in `bindings/python/mandelbrot_explorer/__init__.py` (`__version__`) must match `PROJECT_VERSION`; `selftest.py` verifies it against the loaded library, and wheel jobs stage the native library with `bindings/python/stage_libraries.py`. Linux/Windows release wheels are built with `MANDELBROT_EXPLORER_WITH_GPU=ON` (manylinux bundles the Vulkan loader through auditwheel; Windows stages `vulkan-1.dll` with `--vulkan`); macOS wheels stay CPU-only.
- Windows installs: the `base-vcpkg` preset sets `X_VCPKG_APPLOCAL_DEPS_INSTALL=ON`, so `cmake --install` copies the OpenCV runtime and its third-party DLLs next to the executable.
- `mb_video_params` appends optional fields after the 0.6.0 layout: read each group only when `struct_size` covers that group (compare against `offsetof(..., field) + sizeof(field)`, not against the current `sizeof`), and treat `start_zoom <= 0` (default 0.8) / `end_zoom <= 0` (default depth) as "use the default". `mb_render_params` needs the same treatment: because the 0.6.0 struct had tail padding on 64-bit, appended fields must be pushed past it using the explicit `reserved0`/`reserved1` fields so an old caller's uninitialized padding is never read. The same applies to the appended `precision`/`backend` fields of both structs; keep this rule when appending future fields.

## CI
- `.github/workflows/cmake-linux.yml` - Linux x64 and ARM64 x gcc/clang (build + ctest), plus ASan/UBSan and a coverage report (gcovr; no hard line gate).
- `.github/workflows/cmake-windows.yml` - Windows MSVC (OpenCV installed via choco).
- `.github/workflows/cmake-macos.yml` - macOS arm64 (Homebrew OpenCV, `macos-brew` preset).
- `.github/workflows/gpu.yml` - optional GPU backends: Vulkan built and tested against Mesa lavapipe (software Vulkan, including `gpu_tests` and a benchmark smoke), plus a CUDA compile/C ABI job in the NVIDIA CUDA devel container (no GPU attached; GPU tests skip). CI has **no real GPU**: device-lost handling, real CUDA execution, real drivers and performance baselines are manual/self-hosted checks; do not add jobs that assume a GPU.
- `.github/workflows/python-wheels.yml` - Linux (manylinux container)/Windows/macOS wheels on tags or manually; attaches them to the GitHub release and publishes to PyPI (Trusted Publishing) for `v*` tags. Linux/Windows wheels are built with `MANDELBROT_EXPLORER_WITH_GPU=ON`: manylinux bundles the Vulkan loader via auditwheel and Windows bundles `vulkan-1.dll` through `stage_libraries.py --vulkan`; macOS wheels stay CPU-only. `manylinux_build.sh` installs `vulkan-devel`/`vulkan-loader` and verifies the linked/bundled loader.
- CI packaging: platform workflows upload GPU-enabled (Vulkan) `package-*` artifacts on `main` pushes (not PRs); the Python-wheels workflow builds GPU-enabled (Vulkan, macOS MoltenVK) packages on `v*` tags and attaches them to the Release. All app package jobs also enable `MANDELBROT_EXPLORER_WITH_HP=ON` (Boost.Multiprecision `mpfr_float` + MPFR/GMP): Linux bundles the libraries through `package_linux_app.sh`, Windows copies the vcpkg DLLs, macOS requires Homebrew `mpfr`/`gmp`. Its `publish` job depends on `release`, so a packaging/asset failure blocks PyPI. Release notes are auto-generated only when the release is first created; manual edits (e.g. from `CHANGELOG.md`) survive asset re-uploads. See `packaging/README.md`.

## Docs
- `README.md` is user-facing; keep it in sync when CLI behavior changes.
- `docs/c-api.md` - C ABI tutorial (Chinese, user-facing); keep it in sync with the headers.
- `docs/precision.md` - FP32/FP64 precision/depth table; regenerate it with `tools/precision_table.py` when the coordinate formula changes.
- `docs/high-precision.md` - high-precision center/reference-orbit/perturbation design, dependencies, limitations, and the 0.8 roadmap for glitch handling/series approximation.
- `CHANGELOG.md` - user-facing release notes (Keep a Changelog); add entries when releasing.
- `ROADMAP.md` - the plan to 1.0; update the current-status section and release checklists when a version ships.
- `LICENSE` - MIT.
