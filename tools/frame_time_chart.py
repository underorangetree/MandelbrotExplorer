#!/usr/bin/env python3
"""Render a frame-vs-render-time SVG chart from --frame-times CSV output.

Usage:
    python tools/frame_time_chart.py frame_times.csv [chart.svg]

The input CSV is written by the CLI as:
    frame,zoom,render_ms
    0,0.5,12.345
    ...
"""

from __future__ import annotations

import argparse
import csv
import math
import sys
from pathlib import Path


def nice_step(span: float, target_ticks: int) -> float:
    if span <= 0.0 or target_ticks <= 0:
        return 1.0
    raw = span / target_ticks
    exponent = math.floor(math.log10(raw))
    magnitude = 10.0 ** exponent
    for factor in (1.0, 2.0, 5.0, 10.0):
        step = factor * magnitude
        if span / step <= target_ticks:
            return step
    return 10.0 * magnitude


def fmt_tick(value: float) -> str:
    if value == 0.0:
        return "0"
    if abs(value) >= 1000.0 or abs(value) < 0.01:
        return f"{value:.3g}"
    return f"{value:g}"


def load(path: Path) -> list[tuple[int, float, float]]:
    rows: list[tuple[int, float, float]] = []
    with path.open(newline="", encoding="utf-8") as handle:
        reader = csv.DictReader(handle)
        required = {"frame", "zoom", "render_ms"}
        if not reader.fieldnames or not required.issubset(reader.fieldnames):
            raise SystemExit(f"{path}: expected columns {sorted(required)}")
        for record in reader:
            try:
                rows.append((int(record["frame"]), float(record["zoom"]),
                             float(record["render_ms"])))
            except (KeyError, TypeError, ValueError) as error:
                raise SystemExit(f"{path}: invalid row {record!r}: {error}") from error
    if not rows:
        raise SystemExit(f"{path}: no data rows")
    return rows


def render_svg(rows: list[tuple[int, float, float]], title: str,
               mark_frame: int | None = None, mark_zoom: float | None = None,
               mark_label: str = "") -> str:
    width, height = 1280, 640
    left, right, top, bottom = 86, 36, 64, 74
    plot_width = width - left - right
    plot_height = height - top - bottom

    frames = [row[0] for row in rows]
    times = [row[2] for row in rows]
    zooms = [row[1] for row in rows]
    min_frame, max_frame = min(frames), max(frames)
    x_span = max(1, max_frame - min_frame)
    max_time = max(times)
    y_max = max_time * 1.12 if max_time > 0.0 else 1.0
    y_step = nice_step(y_max, 8)
    y_max = math.ceil(y_max / y_step) * y_step
    x_step = nice_step(float(x_span), 10)
    x_start = math.floor(min_frame / x_step) * x_step

    def x_pos(frame: int) -> float:
        return left + (frame - min_frame) / x_span * plot_width

    def y_pos(milliseconds: float) -> float:
        return top + plot_height - milliseconds / y_max * plot_height

    mean = sum(times) / len(times)
    total = sum(times)
    points = " ".join(f"{x_pos(frame):.2f},{y_pos(time):.2f}"
                      for frame, _, time in rows)

    parts: list[str] = [
        '<?xml version="1.0" encoding="UTF-8"?>',
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" '
        f'viewBox="0 0 {width} {height}" font-family="Segoe UI, Arial, sans-serif">',
        f'<rect width="{width}" height="{height}" fill="#10151c"/>',
        f'<text x="{left}" y="32" fill="#edf2f7" font-size="22" font-weight="600">'
        f'{title}</text>',
        f'<text x="{left}" y="52" fill="#9fb0c3" font-size="13">'
        f'frames {min_frame}..{max_frame}, zoom {fmt_tick(min(zooms))}..{fmt_tick(max(zooms))}, '
        f'mean {mean:.3f} ms, max {max_time:.3f} ms, total {total / 1000.0:.3f} s</text>',
        f'<rect x="{left}" y="{top}" width="{plot_width}" height="{plot_height}" '
        f'fill="#151d27" stroke="#2d3a4a"/>',
    ]

    # Horizontal grid and y labels.
    value = 0.0
    while value <= y_max + 1e-9:
        y = y_pos(value)
        parts.append(f'<line x1="{left}" y1="{y:.2f}" x2="{left + plot_width}" '
                     f'y2="{y:.2f}" stroke="#243140" stroke-width="1"/>')
        parts.append(f'<text x="{left - 10}" y="{y + 4:.2f}" fill="#9fb0c3" '
                     f'font-size="12" text-anchor="end">{fmt_tick(value)}</text>')
        value += y_step

    # Vertical grid and x labels.
    frame = x_start
    while frame <= max_frame + 1e-9:
        if frame >= min_frame:
            x = x_pos(frame)
            parts.append(f'<line x1="{x:.2f}" y1="{top}" x2="{x:.2f}" '
                         f'y2="{top + plot_height}" stroke="#1d2733" stroke-width="1"/>')
            parts.append(f'<text x="{x:.2f}" y="{top + plot_height + 22}" fill="#9fb0c3" '
                         f'font-size="12" text-anchor="middle">{frame}</text>')
        frame += x_step

    # Mean line.
    mean_y = y_pos(mean)
    parts.append(f'<line x1="{left}" y1="{mean_y:.2f}" x2="{left + plot_width}" '
                 f'y2="{mean_y:.2f}" stroke="#f6ad55" stroke-width="1.2" '
                 f'stroke-dasharray="7 5" opacity="0.9"/>')
    parts.append(f'<text x="{left + plot_width - 4}" y="{mean_y - 6:.2f}" '
                 f'fill="#f6ad55" font-size="12" text-anchor="end">mean</text>')

    # Optional marker (for example, the first frame that uses BLA).
    if mark_frame is not None:
        mark_x = x_pos(mark_frame)
        parts.append(f'<line x1="{mark_x:.2f}" y1="{top}" x2="{mark_x:.2f}" '
                     f'y2="{top + plot_height}" stroke="#f56565" stroke-width="1.5" '
                     f'stroke-dasharray="4 4"/>')
        label = f"{mark_label or 'marker'}: frame {mark_frame}"
        if mark_zoom is not None:
            label += f", zoom {fmt_tick(mark_zoom)}"
        parts.append(f'<rect x="{left + 8}" y="{top + 8}" width="{max(220, 8 * len(label))}" '
                     f'height="24" rx="4" fill="#1b2632" stroke="#f56565" opacity="0.95"/>')
        parts.append(f'<text x="{left + 16}" y="{top + 25}" fill="#f56565" '
                     f'font-size="13">{label}</text>')

    # Render time polyline.
    parts.append(f'<polyline points="{points}" fill="none" stroke="#63b3ed" '
                 f'stroke-width="1.6" stroke-linejoin="round" stroke-linecap="round"/>')

    # Axis titles.
    parts.append(f'<text x="{left + plot_width / 2:.1f}" y="{height - 18}" '
                 f'fill="#cbd5e0" font-size="14" text-anchor="middle">frame</text>')
    parts.append(f'<text x="22" y="{top + plot_height / 2:.1f}" fill="#cbd5e0" '
                 f'font-size="14" text-anchor="middle" transform="rotate(-90 22 '
                 f'{top + plot_height / 2:.1f})">render time (ms)</text>')
    parts.append("</svg>")
    return "\n".join(parts) + "\n"


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(
        description="Render a frame-vs-render-time SVG chart from --frame-times CSV output.")
    parser.add_argument("input", type=Path, help="frame_times CSV")
    parser.add_argument("output", nargs="?", type=Path, help="output SVG (default: input.svg)")
    parser.add_argument("--mark-zoom", type=float,
                        help="draw a vertical marker at the first frame whose zoom is at least this value")
    parser.add_argument("--mark-label", default="marker",
                        help="label for --mark-zoom (default: marker)")
    args = parser.parse_args(argv[1:])

    input_path: Path = args.input
    output_path: Path = args.output if args.output is not None else input_path.with_suffix(".svg")
    rows = load(input_path)
    mark_frame = None
    if args.mark_zoom is not None:
        mark_frame = next((frame for frame, zoom, _ in rows if zoom >= args.mark_zoom), None)
        if mark_frame is None:
            print(f"warning: no frame reaches zoom {args.mark_zoom:g}", file=sys.stderr)
    output_path.write_text(
        render_svg(rows, input_path.name, mark_frame, args.mark_zoom, args.mark_label),
        encoding="utf-8")
    print(f"wrote {output_path} ({len(rows)} frames)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
