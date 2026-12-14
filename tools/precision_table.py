#!/usr/bin/env python3
"""Generates the FP32/FP64 precision and depth tables.

The table answers: for a given center magnitude and resolution, what is the
largest zoom at which adjacent pixel coordinates are still at least N ULPs
apart? This is the *coordinate-resolution* limit. It is not a proof of
mathematical correctness: iteration rounding and chaotic boundary pixels can
reduce the usable depth further (see ``precision_compare.py``).

The float32 numbers are verified against the library's
``float32_min_step_ulps`` diagnostic by ``--check``; the same CTest can run in
CI without OpenCV or a GPU.

Examples::

    python tools/precision_table.py
    python tools/precision_table.py --section max --target-ulps 2
    python tools/precision_table.py --check --library build/.../mandelbrot_explorer.dll
"""

from __future__ import annotations

import argparse
import math
import sys
from pathlib import Path

try:
    import numpy as np
except ImportError:
    print("numpy is required for the precision table", file=sys.stderr)
    sys.exit(3)

REPO_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO_ROOT / "bindings" / "python"))

DEFAULT_CENTERS = (0.0, 0.25, 0.5, 0.75, 1.0, 10.0, 1e3, 1e6, 1e9)
DEFAULT_RESOLUTIONS = ((1280, 720), (1920, 1080), (3840, 2160))
DEFAULT_DIAGNOSTIC_ZOOMS = (1e2, 1e3, 5e3, 1e4, 2e4, 1e5, 1e6)
DEFAULT_ANIMATION_CENTER = (-0.743643887037158704752191506114774,
                            0.131825904205311970493132056385139)
ZOOM_FLOOR = 1.0
ZOOM_CAP = 1e16


def _coordinates(width: int, height: int, zoom: float, center_x: float, center_y: float,
                 dtype, exact_fma: bool):
    delta = 4.0 / max(width, height) / zoom
    offsets_x = np.arange(width, dtype=np.float64) - (width // 2)
    offsets_y = np.arange(height, dtype=np.float64) - (height // 2)
    if exact_fma:
        # The renderer uses std::fma(col - requested_width / 2, delta, center).
        xs = np.array([math.fma(float(offset), delta, center_x) for offset in offsets_x],
                      dtype=np.float64)
        ys = np.array([math.fma(float(offset), delta, center_y) for offset in offsets_y],
                      dtype=np.float64)
    else:
        xs = offsets_x * delta + center_x
        ys = offsets_y * delta + center_y
    if dtype is np.float32:
        xs = xs.astype(np.float32)
        ys = ys.astype(np.float32)
    return xs, ys


def _scan_ulps(values) -> float:
    if values.size < 2:
        return math.inf
    low = values[:-1]
    high = values[1:]
    if np.any(low == high):
        return 0.0
    lo = np.minimum(low, high)
    hi = np.maximum(low, high)
    infinity = np.array(math.inf, dtype=values.dtype)
    nxt = np.nextafter(lo, infinity)
    ulp = nxt.astype(np.float64) - lo.astype(np.float64)
    valid = ulp > 0.0
    if not np.any(valid):
        return 0.0
    with np.errstate(divide="ignore", over="ignore"):
        steps = (hi.astype(np.float64) - lo.astype(np.float64)) / ulp
    steps = steps[valid & np.isfinite(steps)]
    if steps.size == 0:
        return 0.0
    return float(np.min(steps))


def min_step_ulps(width: int, height: int, zoom: float, center_x: float, center_y: float,
                  dtype, *, exact_fma: bool = False) -> float:
    xs, ys = _coordinates(width, height, zoom, center_x, center_y, dtype, exact_fma)
    return min(_scan_ulps(xs), _scan_ulps(ys))


def max_zoom(width: int, height: int, center_x: float, center_y: float,
             dtype, target_ulps: float):
    """Returns the largest zoom with step >= target_ulps, "edge" when the view
    edge keeps the step above the target at every zoom, or None when even a
    4-unit-wide view is already below the target."""
    def value(zoom: float) -> float:
        return min_step_ulps(width, height, zoom, center_x, center_y, dtype)

    if value(ZOOM_FLOOR) < target_ulps:
        return None
    if value(ZOOM_CAP) >= target_ulps:
        return "edge"
    low, high = ZOOM_FLOOR, ZOOM_CAP
    for _ in range(60):
        middle = math.sqrt(low * high)
        if value(middle) >= target_ulps:
            low = middle
        else:
            high = middle
    return low


def _format_zoom(value) -> str:
    if value is None:
        return "< 1"
    if value == "edge":
        return "边缘限制"
    return f"{value:.2g}"


def _format_center(value: float) -> str:
    if value == 0:
        return "0"
    if value < 1:
        return f"{value:g}"
    return f"{value:.0e}" if value >= 1e3 else f"{value:g}"


def _parse_resolutions(text: str) -> list[tuple[int, int]]:
    resolutions = []
    for item in text.split(","):
        width, height = item.lower().split("x", 1)
        resolutions.append((int(width), int(height)))
    return resolutions


def print_max_table(centers, resolutions, target_ulps: float) -> None:
    print(f"### 坐标分辨率上限（相邻像素间距 ≥ {target_ulps:g} ULP）")
    print()
    print("| 中心 \\|c\\| | 精度 | " +
          " | ".join(f"{width}×{height}" for width, height in resolutions) + " |")
    print("|---:|---:|" + "---:|" * len(resolutions))
    for center in centers:
        for precision, dtype in (("f32", np.float32), ("f64", np.float64)):
            cells = []
            for width, height in resolutions:
                cells.append(_format_zoom(max_zoom(width, height, center, 0.0, dtype, target_ulps)))
            print(f"| {_format_center(center)} | {precision} | " + " | ".join(cells) + " |")
    print()
    print("说明：中心取 `(c, 0)`；`边缘限制` 表示视角边缘坐标的 ULP 随 zoom 缩小，"
          "在该分辨率下没有坐标塌缩，实际深度由迭代舍入/边界混沌决定。")


def print_diagnostics_table(zooms, width: int, height: int) -> None:
    center_x, center_y = DEFAULT_ANIMATION_CENTER
    print(f"### 默认动画中心的运行时 ULP 间距（{width}×{height}）")
    print()
    print("| zoom | f32 最小 ULP | f64 最小 ULP |")
    print("|---:|---:|---:|")
    for zoom in zooms:
        f32 = min_step_ulps(width, height, zoom, center_x, center_y, np.float32)
        f64 = min_step_ulps(width, height, zoom, center_x, center_y, np.float64)
        print(f"| {zoom:.0e} | {f32:.3g} | {f64:.3g} |")


def check(library: str | None) -> int:
    import mandelbrot_explorer as me

    if library:
        me.load_library(library)
    views = (
        (1920, 1080, 1e2, *DEFAULT_ANIMATION_CENTER),
        (1920, 1080, 1e3, *DEFAULT_ANIMATION_CENTER),
        (1920, 1080, 1e4, *DEFAULT_ANIMATION_CENTER),
        (1280, 720, 1.0, 1e3, 0.0),
        (1920, 1080, 1e3, 0.0, 0.0),
        (1920, 1080, 1e4, 0.75, 0.0),
        (3840, 2160, 1e3, 0.25, 0.0),
    )
    failures = 0
    for width, height, zoom, center_x, center_y in views:
        expected = min_step_ulps(width, height, zoom, center_x, center_y, np.float32, exact_fma=True)
        with me.Mandelbrot(width, height, max_iterations=1, precision="float32") as ctx:
            ctx.set_view(zoom, center_x, center_y)
            actual = float(ctx.float32_min_step_ulps)
        same = (expected == actual == 0.0) or math.isclose(expected, actual, rel_tol=1e-9, abs_tol=1e-12)
        status = "ok" if same else "MISMATCH"
        print(f"{status}: {width}x{height} zoom={zoom:g} center=({center_x:g},{center_y:g}) "
              f"expected={expected!r} library={actual!r}")
        if not same:
            failures += 1
    if failures:
        print(f"{failures} precision-table view(s) do not match the library", file=sys.stderr)
        return 1
    print("precision table check OK")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true",
                        help="verify the float32 values against the library")
    parser.add_argument("--library", help="path to the mandelbrot_explorer shared library")
    parser.add_argument("--section", choices=("max", "diagnostics", "both"), default="both")
    parser.add_argument("--target-ulps", type=float, default=2.0)
    parser.add_argument("--centers", help="comma-separated center magnitudes")
    parser.add_argument("--resolutions", help="comma-separated WxH list")
    parser.add_argument("--diagnostics-width", type=int, default=1920)
    parser.add_argument("--diagnostics-height", type=int, default=1080)
    args = parser.parse_args()

    if args.check:
        return check(args.library)

    centers = tuple(float(item) for item in args.centers.split(",")) if args.centers else DEFAULT_CENTERS
    resolutions = _parse_resolutions(args.resolutions) if args.resolutions else list(DEFAULT_RESOLUTIONS)

    if args.section in ("max", "both"):
        print_max_table(centers, resolutions, args.target_ulps)
    if args.section == "both":
        print()
    if args.section in ("diagnostics", "both"):
        print_diagnostics_table(DEFAULT_DIAGNOSTIC_ZOOMS, args.diagnostics_width, args.diagnostics_height)
    return 0


if __name__ == "__main__":
    sys.exit(main())
