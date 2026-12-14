# Developer tools

These scripts are developer/benchmark helpers. CMake does not install them, and
they are not part of the application packages or the Python wheel. Generated
videos, CSVs, SVGs and PNGs belong in the ignored `artifacts/` directory.

## Index

| File | Purpose | Notes |
|---|---|---|
| `package_linux_app.sh` | Make a staged Linux install tree self-contained (copies non-glibc libraries and sets `$ORIGIN` RUNPATHs) | Used by Linux release packaging; requires `ldd`, `objdump`, `patchelf` |
| `precision_table.py` | Generate the FP32/FP64 coordinate-resolution table | Writes `docs/precision.md`; `--check` validates float32 values against `mb_float32_min_step_ulps` |
| `precision_compare.py` | Compare float32 and float64 CPU renders at several zooms | Manual diagnostic, not a CI gate |
| `frame_time_chart.py` | Plot a `--frame-times` CSV as a frame-vs-render-time SVG | Python standard library only |
| `compare_frame_times.py` | Merge pure-direct, BLA, and optional SA+BLA timing CSVs into one log-scale comparison chart | Python standard library only |
| `maxiter_summary.py` | Summarize direct-vs-BLA time and speedup across several `maxiter` levels | Python standard library only |

## Timing workflow

The CLI can record render-only time for every frame:

```bash
MandelbrotExplorer ... --frame-times run.csv -o run.mp4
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
MandelbrotExplorer ... --force-direct --frame-times direct.csv -o direct.mp4
MandelbrotExplorer ... --frame-times auto.csv -o auto.mp4
python tools/compare_frame_times.py \
  --direct direct.csv --auto auto.csv --bla-zoom 2.3456e12 \
  --csv compare.csv --svg compare.svg
```

Three-way comparison with the series-approximation prototype (pass the SA
frame-times CSV with `--sa`; `--sa-zoom` defaults to `--bla-zoom`):

```bash
MandelbrotExplorer ... --force-direct --frame-times direct.csv -o direct.mp4
MandelbrotExplorer ... --frame-times bla.csv -o bla.mp4
MB_SERIES_APPROX=1 MB_SERIES_APPROX_EPS=1e-8 \
  MandelbrotExplorer ... --frame-times sa.csv -o sa.mp4
python tools/compare_frame_times.py \
  --direct direct.csv --auto bla.csv --sa sa.csv \
  --bla-zoom 1e14 --csv compare.csv --svg compare.svg
```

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

## Python dependencies

The three timing/chart scripts use only the Python standard library. The
precision scripts use standard Python modules and call the built library/tools
where needed. Keep chart scripts dependency-free so they can run on CI and on
minimal developer machines.
