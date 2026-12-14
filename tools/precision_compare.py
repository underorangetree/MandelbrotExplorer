#!/usr/bin/env python3
"""Compares float32 and float64 CPU renders to validate the depth table.

Reports, per zoom:
  diff_frac    fraction of pixels whose escape iteration differs
  serious_frac fraction where one precision is inside the set and the other is not
  max_abs_diff maximum absolute iteration difference
  boundary_avg average difference on float64 boundary pixels (0 < iter < maxiter)

The float64 render is the reference within the coordinate limit; this script is
a manual/benchmark check, not a CI gate. Example::

    python tools/precision_compare.py --width 640 --height 360 --max-iterations 1000
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

try:
    import numpy as np
except ImportError:
    print("numpy is required for the precision comparison", file=sys.stderr)
    sys.exit(3)

REPO_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO_ROOT / "bindings" / "python"))

DEFAULT_CENTER = (-0.743643887037158704752191506114774,
                  0.131825904205311970493132056385139)
DEFAULT_ZOOMS = (1e2, 1e3, 5e3, 1e4, 2e4, 5e4, 1e5, 1e6)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--width", type=int, default=640)
    parser.add_argument("--height", type=int, default=360)
    parser.add_argument("--max-iterations", type=int, default=1000)
    parser.add_argument("--threads", type=int, default=2)
    parser.add_argument("--center", help="center X,Y (default: the animation center)")
    parser.add_argument("--zooms", help="comma-separated zoom values")
    parser.add_argument("--library", help="path to the mandelbrot_explorer shared library")
    args = parser.parse_args()

    import mandelbrot_explorer as me

    if args.library:
        me.load_library(args.library)
    if args.center:
        center_x, center_y = (float(item) for item in args.center.split(","))
    else:
        center_x, center_y = DEFAULT_CENTER
    zooms = [float(item) for item in args.zooms.split(",")] if args.zooms else DEFAULT_ZOOMS

    print(f"### float32 vs float64 实测差异（{args.width}×{args.height}，"
          f"maxiter {args.max_iterations}）")
    print()
    print("| zoom | diff_frac | serious_frac | max \\|Δiter\\| | boundary_avg |")
    print("|---:|---:|---:|---:|---:|")
    with me.Mandelbrot(args.width, args.height, max_iterations=args.max_iterations,
                       threads=args.threads) as ctx:
        for zoom in zooms:
            ctx.set_precision("float64")
            ctx.set_view(zoom, center_x, center_y)
            iterations64 = ctx.render(colors=False, iterations=True)
            ctx.set_precision("float32")
            ctx.set_view(zoom, center_x, center_y)
            iterations32 = ctx.render(colors=False, iterations=True)

            diff = iterations32 != iterations64
            diff_frac = float(np.count_nonzero(diff)) / diff.size
            serious = (iterations64 == args.max_iterations) != (iterations32 == args.max_iterations)
            serious_frac = float(np.count_nonzero(serious)) / serious.size
            delta = np.abs(iterations32.astype(np.int64) - iterations64.astype(np.int64))
            boundary = (iterations64 > 0) & (iterations64 < args.max_iterations)
            boundary_avg = float(delta[boundary].mean()) if np.any(boundary) else 0.0
            print(f"| {zoom:.0e} | {diff_frac:.3%} | {serious_frac:.3%} | "
                  f"{int(delta.max())} | {boundary_avg:.3g} |")
    print()
    print("说明：`serious_frac` 统计一边在集合内（iter == maxiter）、另一边逃逸的像素；"
          "边界像素的 ±1 迭代差通常可以接受，大面积 serious 差异才是精度不足。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
