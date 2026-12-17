# Developer tools

These scripts are developer, packaging and benchmark helpers. CMake does not
install them, and they are not part of the application packages or the Python
wheel. Generated videos, CSVs, SVGs and PNGs belong in the ignored `artifacts/`
directory.

## Index

| File | Purpose | Notes |
|---|---|---|
| `package_linux_app.sh` | Make a staged Linux install tree self-contained (copies non-glibc libraries and sets `$ORIGIN` RUNPATHs) | Used by Linux release packaging; requires `ldd`, `objdump`, `patchelf` |
| `build_windows_installer.ps1` | Build the optional Windows NSIS installer from a staged Windows package tree | Requires NSIS 3 (`makensis.exe`); used by Windows packaging; installer is per-user and unsigned |
| `smoke_test_windows_installer.ps1` | Silently install, run `MandelbrotExplorerCLI --version` and GUI `MandelbrotExplorer --selftest`, then silently uninstall and verify cleanup | Used by Windows CI packaging; accepts an installer path |
| `changelog_section.py` | Extract the matching version's `CHANGELOG.md` section for GitHub Release notes | Used by the tag release workflow; accepts `v0.8.0` or `0.8.0` |
| `precision_table.py` | Generate the FP32/FP64 coordinate-resolution table | Writes `docs/precision.md`; `--check` validates float32 values against `mb_float32_min_step_ulps` |
| `precision_compare.py` | Compare float32 and float64 CPU renders at several zooms | Manual diagnostic, not a CI gate |
| `frame_time_chart.py` | Plot a `--frame-times` CSV as a frame-vs-render-time SVG | Python standard library only |
| `compare_frame_times.py` | Merge pure-direct, BLA, and optional SA+BLA timing CSVs into one log-scale comparison chart | Python standard library only |
| `maxiter_summary.py` | Summarize direct-vs-BLA time and speedup across several `maxiter` levels | Python standard library only |
| `build_web.ps1` | Build the Emscripten WASM core and copy the static site to `web/dist/` | Requires an activated Emscripten SDK; Windows PowerShell; core only (no HP module) |
| `build_web.sh` | Same as above for Linux/macOS/WSL, plus the optional MPFR/HP WASM module | Requires `emcc`/`emcmake` or `EMSDK`; `MANDELBROT_WEB_HP=0` skips HP |
| `build_wasm_hp_deps.sh` | Cross-compile GMP/MPFR static WASM libraries into `build/wasm-deps/prefix-wasm` | Called by `build_web.sh`; downloads source tarballs |

## Timing workflow

The CLI can record render-only time for every frame:

```bash
MandelbrotExplorerCLI ... --frame-times run.csv -o run.mp4
```

`run.csv` has `frame,zoom,render_ms` columns. It measures `generate_into`; video
encoding and pipeline overhead are excluded.

Single run chart:

```bash
python tools/frame_time_chart.py run.csv run.svg
python tools/frame_time_chart.py run.csv run.svg \
  --mark-zoom 2.3456e12 --mark-label "BLA start"
```

Pure-direct vs BLA comparison: run once with `--force-direct` (timing/debug only)
and once with the normal automatic path, then merge:

```bash
MandelbrotExplorerCLI ... --force-direct --frame-times direct.csv -o direct.mp4
MandelbrotExplorerCLI ... --frame-times auto.csv -o auto.mp4
python tools/compare_frame_times.py \
  --direct direct.csv --auto auto.csv --bla-zoom 2.3456e12 \
  --csv compare.csv --svg compare.svg
```

Three-way comparison with the series-approximation prototype (pass the SA
frame-times CSV with `--sa`; `--sa-zoom` defaults to `--bla-zoom`):

```bash
MandelbrotExplorerCLI ... --force-direct --frame-times direct.csv -o direct.mp4
MB_SERIES_APPROX=0 MandelbrotExplorerCLI ... --frame-times bla.csv -o bla.mp4
MandelbrotExplorerCLI ... --frame-times sa.csv -o sa.mp4
python tools/compare_frame_times.py \
  --direct direct.csv --auto bla.csv --sa sa.csv \
  --bla-zoom 1e14 --csv compare.csv --svg compare.svg
```

SA is enabled by default for BLA views (`MB_SERIES_APPROX=0` disables it;
`MB_SERIES_APPROX_EPS`/`MB_SERIES_APPROX_TERMS` tune or fix it).
`MB_GPU_BLA=auto|on|off` selects GPU/CPU perturbation (CLI default `auto`);
`MB_MULTI_REFERENCE=0` disables multi-reference glitch rebasing (CPU and GPU).

Multiple `maxiter` levels:

```bash
python tools/maxiter_summary.py \
  --series 2000=m2000_compare.csv \
  --series 4000=m4000_compare.csv \
  --series 8000=m8000_compare.csv \
  --csv summary.csv --svg summary.svg
```

`--bla-zoom` must be the first zoom at which the automatic run enables
perturbation/BLA. For the default `c=i` test at 1920×1080 this is
`2.345625e12` (4 ULP threshold); the corresponding first frame is 350 in the
600-frame `0.5 -> 1e20` animation.

## GPU perturbation benchmark

HP builds with a GPU backend can add a GPU perturbation row to
`strategy_benchmark` (CPU rows stay CPU; `MB_PERTURBATION_KERNEL=bla` enables
BLA/SA):

```bash
MB_BACKEND=cuda MB_PERTURBATION_KERNEL=bla \
  build/linux-gcc-hp/strategy_benchmark perf 7680 4320 10000 1 1e16 <center_x> <center_y>
```

Use `MB_SERIES_APPROX=0` to benchmark BLA without SA. `MB_BACKEND=auto` tries
CUDA then Vulkan; `MB_CUDA_DEVICE`/`MB_GPU_DEVICE` select the device. For the
CLI, `MB_GPU_BLA=auto|on|off` overrides the default GPU-vs-CPU perturbation
policy (auto expects fast FP64 and 4K/8K frames).

## Python dependencies

The three timing/chart scripts use only the Python standard library. The
precision scripts use standard Python modules and call the built library/tools
where needed. Keep chart scripts dependency-free so they can run on CI and on
minimal developer machines.
