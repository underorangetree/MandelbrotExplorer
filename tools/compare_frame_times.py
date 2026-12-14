#!/usr/bin/env python3
"""Compare pure-direct and BLA per-frame render times in one log-scale SVG.

The two input CSVs are produced by two CLI runs with --frame-times:

    MandelbrotExplorer ... --force-direct --frame-times direct.csv
    MandelbrotExplorer ... --frame-times auto.csv

`auto.csv` must contain the BLA-enabled run. Frames whose zoom is at least
--bla-zoom are treated as BLA; earlier frames are left blank in the BLA series.
A merged CSV with columns frame,zoom,direct_ms,bla_ms can also be written.
"""

from __future__ import annotations

import argparse
import csv
import math
import statistics
from pathlib import Path


def read_times(path: Path) -> dict[int, tuple[float, float]]:
    result: dict[int, tuple[float, float]] = {}
    with path.open(newline="", encoding="utf-8") as handle:
        reader = csv.DictReader(handle)
        required = {"frame", "zoom", "render_ms"}
        if not reader.fieldnames or not required.issubset(reader.fieldnames):
            raise SystemExit(f"{path}: expected columns {sorted(required)}")
        for record in reader:
            frame = int(record["frame"])
            result[frame] = (float(record["zoom"]), float(record["render_ms"]))
    if not result:
        raise SystemExit(f"{path}: no data rows")
    return result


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


def render_svg(rows: list[dict[str, float | int | None]], title: str) -> str:
    width, height = 1280, 640
    left, right, top, bottom = 86, 36, 86, 74
    plot_width = width - left - right
    plot_height = height - top - bottom

    frames = [int(row["frame"]) for row in rows]
    direct = [float(row["direct_ms"]) for row in rows]
    bla = [float(row["bla_ms"]) for row in rows if row["bla_ms"] is not None]
    min_frame, max_frame = min(frames), max(frames)
    x_span = max(1, max_frame - min_frame)

    y_min = 1.0
    max_value = max(max(direct), max(bla) if bla else 1.0)
    candidates = [factor * 10.0 ** exponent
                  for exponent in range(0, 5) for factor in (1.0, 2.0, 5.0)]
    y_max = next(value for value in candidates if value >= max_value * 1.1)
    ticks = log_ticks(y_min, y_max)

    def x_pos(frame: float) -> float:
        return left + (frame - min_frame) / x_span * plot_width

    def y_pos(value: float) -> float:
        value = min(max(value, y_min), y_max)
        fraction = (math.log10(value) - math.log10(y_min)) / (
            math.log10(y_max) - math.log10(y_min))
        return top + plot_height - fraction * plot_height

    first_bla = next((int(row["frame"]) for row in rows if row["bla_ms"] is not None), None)
    common = [row for row in rows if row["bla_ms"] is not None]
    if first_bla is None or not common:
        raise SystemExit("no BLA frames at or after --bla-zoom")
    common_direct = [float(row["direct_ms"]) for row in common]
    common_bla = [float(row["bla_ms"]) for row in common if row["bla_ms"] is not None]
    direct_mean = statistics.mean(common_direct)
    bla_mean = statistics.mean(common_bla)
    speedup_mean = direct_mean / bla_mean
    speedup_median = statistics.median(common_direct) / statistics.median(common_bla)

    direct_points = " ".join(f"{x_pos(frame):.2f},{y_pos(value):.2f}"
                             for frame, value in zip(frames, direct))
    bla_points = " ".join(f"{x_pos(int(row['frame'])):.2f},{y_pos(float(row['bla_ms'])):.2f}"
                          for row in common)

    parts = [
        '<?xml version="1.0" encoding="UTF-8"?>',
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" '
        f'viewBox="0 0 {width} {height}" font-family="Segoe UI, Arial, sans-serif">',
        f'<rect width="{width}" height="{height}" fill="#10151c"/>',
        f'<text x="{left}" y="30" fill="#edf2f7" font-size="22" font-weight="600">'
        f'{title}</text>',
        f'<text x="{left}" y="50" fill="#9fb0c3" font-size="13">'
        f'frames {min_frame}..{max_frame}; BLA frames {first_bla}..{max_frame}; '
        f'common direct mean {direct_mean:.2f} ms, BLA mean {bla_mean:.2f} ms, '
        f'speedup {speedup_mean:.1f}x mean / {speedup_median:.1f}x median</text>',
        f'<text x="{left}" y="68" fill="#9fb0c3" font-size="12">'
        f'render-only time (generate_into); video encoding and pipeline overhead excluded</text>',
        f'<rect x="{left}" y="{top}" width="{plot_width}" height="{plot_height}" '
        f'fill="#151d27" stroke="#2d3a4a"/>',
    ]

    # Horizontal log grid.
    for value in ticks:
        y = y_pos(value)
        parts.append(f'<line x1="{left}" y1="{y:.2f}" x2="{left + plot_width}" '
                     f'y2="{y:.2f}" stroke="#243140" stroke-width="1"/>')
        parts.append(f'<text x="{left - 10}" y="{y + 4:.2f}" fill="#9fb0c3" '
                     f'font-size="12" text-anchor="end">{fmt(value)}</text>')

    # Vertical frame grid.
    frame = 0
    while frame <= max_frame:
        if frame >= min_frame:
            x = x_pos(frame)
            parts.append(f'<line x1="{x:.2f}" y1="{top}" x2="{x:.2f}" '
                         f'y2="{top + plot_height}" stroke="#1d2733" stroke-width="1"/>')
            parts.append(f'<text x="{x:.2f}" y="{top + plot_height + 22}" fill="#9fb0c3" '
                         f'font-size="12" text-anchor="middle">{frame}</text>')
        frame += 100

    # Common-range mean lines.
    if first_bla is not None and common:
        direct_mean_y = y_pos(direct_mean)
        bla_mean_y = y_pos(bla_mean)
        parts.append(f'<line x1="{x_pos(first_bla):.2f}" y1="{direct_mean_y:.2f}" '
                     f'x2="{x_pos(max_frame):.2f}" y2="{direct_mean_y:.2f}" '
                     f'stroke="#63b3ed" stroke-width="1" stroke-dasharray="7 5" opacity="0.65"/>')
        parts.append(f'<line x1="{x_pos(first_bla):.2f}" y1="{bla_mean_y:.2f}" '
                     f'x2="{x_pos(max_frame):.2f}" y2="{bla_mean_y:.2f}" '
                     f'stroke="#f6ad55" stroke-width="1" stroke-dasharray="7 5" opacity="0.65"/>')

    # BLA start marker.
    if first_bla is not None:
        x = x_pos(first_bla)
        bla_zoom = next(row["zoom"] for row in rows if int(row["frame"]) == first_bla)
        parts.append(f'<line x1="{x:.2f}" y1="{top}" x2="{x:.2f}" '
                     f'y2="{top + plot_height}" stroke="#f56565" stroke-width="1.5" '
                     f'stroke-dasharray="4 4"/>')
        label = f"BLA start: frame {first_bla}, zoom {fmt(float(bla_zoom))}"
        parts.append(f'<rect x="{left + 8}" y="{top + 8}" width="{max(220, 8 * len(label))}" '
                     f'height="24" rx="4" fill="#1b2632" stroke="#f56565" opacity="0.95"/>')
        parts.append(f'<text x="{left + 16}" y="{top + 25}" fill="#f56565" '
                     f'font-size="13">{label}</text>')

    # Direct and BLA lines.
    parts.append(f'<polyline points="{direct_points}" fill="none" stroke="#63b3ed" '
                 f'stroke-width="1.8" stroke-linejoin="round" stroke-linecap="round"/>')
    parts.append(f'<polyline points="{bla_points}" fill="none" stroke="#f6ad55" '
                 f'stroke-width="1.8" stroke-linejoin="round" stroke-linecap="round"/>')

    # Legend.
    legend_x, legend_y = left + plot_width - 218, top + 14
    parts.append(f'<rect x="{legend_x - 10}" y="{legend_y - 16}" width="210" height="58" '
                 f'rx="5" fill="#1b2632" opacity="0.92"/>')
    parts.append(f'<line x1="{legend_x}" y1="{legend_y}" x2="{legend_x + 30}" '
                 f'y2="{legend_y}" stroke="#63b3ed" stroke-width="2.5"/>')
    parts.append(f'<text x="{legend_x + 38}" y="{legend_y + 4}" fill="#edf2f7" '
                 f'font-size="13">pure direct f64</text>')
    parts.append(f'<line x1="{legend_x}" y1="{legend_y + 24}" x2="{legend_x + 30}" '
                 f'y2="{legend_y + 24}" stroke="#f6ad55" stroke-width="2.5"/>')
    parts.append(f'<text x="{legend_x + 38}" y="{legend_y + 28}" fill="#edf2f7" '
                 f'font-size="13">BLA (auto path)</text>')

    # Axis titles.
    parts.append(f'<text x="{left + plot_width / 2:.1f}" y="{height - 18}" '
                 f'fill="#cbd5e0" font-size="14" text-anchor="middle">frame</text>')
    parts.append(f'<text x="22" y="{top + plot_height / 2:.1f}" fill="#cbd5e0" '
                 f'font-size="14" text-anchor="middle" transform="rotate(-90 22 '
                 f'{top + plot_height / 2:.1f})">render time (ms, log scale)</text>')
    parts.append("</svg>")
    return "\n".join(parts) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--direct", type=Path, required=True, help="pure-direct frame-times CSV")
    parser.add_argument("--auto", type=Path, required=True, help="BLA-enabled frame-times CSV")
    parser.add_argument("--bla-zoom", type=float, required=True,
                        help="first zoom where the auto run uses BLA")
    parser.add_argument("--csv", type=Path, help="optional merged CSV output")
    parser.add_argument("--svg", type=Path, required=True, help="output SVG")
    args = parser.parse_args()

    direct = read_times(args.direct)
    auto = read_times(args.auto)
    frames = sorted(set(direct) & set(auto))
    if not frames:
        raise SystemExit("the two CSVs have no frames in common")

    rows: list[dict[str, float | int | None]] = []
    for frame in frames:
        zoom, direct_ms = direct[frame]
        auto_zoom, auto_ms = auto[frame]
        if abs(zoom - auto_zoom) > 1e-12 * max(1.0, abs(zoom)):
            raise SystemExit(f"frame {frame}: zoom mismatch ({zoom} != {auto_zoom})")
        bla_ms = auto_ms if zoom >= args.bla_zoom else None
        rows.append({"frame": frame, "zoom": zoom, "direct_ms": direct_ms, "bla_ms": bla_ms})

    if args.csv is not None:
        with args.csv.open("w", newline="", encoding="utf-8") as handle:
            writer = csv.writer(handle)
            writer.writerow(["frame", "zoom", "direct_ms", "bla_ms"])
            for row in rows:
                writer.writerow([row["frame"], f"{row['zoom']:.17g}",
                                 f"{row['direct_ms']:.6f}",
                                 "" if row["bla_ms"] is None else f"{row['bla_ms']:.6f}"])

    args.svg.write_text(render_svg(rows, "pure direct vs BLA — per-frame render time"),
                        encoding="utf-8")
    print(f"wrote {args.svg} ({len(rows)} frames)")
    if args.csv is not None:
        print(f"wrote {args.csv}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
