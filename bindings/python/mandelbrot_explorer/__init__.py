"""Python binding for the MandelbrotExplorer C ABI.

The binding is a thin, dependency-light wrapper around the shared library
(``mandelbrot_explorer.dll`` / ``libmandelbrot_explorer.so`` / ``libmandelbrot_explorer.dylib``) and only
needs numpy for the array helpers (``render``/``render_into``). Rendering is
zero-copy: the library writes straight into numpy buffers, and the returned
arrays are views cropped to the requested width.

Typical use::

    import mandelbrot_explorer as me

    with me.Mandelbrot(1280, 720, max_iterations=1000) as m:
        m.set_view(4.0, -0.743643887037158704752191506114774,
                   0.131825904205311970493132056385139)
        colors, iterations = m.render(colors=True, iterations=True)

The library is located through ``load_library(path)``, the
``MANDELBROT_EXPLORER_LIBRARY`` environment variable, the package directory, the
repository build tree or the system search path, in that order. Video export
(``write_video``) uses the optional OpenCV-based ``mandelbrot_explorer_video`` library,
located the same way through ``load_video_library``/``MANDELBROT_EXPLORER_VIDEO_LIBRARY``.
"""

from __future__ import annotations

import ctypes
import os
import sys
import warnings
from ctypes import POINTER, c_char_p, c_double, c_int, c_int32, c_size_t, c_ubyte, c_void_p
from pathlib import Path

try:  # numpy is optional; only the array helpers need it
    import numpy as _np
except ImportError:  # pragma: no cover - exercised on minimal installs
    _np = None

# Kept in sync with the CMake project version; the self-test verifies that it
# matches the version reported by the loaded shared library.
__version__ = "0.8.0"

__all__ = [
    "Mandelbrot",
    "MandelbrotError",
    "VideoError",
    "load_library",
    "load_video_library",
    "render_frame",
    "render_image",
    "version",
    "write_video",
]

MB_OK = 0
MB_INVALID_ARGUMENT = 1
MB_INTERNAL_ERROR = 2
MB_CANCELLED = 3
MB_VIDEO_ERROR = 4
MB_GPU_UNAVAILABLE = 5

_STATUS_NAMES = {
    MB_OK: "MB_OK",
    MB_INVALID_ARGUMENT: "MB_INVALID_ARGUMENT",
    MB_INTERNAL_ERROR: "MB_INTERNAL_ERROR",
    MB_CANCELLED: "MB_CANCELLED",
    MB_VIDEO_ERROR: "MB_VIDEO_ERROR",
    MB_GPU_UNAVAILABLE: "MB_GPU_UNAVAILABLE",
}

_PIXEL_ORDERS = {"bgr": 0, "rgb": 1}
_IMAGE_FORMATS = {"bmp": 0, "pnm": 1, "ppm": 1}
_PRECISIONS = {"float64": 0, "double": 0, "float32": 1, "single": 1}
_BACKENDS = {"cpu": 0, "gpu": 1, "vulkan": 2, "cuda": 3, "auto": 4}

# Mirrors the animation defaults in src/ViewSequence.h; the binding fills the
# optional view fields of mb_video_params explicitly so unset parameters keep
# the same values as the C library.
_ANIMATION_CENTER = (-0.743643887037158704752191506114774, 0.131825904205311970493132056385139)
_ANIMATION_START_ZOOM = 0.8

_CORE_LIBRARY_NAMES = ("mandelbrot_explorer.dll", "libmandelbrot_explorer.so", "libmandelbrot_explorer.dylib")
_CORE_PATTERNS = ("build/*/Release/mandelbrot_explorer.dll", "build/*/mandelbrot_explorer.dll",
                  "build/*/libmandelbrot_explorer.so*", "build/libmandelbrot_explorer.so*",
                  "build/*/libmandelbrot_explorer.dylib")
_VIDEO_LIBRARY_NAMES = ("mandelbrot_explorer_video.dll", "libmandelbrot_explorer_video.so", "libmandelbrot_explorer_video.dylib")
_VIDEO_PATTERNS = ("build/*/Release/mandelbrot_explorer_video.dll", "build/*/mandelbrot_explorer_video.dll",
                   "build/*/libmandelbrot_explorer_video.so*", "build/libmandelbrot_explorer_video.so*",
                   "build/*/libmandelbrot_explorer_video.dylib")


class MandelbrotError(RuntimeError):
    """Raised when the C API reports a failure."""

    def __init__(self, status: int, message: str) -> None:
        self.status = status
        self.message = message
        super().__init__(f"{_STATUS_NAMES.get(status, status)}: {message}")


class _RenderParams(ctypes.Structure):
    _fields_ = [
        ("struct_size", c_size_t),
        ("width", c_int),
        ("height", c_int),
        ("max_iterations", c_int),
        ("threads", c_int),
        ("zoom", c_double),
        ("center_x", c_double),
        ("center_y", c_double),
        ("kernel", c_char_p),
        ("pixel_order", c_int),
        ("reserved0", c_int),
        ("precision", c_int),
        ("reserved1", c_int),
        ("backend", c_int),
        ("reserved2", c_int),
        ("device", c_int),
        ("reserved3", c_int),
        ("palette", c_char_p),
        ("palette_stops", c_char_p),
        ("palette_cycle", c_int),
        ("smooth_color", c_int),
        ("interior_color", c_int),
    ]


_library: ctypes.CDLL | None = None
_library_path: str | None = None


def _search_candidates(explicit: str | None, env_var: str,
                       names: tuple[str, ...], patterns: tuple[str, ...]) -> list[str]:
    candidates: list[str] = []
    if explicit:
        candidates.append(explicit)
    from_env = os.environ.get(env_var)
    if from_env:
        candidates.append(from_env)
    package_dir = Path(__file__).resolve().parent
    candidates.extend(str(package_dir / name) for name in names)
    # Repository build tree (handy when running from a checkout).
    repo = package_dir.parents[2]
    for pattern in patterns:
        candidates.extend(str(path) for path in sorted(repo.glob(pattern)))
    candidates.extend(names)
    return candidates


def load_library(path: str | None = None) -> str:
    """Loads the shared library (once) and returns its resolved path.

    Pass ``path`` to override the search; otherwise the ``MANDELBROT_EXPLORER_LIBRARY``
    environment variable, the package directory, the repository build tree and
    the system search path are tried in order.
    """
    global _library, _library_path
    if _library is not None:
        if path is None or Path(path).resolve() == Path(_library_path or "").resolve():
            return _library_path or ""
    candidates = _search_candidates(path, "MANDELBROT_EXPLORER_LIBRARY", _CORE_LIBRARY_NAMES, _CORE_PATTERNS)
    errors: list[str] = []
    for candidate in candidates:
        if candidate in _CORE_LIBRARY_NAMES or Path(candidate).exists():
            try:
                library = ctypes.CDLL(candidate)
            except OSError as error:  # pragma: no cover - platform dependent
                errors.append(f"{candidate}: {error}")
                continue
            _configure(library)
            _library = library
            _library_path = candidate
            return candidate
    raise FileNotFoundError(
        "could not locate the mandelbrot_explorer shared library; build the `mandelbrot` "
        "target or set MANDELBROT_EXPLORER_LIBRARY. Tried: " + ", ".join(candidates)
        + (("; errors: " + "; ".join(errors)) if errors else "")
    )


def _configure(library: ctypes.CDLL) -> None:
    library.mb_version.restype = c_char_p
    library.mb_last_error.restype = c_char_p
    library.mb_create.restype = c_void_p
    library.mb_create.argtypes = [c_int, c_int, c_int, c_int]
    library.mb_destroy.argtypes = [c_void_p]
    library.mb_width.argtypes = [c_void_p]
    library.mb_height.argtypes = [c_void_p]
    library.mb_storage_width.argtypes = [c_void_p]
    library.mb_thread_count.argtypes = [c_void_p]
    library.mb_kernel_name.argtypes = [c_void_p]
    library.mb_kernel_name.restype = c_char_p
    library.mb_set_view.argtypes = [c_void_p, c_double, c_double, c_double]
    library.mb_set_kernel.argtypes = [c_void_p, c_char_p]
    library.mb_set_precision.argtypes = [c_void_p, c_int]
    library.mb_get_precision.argtypes = [c_void_p]
    library.mb_get_precision.restype = c_int
    library.mb_set_backend.argtypes = [c_void_p, c_int]
    library.mb_get_backend.argtypes = [c_void_p]
    library.mb_get_backend.restype = c_int
    library.mb_set_device.argtypes = [c_void_p, c_int]
    library.mb_get_device.argtypes = [c_void_p]
    library.mb_get_device.restype = c_int
    library.mb_backend_name.argtypes = [c_void_p]
    library.mb_backend_name.restype = c_char_p
    library.mb_backend_failed.argtypes = [c_void_p]
    library.mb_backend_failed.restype = c_int
    library.mb_backend_error.argtypes = [c_void_p]
    library.mb_backend_error.restype = c_char_p
    library.mb_device_name.argtypes = [c_void_p]
    library.mb_device_name.restype = c_char_p
    library.mb_supports_fp64.argtypes = [c_void_p]
    library.mb_supports_fp64.restype = c_int
    library.mb_fp64_ratio.argtypes = [c_void_p]
    library.mb_fp64_ratio.restype = c_double
    library.mb_float32_min_step_ulps.argtypes = [c_void_p]
    library.mb_float32_min_step_ulps.restype = c_double
    library.mb_set_pixel_order.argtypes = [c_void_p, c_int]
    library.mb_set_palette.argtypes = [c_void_p, c_char_p]
    library.mb_palette.argtypes = [c_void_p]
    library.mb_palette.restype = c_char_p
    library.mb_set_palette_stops.argtypes = [c_void_p, c_char_p]
    library.mb_palette_stops.argtypes = [c_void_p]
    library.mb_palette_stops.restype = c_char_p
    library.mb_set_palette_cycle.argtypes = [c_void_p, c_int]
    library.mb_palette_cycle.argtypes = [c_void_p]
    library.mb_palette_cycle.restype = c_int
    library.mb_set_smooth_color.argtypes = [c_void_p, c_int]
    library.mb_smooth_color.argtypes = [c_void_p]
    library.mb_smooth_color.restype = c_int
    library.mb_set_interior_color.argtypes = [c_void_p, c_int]
    library.mb_interior_color.argtypes = [c_void_p]
    library.mb_interior_color.restype = c_int
    library.mb_render.argtypes = [c_void_p]
    library.mb_render_into.argtypes = [c_void_p, POINTER(c_ubyte), c_size_t]
    library.mb_render_outputs.argtypes = [c_void_p, POINTER(c_ubyte), c_size_t,
                                          POINTER(c_int32), c_size_t]
    library.mb_write_image.argtypes = [c_void_p, c_char_p, c_int]
    library.mb_render_frame.argtypes = [POINTER(_RenderParams), POINTER(c_ubyte), c_size_t,
                                        POINTER(c_int32), c_size_t]
    library.mb_render_image.argtypes = [POINTER(_RenderParams), c_char_p, c_int]
    library.mb_cancel.argtypes = [c_void_p]


def _lib() -> ctypes.CDLL:
    if _library is None:
        load_library()
    assert _library is not None
    return _library


def _error_message() -> str:
    message = _lib().mb_last_error()
    return message.decode("utf-8", "replace") if message else "unknown error"


def _check(status: int) -> None:
    if status != MB_OK:
        raise MandelbrotError(status, _error_message())


# -- optional video library --------------------------------------------------

class VideoError(MandelbrotError):
    """Raised when no usable video encoder is available."""


class _VideoParams(ctypes.Structure):
    _fields_ = [
        ("struct_size", c_size_t),
        ("width", c_int),
        ("height", c_int),
        ("max_iterations", c_int),
        ("threads", c_int),
        ("fps", c_double),
        ("duration_seconds", c_double),
        ("kernel", c_char_p),
        ("pixel_order", c_int),
        ("codec", c_char_p),
        ("quality", c_int),
        ("center_x", c_double),
        ("center_y", c_double),
        ("start_zoom", c_double),
        ("end_zoom", c_double),
        ("precision", c_int),
        ("reserved1", c_int),
        ("backend", c_int),
        ("reserved2", c_int),
        ("device", c_int),
        ("reserved3", c_int),
        ("easing", c_int),
        ("reserved4", c_int),
        ("palette", c_char_p),
        ("palette_stops", c_char_p),
        ("palette_cycle", c_int),
        ("smooth_color", c_int),
        ("interior_color", c_int),
    ]


_video_library: ctypes.CDLL | None = None
_video_library_path: str | None = None


def load_video_library(path: str | None = None) -> str:
    """Loads the optional OpenCV-based ``mandelbrot_explorer_video`` shared library.

    Needed by :func:`write_video`; searches the same places as
    :func:`load_library`, with ``MANDELBROT_EXPLORER_VIDEO_LIBRARY`` as the override.
    Raises :class:`FileNotFoundError` when the library is not built.
    """
    global _video_library, _video_library_path
    if _video_library is not None:
        if path is None or Path(path).resolve() == Path(_video_library_path or "").resolve():
            return _video_library_path or ""
    candidates = _search_candidates(path, "MANDELBROT_EXPLORER_VIDEO_LIBRARY",
                                    _VIDEO_LIBRARY_NAMES, _VIDEO_PATTERNS)
    errors: list[str] = []
    for candidate in candidates:
        if candidate in _VIDEO_LIBRARY_NAMES or Path(candidate).exists():
            try:
                library = ctypes.CDLL(candidate)
            except OSError as error:  # pragma: no cover - platform dependent
                errors.append(f"{candidate}: {error}")
                continue
            library.mb_write_video.restype = c_int
            library.mb_write_video.argtypes = [POINTER(_VideoParams), c_char_p]
            library.mb_video_last_error.restype = c_char_p
            _video_library = library
            _video_library_path = candidate
            return candidate
    raise FileNotFoundError(
        "could not locate the mandelbrot_explorer_video shared library; build the "
        "`mandelbrot_explorer_video` target or set MANDELBROT_EXPLORER_VIDEO_LIBRARY. Tried: "
        + ", ".join(candidates)
        + (("; errors: " + "; ".join(errors)) if errors else "")
    )


def _lib_video() -> ctypes.CDLL:
    if _video_library is None:
        load_video_library()
    assert _video_library is not None
    return _video_library


def _video_error_message() -> str:
    message = _lib_video().mb_video_last_error()
    return message.decode("utf-8", "replace") if message else "unknown error"


def _check_video(status: int) -> None:
    if status == MB_OK:
        return
    if status == MB_VIDEO_ERROR:
        raise VideoError(status, _video_error_message())
    raise MandelbrotError(status, _video_error_message())


def _pixel_order_value(name: str) -> int:
    try:
        return _PIXEL_ORDERS[name.lower()]
    except KeyError:
        raise ValueError(f"pixel_order must be one of {sorted(_PIXEL_ORDERS)}, got {name!r}") from None


def _image_format_value(name: str) -> int:
    try:
        return _IMAGE_FORMATS[name.lower()]
    except KeyError:
        raise ValueError(f"format must be one of {sorted(_IMAGE_FORMATS)}, got {name!r}") from None


def _precision_value(name: str) -> int:
    try:
        return _PRECISIONS[name.lower()]
    except KeyError:
        raise ValueError(f"precision must be one of {sorted(_PRECISIONS)}, got {name!r}") from None


def _backend_value(name: str) -> int:
    try:
        return _BACKENDS[name.lower()]
    except KeyError:
        raise ValueError(f"backend must be one of {sorted(_BACKENDS)}, got {name!r}") from None


def _easing_value(name: str) -> int:
    values = {"smoothstep": 0, "linear": 1}
    try:
        return values[name.lower()]
    except KeyError:
        raise ValueError(f"easing must be one of {sorted(values)}, got {name!r}") from None


def _color_value(value: str | int) -> int:
    if isinstance(value, int):
        if 0 <= value <= 0xFFFFFF:
            return value
        raise ValueError(f"color must be in 0x000000..0xFFFFFF, got {value!r}")
    text = str(value).strip()
    if text.startswith("#"):
        text = text[1:]
    if len(text) != 6:
        raise ValueError(f"color must be #RRGGBB, got {value!r}")
    try:
        return int(text, 16)
    except ValueError:
        raise ValueError(f"color must be #RRGGBB, got {value!r}") from None


def _color_text(value: int) -> str:
    return f"#{value & 0xFFFFFF:06X}"


def version() -> str:
    """Version of the loaded shared library, e.g. ``"0.8.0"``."""
    return _lib().mb_version().decode()


def _require_numpy() -> None:
    if _np is None:
        raise ImportError("numpy is required for the array helpers; install numpy or use render_frame with your own buffers")


class Mandelbrot:
    """A render context owning its own worker pool.

    Contexts are not thread safe: use one context per thread. ``with`` blocks
    close the context.
    """

    def __init__(self, width: int, height: int, max_iterations: int = 2000,
                 threads: int = 0, kernel: str | None = None,
                 pixel_order: str = "bgr", library: str | None = None,
                 precision: str = "float64", backend: str = "cpu",
                 device: int = -1, palette: str | None = None,
                 palette_stops: str | None = None, palette_cycle: int = 0,
                 smooth_color: bool = False,
                 interior_color: str | int = "#000000") -> None:
        if library is not None:
            load_library(library)
        self._lib = _lib()
        self._handle = self._lib.mb_create(width, height, max_iterations, threads)
        if not self._handle:
            raise MandelbrotError(MB_INVALID_ARGUMENT, _error_message())
        try:
            self.set_pixel_order(pixel_order)
            self.set_precision(precision)
            self.set_device(device)
            self.set_backend(backend)
            if palette is not None:
                self.set_palette(palette)
            if palette_stops is not None:
                self.set_palette_stops(palette_stops)
            if palette_cycle != 0:
                self.set_palette_cycle(palette_cycle)
            if smooth_color:
                self.set_smooth_color(smooth_color)
            if _color_value(interior_color) != 0:
                self.set_interior_color(interior_color)
            if kernel is not None:
                self.set_kernel(kernel)
        except Exception:
            self.close()
            raise

    # -- lifecycle ---------------------------------------------------------
    def close(self) -> None:
        if self._handle:
            self._lib.mb_destroy(self._handle)
            self._handle = None

    def __enter__(self) -> "Mandelbrot":
        return self

    def __exit__(self, *_: object) -> None:
        self.close()

    def __del__(self) -> None:  # pragma: no cover - defensive
        try:
            self.close()
        except Exception:
            pass

    # -- properties --------------------------------------------------------
    @property
    def width(self) -> int:
        return self._lib.mb_width(self._handle)

    @property
    def height(self) -> int:
        return self._lib.mb_height(self._handle)

    @property
    def storage_width(self) -> int:
        """Padded row width (the kernels render whole 32-column blocks)."""
        return self._lib.mb_storage_width(self._handle)

    @property
    def thread_count(self) -> int:
        return self._lib.mb_thread_count(self._handle)

    @property
    def kernel_name(self) -> str:
        name = self._lib.mb_kernel_name(self._handle)
        return name.decode() if name else ""

    @property
    def precision(self) -> str:
        """Current arithmetic precision, ``"float64"`` or ``"float32"``."""
        return "float32" if self._lib.mb_get_precision(self._handle) == 1 else "float64"

    @property
    def backend(self) -> str:
        """Active render backend, ``"cpu"``, ``"vulkan"`` or ``"cuda"``."""
        name = self._lib.mb_backend_name(self._handle)
        return name.decode() if name else "cpu"

    @property
    def backend_failed(self) -> bool:
        """True after a GPU backend failure; subsequent renders use the CPU."""
        return self._lib.mb_backend_failed(self._handle) == 1

    @property
    def backend_error(self) -> str | None:
        """Reason for the last GPU backend failure, if any."""
        message = self._lib.mb_backend_error(self._handle)
        return message.decode() if message else None

    @property
    def device_name(self) -> str | None:
        """Name of the active GPU device, or None for the CPU backend."""
        name = self._lib.mb_device_name(self._handle)
        return name.decode() if name else None

    @property
    def device(self) -> int:
        """GPU device index, or the requested index while the CPU is active."""
        return int(self._lib.mb_get_device(self._handle))

    @property
    def supports_fp64(self) -> bool:
        """Whether the active backend supports float64."""
        return self._lib.mb_supports_fp64(self._handle) == 1

    @property
    def fp64_ratio(self) -> float:
        """Measured FP64/FP32 throughput ratio (1.0 for CPU)."""
        return float(self._lib.mb_fp64_ratio(self._handle))

    @property
    def float32_min_step_ulps(self) -> float:
        """Minimum adjacent float32 coordinate spacing of the view, in ULPs.

        ``0`` means adjacent pixels collapse to the same float; values below
        about ``2`` indicate visible quantization/blockiness.
        """
        return float(self._lib.mb_float32_min_step_ulps(self._handle))

    @property
    def palette(self) -> str:
        """Current palette name (``blackbody``, ``grayscale``, ``classic``, ``custom``)."""
        name = self._lib.mb_palette(self._handle)
        return name.decode() if name else ""

    @property
    def palette_stops(self) -> str:
        """Custom palette stops in the canonical ``#RRGGBB@position`` form."""
        text = self._lib.mb_palette_stops(self._handle)
        return text.decode() if text else ""

    @property
    def palette_cycle(self) -> int:
        """Custom palette cycle length in iterations (0 = over max_iterations)."""
        return int(self._lib.mb_palette_cycle(self._handle))

    @property
    def smooth_color(self) -> bool:
        """Whether smooth piecewise-linear iteration coloring is enabled."""
        return self._lib.mb_smooth_color(self._handle) == 1

    @property
    def interior_color(self) -> str:
        """Interior color as ``#RRGGBB``."""
        return _color_text(int(self._lib.mb_interior_color(self._handle)))

    # -- configuration -----------------------------------------------------
    def set_view(self, zoom: float, center_x: float, center_y: float) -> None:
        _check(self._lib.mb_set_view(self._handle, zoom, center_x, center_y))

    def set_kernel(self, name: str) -> None:
        _check(self._lib.mb_set_kernel(self._handle, name.encode()))

    def set_precision(self, precision: str) -> None:
        """Selects ``"float64"`` (default) or the faster, shallow-zoom-only ``"float32"``."""
        _check(self._lib.mb_set_precision(self._handle, _precision_value(precision)))

    def set_backend(self, backend: str) -> None:
        """Selects ``"cpu"``, ``"gpu"``, ``"vulkan"``, ``"cuda"`` or ``"auto"``."""
        name = backend.lower()
        _check(self._lib.mb_set_backend(self._handle, _backend_value(name)))
        if name in {"gpu", "vulkan", "cuda"} and self.precision == "float64":
            ratio = self.fp64_ratio
            if 0.0 < ratio < 0.125:
                divisor = max(1, round(1.0 / ratio))
                warnings.warn(
                    f"GPU FP64 throughput is about 1/{divisor} of FP32; "
                    "use backend='cpu' for float64 or precision='float32' for preview",
                    RuntimeWarning,
                    stacklevel=2,
                )

    def set_device(self, device: int) -> None:
        """Selects the GPU device index; ``-1`` restores the backend default."""
        _check(self._lib.mb_set_device(self._handle, int(device)))

    def set_pixel_order(self, order: str) -> None:
        _check(self._lib.mb_set_pixel_order(self._handle, _pixel_order_value(order)))

    def set_palette(self, palette: str) -> None:
        """Selects ``blackbody``, ``grayscale``, ``classic`` or ``custom``."""
        _check(self._lib.mb_set_palette(self._handle, palette.encode()))

    def set_palette_stops(self, stops: str) -> None:
        """Sets custom stops (``#RRGGBB,...`` or ``#RRGGBB@pos,...``) and selects custom."""
        _check(self._lib.mb_set_palette_stops(self._handle, stops.encode()))

    def set_palette_cycle(self, cycle: int) -> None:
        _check(self._lib.mb_set_palette_cycle(self._handle, int(cycle)))

    def set_smooth_color(self, enabled: bool = True) -> None:
        _check(self._lib.mb_set_smooth_color(self._handle, 1 if enabled else 0))

    def set_interior_color(self, color: str | int) -> None:
        _check(self._lib.mb_set_interior_color(self._handle, _color_value(color)))

    def cancel(self) -> None:
        """Requests cancellation of a running render (thread safe)."""
        self._lib.mb_cancel(self._handle)

    # -- rendering ---------------------------------------------------------
    def render(self, colors: bool = True, iterations: bool = False):
        """Renders the current view into fresh numpy arrays.

        Returns the color array (``height x width x 3`` uint8, cropped view) when
        only colors are requested, the iteration array (``height x width``
        int32) when only iterations are requested, or a ``(colors, iterations)``
        tuple when both are requested.
        """
        _require_numpy()
        color_buffer = _np.empty((self.height, self.storage_width, 3), dtype=_np.uint8) if colors else None
        iteration_buffer = _np.empty((self.height, self.storage_width), dtype=_np.int32) if iterations else None
        self.render_into(color_buffer, iteration_buffer)
        outputs = []
        if color_buffer is not None:
            outputs.append(color_buffer[:, :self.width])
        if iteration_buffer is not None:
            outputs.append(iteration_buffer[:, :self.width])
        return outputs[0] if len(outputs) == 1 else tuple(outputs)

    def render_into(self, colors=None, iterations=None) -> None:
        """Renders into caller-provided C-contiguous arrays (zero copy).

        ``colors`` must be ``uint8`` with shape ``(height, >= storage_width, 3)``;
        ``iterations`` must be ``int32`` with shape ``(height, >= storage_width)``.
        """
        _require_numpy()
        if colors is None and iterations is None:
            raise ValueError("at least one of colors and iterations must be provided")
        if colors is not None:
            if colors.dtype != _np.uint8 or colors.ndim != 3 or colors.shape[2] != 3 or \
                    colors.shape[0] != self.height or colors.shape[1] < self.storage_width or \
                    not colors.flags["C_CONTIGUOUS"]:
                raise ValueError("colors must be a C-contiguous uint8 array of shape "
                                 f"({self.height}, >= {self.storage_width}, 3)")
        if iterations is not None:
            if iterations.dtype != _np.int32 or iterations.ndim != 2 or \
                    iterations.shape[0] != self.height or iterations.shape[1] < self.storage_width or \
                    not iterations.flags["C_CONTIGUOUS"]:
                raise ValueError("iterations must be a C-contiguous int32 array of shape "
                                 f"({self.height}, >= {self.storage_width})")
        color_pointer = colors.ctypes.data_as(POINTER(c_ubyte)) if colors is not None else None
        iteration_pointer = iterations.ctypes.data_as(POINTER(c_int32)) if iterations is not None else None
        _check(self._lib.mb_render_outputs(
            self._handle,
            color_pointer, colors.strides[0] if colors is not None else 0,
            iteration_pointer, iterations.strides[0] if iterations is not None else 0,
        ))

    def write_image(self, path: str, format: str = "bmp") -> None:
        """Renders the current view and writes it as ``bmp`` or ``pnm``."""
        _check(self._lib.mb_write_image(self._handle, str(path).encode(), _image_format_value(format)))


def _make_params(width: int, height: int, max_iterations: int, threads: int, zoom: float,
                 center_x: float, center_y: float, kernel: str | None, pixel_order: str,
                 precision: str, backend: str, device: int,
                 palette: str | None = None, palette_stops: str | None = None,
                 palette_cycle: int = 0, smooth_color: bool = False,
                 interior_color: str | int = "#000000") -> _RenderParams:
    params = _RenderParams()
    params.struct_size = ctypes.sizeof(_RenderParams)
    params.width = width
    params.height = height
    params.max_iterations = max_iterations
    params.threads = threads
    params.zoom = zoom
    params.center_x = center_x
    params.center_y = center_y
    params.kernel = kernel.encode() if kernel else None
    params.pixel_order = _pixel_order_value(pixel_order)
    params.reserved0 = 0
    params.precision = _precision_value(precision)
    params.reserved1 = 0
    params.backend = _backend_value(backend)
    params.reserved2 = 0
    params.device = int(device)
    params.reserved3 = 0
    params.palette = palette.encode() if palette else None
    params.palette_stops = palette_stops.encode() if palette_stops else None
    params.palette_cycle = int(palette_cycle)
    params.smooth_color = 1 if smooth_color else 0
    params.interior_color = _color_value(interior_color)
    return params


def render_frame(width: int, height: int, *, max_iterations: int = 2000, threads: int = 0,
                 zoom: float = 1.0, center: tuple[float, float] = (-0.5, 0.0),
                 kernel: str | None = None, pixel_order: str = "bgr",
                 precision: str = "float64", backend: str = "cpu", device: int = -1,
                 palette: str | None = None, palette_stops: str | None = None,
                 palette_cycle: int = 0, smooth_color: bool = False,
                 interior_color: str | int = "#000000",
                 colors: bool = True, iterations: bool = False, library: str | None = None):
    """One-shot render; see :meth:`Mandelbrot.render` for the return value."""
    _require_numpy()
    if not colors and not iterations:
        raise ValueError("at least one of colors and iterations must be requested")
    if library is not None:
        load_library(library)
    storage_width = (width + 31) & ~31
    color_buffer = _np.empty((height, storage_width, 3), dtype=_np.uint8) if colors else None
    iteration_buffer = _np.empty((height, storage_width), dtype=_np.int32) if iterations else None
    params = _make_params(width, height, max_iterations, threads, zoom, center[0], center[1],
                          kernel, pixel_order, precision, backend, device,
                          palette, palette_stops, palette_cycle, smooth_color,
                          interior_color)
    color_pointer = color_buffer.ctypes.data_as(POINTER(c_ubyte)) if color_buffer is not None else None
    iteration_pointer = iteration_buffer.ctypes.data_as(POINTER(c_int32)) if iteration_buffer is not None else None
    _check(_lib().mb_render_frame(
        ctypes.byref(params),
        color_pointer, color_buffer.strides[0] if color_buffer is not None else 0,
        iteration_pointer, iteration_buffer.strides[0] if iteration_buffer is not None else 0,
    ))
    outputs = []
    if color_buffer is not None:
        outputs.append(color_buffer[:, :width])
    if iteration_buffer is not None:
        outputs.append(iteration_buffer[:, :width])
    return outputs[0] if len(outputs) == 1 else tuple(outputs)


def render_image(path: str, width: int, height: int, *, max_iterations: int = 2000, threads: int = 0,
                 zoom: float = 1.0, center: tuple[float, float] = (-0.5, 0.0),
                 kernel: str | None = None, pixel_order: str = "bgr", format: str = "bmp",
                 precision: str = "float64", backend: str = "cpu", device: int = -1,
                 palette: str | None = None, palette_stops: str | None = None,
                 palette_cycle: int = 0, smooth_color: bool = False,
                 interior_color: str | int = "#000000",
                 library: str | None = None) -> None:
    """One-shot render written directly to ``path`` (bmp or pnm)."""
    if library is not None:
        load_library(library)
    params = _make_params(width, height, max_iterations, threads, zoom, center[0], center[1],
                          kernel, pixel_order, precision, backend, device,
                          palette, palette_stops, palette_cycle, smooth_color,
                          interior_color)
    _check(_lib().mb_render_image(ctypes.byref(params), str(path).encode(), _image_format_value(format)))


def write_video(path: str, width: int = 1920, height: int = 1080, *, max_iterations: int = 2000,
                threads: int = 0, fps: float = 60.0, duration: float = 10.0,
                kernel: str | None = None, pixel_order: str = "bgr",
                codec: str | None = None, quality: int = -1,
                center: tuple[float, float] | None = None,
                start_zoom: float | None = None, end_zoom: float | None = None,
                easing: str = "smoothstep",
                palette: str | None = None, palette_stops: str | None = None,
                palette_cycle: int = 0, smooth_color: bool = False,
                interior_color: str | int = "#000000",
                precision: str = "float64", backend: str = "cpu", device: int = -1,
                library: str | None = None) -> None:
    """Renders the zoom animation and writes it to ``path``.

    ``center``, ``start_zoom``, ``end_zoom`` and ``easing`` (``smoothstep`` or
    ``linear``) customize the animation; the defaults reproduce the
    application's animation, and ``start_zoom == end_zoom`` renders a static
    view. Needs the optional OpenCV-based ``mandelbrot_explorer_video`` library.
    Raises :class:`VideoError` when no usable encoder is available, and
    :class:`FileNotFoundError` when the library itself is not built.
    """
    if library is not None:
        load_video_library(library)
    view_center = center if center is not None else _ANIMATION_CENTER
    params = _VideoParams()
    params.struct_size = ctypes.sizeof(_VideoParams)
    params.width = width
    params.height = height
    params.max_iterations = max_iterations
    params.threads = threads
    params.fps = fps
    params.duration_seconds = duration
    params.kernel = kernel.encode() if kernel else None
    params.pixel_order = _pixel_order_value(pixel_order)
    params.codec = codec.encode() if codec else None
    params.quality = quality
    params.center_x = float(view_center[0])
    params.center_y = float(view_center[1])
    params.start_zoom = float(start_zoom) if start_zoom is not None else _ANIMATION_START_ZOOM
    params.end_zoom = float(end_zoom) if end_zoom is not None else 0.0
    params.precision = _precision_value(precision)
    params.reserved1 = 0
    params.backend = _backend_value(backend)
    params.reserved2 = 0
    params.device = int(device)
    params.reserved3 = 0
    params.easing = _easing_value(easing)
    params.reserved4 = 0
    params.palette = palette.encode() if palette else None
    params.palette_stops = palette_stops.encode() if palette_stops else None
    params.palette_cycle = int(palette_cycle)
    params.smooth_color = 1 if smooth_color else 0
    params.interior_color = _color_value(interior_color)
    _check_video(_lib_video().mb_write_video(ctypes.byref(params), str(path).encode()))
