#!/usr/bin/env python3
"""Summarize pure-direct vs BLA timing CSVs across several maxiter values.

Usage:
    python tools/maxiter_summary.py \
        --series 2000=path/to/m2000_compare.csv \
        --series 4000=path/to/m4000_compare.csv \
        --series 8000=path/to/m8000_compare.csv \
        --csv summary.csv --svg summary.svg

Each input is the merged CSV produced by tools/compare_frame_times.py
(columns frame,zoom,direct_ms,bla_ms). Two SVG panels show mean render time
(log scale) and mean/median speedup versus maxiter.
"""

from __future__ import annotations

import argparse
import csv
import math
import statistics
from pathlib import Path


def read_compare(path: Path) -> list[tuple[float, float]]:
    rows: list[tuple[float, float]] = []
    with path.open(newline="", encoding="utf-8") as handle:
        reader = csv.DictReader(handle)
        required = {"frame", "zoom", "direct_ms", "bla_ms"}
        if not reader.fieldnames or not required.issubset(reader.fieldnames):
            raise SystemExit(f"{path}: expected columns {sorted(required)}")
        for record in reader:
            if not record["bla_ms"]:
                continue
            rows.append((float(record["direct_ms"]), float(record["bla_ms"])))
    if not rows:
        raise SystemExit(f"{path}: no BLA rows")
    return rows


def log_ticks(low: float, high: float) -> list[float]:
    ticks: list[float] = []
    exponent = math.floor(math.log10(low))
    while True:
        decade = 10.0 ** exponent
        for factor in (1.0, 2.0, 5.0):
            value = factor * decade
            if low * 0.999 <= value <= high * 1.001:
                ticks.append(value)
        if decade >= high:
            break
        exponent += 1
    return ticks


def fmt(value: float) -> str:
    if value >= 10.0:
        return f"{value:g}"
    return f"{value:.3g}"


def render_svg(stats: list[dict[str, float]], title: str) -> str:
    width, height = 1280, 620
    top, bottom = 92, 78
    gap = 86
    left_panel = (78, 690)
    right_panel = (left_panel[1] + gap, width - 48)

    maxiter_values = [int(stat["maxiter"]) for stat in stats]
    direct_mean = [stat["direct_mean"] for stat in stats]
    bla_mean = [stat["bla_mean"] for stat in stats]
    speedup_mean = [stat["speedup_mean"] for stat in stats]
    speedup_median = [stat["speedup_median"] for stat in stats]

    y_max = 1.0
    candidates = [factor * 10.0 ** exponent
                  for exponent in range(0, 5) for factor in (1.0, 2.0, 5.0)]
    y_max = next(value for value in candidates
                 if value >= max(direct_mean + bla_mean) * 1.15)
    y_min = 1.0
    ticks = log_ticks(y_min, y_max)

    speed_max = max(speedup_median) * 1.1
    speed_step = next(step for step in (5, 10, 20, 25, 50, 100, 200)
                      if speed_max / step <= 8)
    speed_max = math.ceil(speed_max / speed_step) * speed_step

    def panel_x(panel: tuple[float, float], index: int) -> float:
        return panel[0] + index / (len(stats) - 1) * (panel[1] - panel[0])

    def panel_log_y(value: float) -> float:
        value = min(max(value, y_min), y_max)
        fraction = (math.log10(value) - math.log10(y_min)) / (
            math.log10(y_max) - math.log10(y_min))
        return top + (height - top - bottom) - fraction * (height - top - bottom)

    def panel_linear_y(value: float) -> float:
        return top + (height - top - bottom) - value / speed_max * (height - top - bottom)

    parts = [
        '<?xml version="1.0" encoding="UTF-8"?>',
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" '
        f'viewBox="0 0 {width} {height}" font-family="Segoe UI, Arial, sans-serif">',
        f'<rect width="{width}" height="{height}" fill="#10151c"/>',
        f'<text x="{left_panel[0]}" y="32" fill="#edf2f7" font-size="22" '
        f'font-weight="600">{title}</text>',
        f'<text x="{left_panel[0]}" y="53" fill="#9fb0c3" font-size="13">'
        f'means over the common frame range where BLA is active; render-only time</text>',
        f'<rect x="{left_panel[0]}" y="{top}" width="{left_panel[1] - left_panel[0]}" '
        f'height="{height - top - bottom}" fill="#151d27" stroke="#2d3a4a"/>',
        f'<rect x="{right_panel[0]}" y="{top}" width="{right_panel[1] - right_panel[0]}" '
        f'height="{height - top - bottom}" fill="#151d27" stroke="#2d3a4a"/>',
    ]

    # Left panel: log grid and series.
    for value in ticks:
        y = panel_log_y(value)
        parts.append(f'<line x1="{left_panel[0]}" y1="{y:.2f}" x2="{left_panel[1]}" '
                     f'y2="{y:.2f}" stroke="#243140"/>')
        parts.append(f'<text x="{left_panel[0] - 10}" y="{y + 4:.2f}" fill="#9fb0c3" '
                     f'font-size="12" text-anchor="end">{fmt(value)}</text>')
    parts.append(f'<text x="22" y="{top + (height - top - bottom) / 2:.1f}" '
                 f'fill="#cbd5e0" font-size="14" text-anchor="middle" '
                 f'transform="rotate(-90 22 {top + (height - top - bottom) / 2:.1f})">'
                 f'mean render time (ms, log)</text>')

    for index, value in enumerate(maxiter_values):
        x = panel_x(left_panel, index)
        parts.append(f'<text x="{x:.2f}" y="{height - bottom + 24}" fill="#9fb0c3" '
                     f'font-size="12" text-anchor="middle">{value}</text>')
        parts.append(f'<line x1="{x:.2f}" y1="{top}" x2="{x:.2f}" '
                     f'y2="{height - bottom}" stroke="#1d2733"/>')

    direct_points = [(panel_x(left_panel, i), panel_log_y(value))
                     for i, value in enumerate(direct_mean)]
    bla_points = [(panel_x(left_panel, i), panel_log_y(value))
                  for i, value in enumerate(bla_mean)]
    parts.append(f'<polyline points="{" ".join(f"{x:.2f},{y:.2f}" for x, y in direct_points)}" '
                 f'fill="none" stroke="#63b3ed" stroke-width="2.2"/>')
    parts.append(f'<polyline points="{" ".join(f"{x:.2f},{y:.2f}" for x, y in bla_points)}" '
                 f'fill="none" stroke="#f6ad55" stroke-width="2.2"/>')
    for points, values, color in ((direct_points, direct_mean, "#63b3ed"),
                                  (bla_points, bla_mean, "#f6ad55")):
        for (x, y), value in zip(points, values):
            parts.append(f'<circle cx="{x:.2f}" cy="{y:.2f}" r="4" fill="{color}"/>')
            parts.append(f'<text x="{x:.2f}" y="{y - 10:.2f}" fill="{color}" '
                         f'font-size="12" text-anchor="middle">{value:.1f}</text>')
    parts.append(f'<text x="{left_panel[0] + 12}" y="{top + 22}" fill="#63b3ed" '
                 f'font-size="13">pure direct f64</text>')
    parts.append(f'<text x="{left_panel[0] + 12}" y="{top + 42}" fill="#f6ad55" '
                 f'font-size="13">BLA</text>')
    parts.append(f'<text x="{(left_panel[0] + left_panel[1]) / 2:.1f}" '
                 f'y="{height - 20}" fill="#cbd5e0" font-size="14" '
                 f'text-anchor="middle">maxiter</text>')

    # Right panel: speedup.
    for value in range(0, int(speed_max) + 1, speed_step):
        y = panel_linear_y(value)
        parts.append(f'<line x1="{right_panel[0]}" y1="{y:.2f}" x2="{right_panel[1]}" '
                     f'y2="{y:.2f}" stroke="#243140"/>')
        parts.append(f'<text x="{right_panel[0] - 10}" y="{y + 4:.2f}" fill="#9fb0c3" '
                     f'font-size="12" text-anchor="end">{value}</text>')
    parts.append(f'<text x="{right_panel[0] - 44}" y="{top + (height - top - bottom) / 2:.1f}" '
                 f'fill="#cbd5e0" font-size="14" text-anchor="middle" '
                 f'transform="rotate(-90 {right_panel[0] - 44} '
                 f'{top + (height - top - bottom) / 2:.1f})">speedup (x)</text>')

    mean_points = [(panel_x(right_panel, i), panel_linear_y(value))
                   for i, value in enumerate(speedup_mean)]
    median_points = [(panel_x(right_panel, i), panel_linear_y(value))
                     for i, value in enumerate(speedup_median)]
    parts.append(f'<polyline points="{" ".join(f"{x:.2f},{y:.2f}" for x, y in mean_points)}" '
                 f'fill="none" stroke="#68d391" stroke-width="2.2"/>')
    parts.append(f'<polyline points="{" ".join(f"{x:.2f},{y:.2f}" for x, y in median_points)}" '
                 f'fill="none" stroke="#b794f4" stroke-width="2.2" stroke-dasharray="6 4"/>')
    for points, values, color in ((mean_points, speedup_mean, "#68d391"),
                                  (median_points, speedup_median, "#b794f4")):
        for (x, y), value in zip(points, values):
            parts.append(f'<circle cx="{x:.2f}" cy="{y:.2f}" r="4" fill="{color}"/>')
            parts.append(f'<text x="{x:.2f}" y="{y - 9:.2f}" fill="{color}" '
                         f'font-size="12" text-anchor="middle">{value:.1f}x</text>')
    for index, value in enumerate(maxiter_values):
        x = panel_x(right_panel, index)
        parts.append(f'<text x="{x:.2f}" y="{height - bottom + 24}" fill="#9fb0c3" '
                     f'font-size="12" text-anchor="middle">{value}</text>')
    parts.append(f'<text x="{right_panel[0] + 12}" y="{top + 22}" fill="#68d391" '
                 f'font-size="13">mean speedup</text>')
    parts.append(f'<text x="{right_panel[0] + 12}" y="{top + 42}" fill="#b794f4" '
                 f'font-size="13">median speedup</text>')
    parts.append(f'<text x="{(right_panel[0] + right_panel[1]) / 2:.1f}" '
                 f'y="{height - 20}" fill="#cbd5e0" font-size="14" '
                 f'text-anchor="middle">maxiter</text>')

    parts.append("</svg>")
    return "\n".join(parts) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--series", action="append", required=True,
                        metavar="MAXITER=CSV",
                        help="compare_frame_times.py output for one maxiter")
    parser.add_argument("--csv", type=Path, help="summary CSV output")
    parser.add_argument("--svg", type=Path, required=True, help="summary SVG output")
    args = parser.parse_args()

    stats: list[dict[str, float]] = []
    for spec in args.series:
        label, separator, path_text = spec.partition("=")
        if not separator:
            raise SystemExit(f"invalid --series {spec!r}; expected MAXITER=CSV")
        maxiter = int(label)
        rows = read_compare(Path(path_text))
        direct = [row[0] for row in rows]
        bla = [row[1] for row in rows]
        stats.append({
            "maxiter": maxiter,
            "common_frames": len(rows),
            "direct_mean": statistics.mean(direct),
            "direct_median": statistics.median(direct),
            "direct_max": max(direct),
            "bla_mean": statistics.mean(bla),
            "bla_median": statistics.median(bla),
            "bla_max": max(bla),
            "speedup_mean": statistics.mean(direct) / statistics.mean(bla),
            "speedup_median": statistics.median(direct) / statistics.median(bla),
        })
    stats.sort(key=lambda item: item["maxiter"])

    if args.csv is not None:
        with args.csv.open("w", newline="", encoding="utf-8") as handle:
            writer = csv.DictWriter(handle, fieldnames=list(stats[0]))
            writer.writeheader()
            for stat in stats:
                writer.writerow({key: (f"{value:.6f}" if isinstance(value, float)
                                       else value) for key, value in stat.items()})

    args.svg.write_text(render_svg(stats, "direct vs BLA across maxiter"),
                        encoding="utf-8")
    print(f"wrote {args.svg} ({len(stats)} maxiter levels)")
    if args.csv is not None:
        print(f"wrote {args.csv}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
