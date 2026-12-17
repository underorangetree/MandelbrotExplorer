#!/usr/bin/env python3
"""Self-test for the Python binding.

Run from a checkout or build tree, for example:

    python3 bindings/python/selftest.py --library build/<platform>-<build-method>-<modules>/libmandelbrot_explorer.so

Exits with code 3 when numpy is missing so ctest can mark it as skipped.
"""

from __future__ import annotations

import argparse
import sys
import tempfile
from pathlib import Path

try:
    import numpy as np
except ImportError:
    print("numpy is required for the self-test", file=sys.stderr)
    sys.exit(3)

import mandelbrot_explorer as me


def check(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--library", help="path to the mandelbrot shared library")
    args = parser.parse_args()
    if args.library:
        me.load_library(args.library)

    print("library version:", me.version())
    check(me.__version__ == me.version(),
          f"package version {me.__version__} does not match the library version {me.version()}")

    with me.Mandelbrot(64, 32, max_iterations=64, threads=2, kernel="scalar") as ctx:
        ctx.set_view(1.0, -0.5, 0.0)
        check(ctx.float32_min_step_ulps > 100.0, "shallow float32 step count")
        colors, iterations = ctx.render(colors=True, iterations=True)
        check(colors.shape == (32, 64, 3) and colors.dtype == np.uint8, "color shape/dtype")
        check(iterations.shape == (32, 64) and iterations.dtype == np.int32, "iteration shape/dtype")
        check(iterations[16, 32] == 64, "the view center must be inside the set")
        check(ctx.kernel_name == "scalar", "forced kernel name")
        check(ctx.storage_width >= 64, "padded storage width")
        check(ctx.precision == "float64", "default precision")
        check(ctx.backend == "cpu", "default backend")
        check(not ctx.backend_failed, "no backend failure")
        check(ctx.backend_error is None, "no backend error")
        check(ctx.device_name is None, "CPU has no device name")
        check(ctx.device == -1, "default device")
        ctx.set_device(0)
        check(ctx.device == 0, "device index is stored while the CPU is active")
        ctx.set_device(-1)
        check(ctx.device == -1, "device index can be reset")
        try:
            ctx.set_device(-2)
        except me.MandelbrotError as error:
            check(error.status == me.MB_INVALID_ARGUMENT, f"unexpected device error: {error}")
        else:
            raise AssertionError("a negative device index must be rejected")
        check(ctx.supports_fp64, "CPU supports float64")
        check(ctx.fp64_ratio == 1.0, "CPU fp64 ratio")

        try:
            ctx.set_precision("bogus")
        except ValueError:
            pass
        else:
            raise AssertionError("an unknown precision must raise ValueError")

        try:
            ctx.set_backend("bogus")
        except ValueError:
            pass
        else:
            raise AssertionError("an unknown backend must raise ValueError")

        ctx.set_precision("float32")
        ctx.set_backend("auto")
        check(ctx.backend in {"cpu", "vulkan", "cuda"}, "auto backend resolves")
        ctx.set_backend("cpu")
        check(ctx.backend == "cpu", "backend can be switched back")

        for name in ("cuda", "vulkan"):
            try:
                ctx.set_backend(name)
            except me.MandelbrotError as error:
                check(error.status == me.MB_GPU_UNAVAILABLE,
                      f"unexpected backend error for {name}: {error}")
            else:
                check(ctx.backend == name, f"{name} backend active")
                check(ctx.device_name is not None, f"{name} device name")
                check(ctx.device >= 0, f"{name} device index")
                ctx.set_device(0)
                check(ctx.device == 0, f"{name} device index can be selected")
                ctx.render()
                ctx.set_backend("cpu")
        ctx.set_precision("float64")

        padded_colors = np.zeros((32, ctx.storage_width, 3), dtype=np.uint8)
        padded_iterations = np.zeros((32, ctx.storage_width), dtype=np.int32)
        ctx.render_into(padded_colors, padded_iterations)
        check(np.array_equal(padded_colors[:, :64], colors), "render_into colors")
        check(np.array_equal(padded_iterations[:, :64], iterations), "render_into iterations")

        ctx.set_pixel_order("rgb")
        rgb = ctx.render()
        check(np.array_equal(rgb[..., 0], colors[..., 2]), "rgb red channel")
        check(np.array_equal(rgb[..., 2], colors[..., 0]), "rgb blue channel")
        ctx.set_pixel_order("bgr")

        # Parameter errors surface as Python exceptions.
        try:
            ctx.set_kernel("bogus")
        except me.MandelbrotError:
            pass
        else:
            raise AssertionError("an unknown kernel must raise MandelbrotError")

        try:
            ctx.set_pixel_order("bogus")
        except ValueError:
            pass
        else:
            raise AssertionError("an unknown pixel order must raise ValueError")

        try:
            ctx.render(colors=False, iterations=False)
        except ValueError:
            pass
        else:
            raise AssertionError("rendering without outputs must raise ValueError")

        with tempfile.TemporaryDirectory() as directory:
            bmp = Path(directory) / "frame.bmp"
            ppm = Path(directory) / "frame.ppm"
            ctx.write_image(bmp)
            ctx.write_image(ppm, format="pnm")
            check(bmp.read_bytes()[:2] == b"BM", "bmp magic")
            check(ppm.read_bytes()[:2] == b"P6", "pnm magic")

        one_shot = me.render_frame(64, 32, max_iterations=64, threads=2, zoom=1.0,
                                           center=(-0.5, 0.0), kernel="scalar", backend="cpu",
                                           device=0)
        check(np.array_equal(one_shot, colors), "one-shot API matches the context API")

        ctx.set_precision("float32")
        check(ctx.precision == "float32", "precision setter")
        fast_colors, fast_iterations = ctx.render(colors=True, iterations=True)
        check(fast_iterations[16, 32] == 64, "the float32 view center must be inside the set")
        one_shot_fast = me.render_frame(64, 32, max_iterations=64, threads=2, zoom=1.0,
                                                center=(-0.5, 0.0), kernel="scalar",
                                                precision="float32")
        check(np.array_equal(one_shot_fast, fast_colors),
              "float32 one-shot API matches the context API")
        ctx.set_precision("float64")
        check(ctx.precision == "float64", "precision can be switched back")

        # Color configuration: builtins, custom stops, smoothing, interior color.
        check(ctx.palette == "blackbody", "default palette")
        check(ctx.palette_stops == "", "default palette stops")
        check(ctx.palette_cycle == 0, "default palette cycle")
        check(ctx.smooth_color is False, "smooth color defaults off")
        check(ctx.interior_color == "#000000", "default interior color")
        ctx.set_palette_stops("#000000@0,#ff0000@0.25,#ffffff@1")
        check(ctx.palette == "custom", "palette stops select custom palette")
        check(ctx.palette_stops == "#000000@0,#FF0000@0.25,#FFFFFF@1",
              "canonical palette stops")
        ctx.set_palette_cycle(16)
        check(ctx.palette_cycle == 16, "palette cycle setter")
        ctx.set_smooth_color(True)
        check(ctx.smooth_color is True, "smooth color setter")
        ctx.set_interior_color("#102030")
        check(ctx.interior_color == "#102030", "interior color setter")
        ctx.set_view(1.0, -0.5, 0.0)
        colored = ctx.render()
        check(tuple(int(v) for v in colored[16, 32]) == (0x30, 0x20, 0x10),
              "interior pixel uses interior color in BGR order")
        one_shot_colored = me.render_frame(
            64, 32, max_iterations=64, threads=2, zoom=1.0, center=(-0.5, 0.0),
            kernel="scalar", backend="cpu", palette="custom",
            palette_stops="#000000@0,#ff0000@0.25,#ffffff@1",
            palette_cycle=16, smooth_color=True, interior_color="#102030")
        check(np.array_equal(colored, one_shot_colored),
              "one-shot color parameters match the context API")
        try:
            ctx.set_palette_stops("bad")
        except me.MandelbrotError:
            pass
        else:
            raise AssertionError("invalid palette stops must raise MandelbrotError")
        try:
            ctx.set_interior_color("nope")
        except ValueError:
            pass
        else:
            raise AssertionError("invalid interior color must raise ValueError")
        ctx.set_palette("blackbody")
        ctx.set_palette_cycle(0)
        ctx.set_smooth_color(False)
        ctx.set_interior_color("#000000")

    # Video export uses the optional mandelbrot_explorer_video library.
    try:
        me.write_video("unused.mp4", 64, 64, easing="bounce")
    except ValueError:
        pass
    else:
        raise AssertionError("an unknown easing must raise ValueError")
    with tempfile.TemporaryDirectory() as directory:
        clip = Path(directory) / "clip.mp4"
        still = Path(directory) / "still.mp4"
        try:
            me.write_video(clip, 160, 120, max_iterations=32, threads=2,
                                   fps=5.0, duration=1.0, kernel="scalar",
                                   center=(-0.5, 0.0), start_zoom=1.0, end_zoom=2.0,
                                   easing="linear", palette="custom",
                                   palette_stops="#000000@0,#ff0000@0.25,#ffffff@1",
                                   palette_cycle=16, smooth_color=True,
                                   interior_color="#102030", device=0)
            me.write_video(still, 64, 64, max_iterations=16, threads=1,
                                   fps=1.0, duration=1.0, start_zoom=1.5, end_zoom=1.5,
                                   precision="float32")
        except FileNotFoundError as error:
            print("mandelbrot_explorer_video not available:", error)
            return 3
        except me.VideoError as error:
            print("no usable video backend:", error)
            return 3
        check(clip.exists() and clip.stat().st_size > 0, "video file was written")
        check(still.exists() and still.stat().st_size > 0, "static view video was written")

    try:
        me.Mandelbrot(0, 0, 0)
    except me.MandelbrotError as error:
        check("width" in str(error), "error message mentions the invalid argument")
    else:
        raise AssertionError("invalid dimensions must raise MandelbrotError")

    print("python binding self-test OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
