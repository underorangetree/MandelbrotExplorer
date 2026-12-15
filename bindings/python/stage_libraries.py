#!/usr/bin/env python3
"""Stages the built shared libraries into the Python package directory.

Wheels bundle the native libraries as package data; pip does not build them.
Run this after a normal CMake build, then build/install the wheel:

    cmake --build build/<platform>-<build-method>-<modules> --config Release
    python bindings/python/stage_libraries.py --build-dir build/<platform>-<build-method>-<modules> [--video]
    python -m build --wheel bindings/python --outdir dist

The video library is optional (it depends on OpenCV) and is only staged when
``--video`` is given. ``--vulkan`` stages the Vulkan loader (``vulkan-1.dll``)
next to the core library on Windows so a Vulkan-enabled wheel can load without
a system-wide loader. ``--clean`` removes previously staged libraries.
"""

from __future__ import annotations

import argparse
import os
import shutil
import sys
from pathlib import Path

PACKAGE_DIR = Path(__file__).resolve().parent / "mandelbrot_explorer"
REPO_ROOT = Path(__file__).resolve().parents[2]

_CORE_STEM = "mandelbrot_explorer"
_VIDEO_STEM = "mandelbrot_explorer_video"
_VULKAN_LOADER = "vulkan-1.dll"

# Only the canonical loadable names are staged; versioned CMake outputs such as
# libmandelbrot_explorer.so.0.7.0 are redundant and would bloat the wheel.
_CORE_NAMES = {"mandelbrot_explorer.dll",
               "libmandelbrot_explorer.so",
               "libmandelbrot_explorer.dylib"}
_VIDEO_NAMES = {"mandelbrot_explorer_video.dll",
                "libmandelbrot_explorer_video.so",
                "libmandelbrot_explorer_video.dylib"}

if sys.platform == "win32":
    _HOST_SUFFIX = ".dll"
elif sys.platform == "darwin":
    _HOST_SUFFIX = ".dylib"
else:
    _HOST_SUFFIX = ".so"


def _is_library(name: str, stem: str) -> bool:
    names = _CORE_NAMES if stem == _CORE_STEM else _VIDEO_NAMES
    return name in names and name.endswith(_HOST_SUFFIX)


def _is_staged_file(name: str) -> bool:
    if name == _VULKAN_LOADER:
        return True
    if "mandelbrot_explorer" not in name:
        return False
    return name.endswith((".dll", ".dylib")) or ".so" in name


def _find(build_dir: Path, stem: str, config: str | None) -> list[Path]:
    found: list[Path] = []
    for path in build_dir.rglob("*"):
        if not path.is_file():
            continue
        if config is not None and config not in path.parts:
            continue
        if _is_library(path.name, stem):
            found.append(path)
    return found


def _newest_by_name(paths: list[Path]) -> dict[str, Path]:
    newest: dict[str, Path] = {}
    for path in paths:
        current = newest.get(path.name)
        if current is None or path.stat().st_mtime > current.stat().st_mtime:
            newest[path.name] = path
    return newest


def _find_vulkan_loader(build_dir: Path) -> Path | None:
    candidates: list[Path] = []
    sdk = os.environ.get("VULKAN_SDK")
    if sdk:
        candidates += [Path(sdk) / "Bin" / _VULKAN_LOADER,
                       Path(sdk) / "bin" / _VULKAN_LOADER]
    vcpkg = os.environ.get("VCPKG_INSTALLATION_ROOT") or os.environ.get("VCPKG_ROOT")
    if vcpkg:
        installed = Path(vcpkg) / "installed"
        candidates += [installed / "x64-windows" / "bin" / _VULKAN_LOADER,
                       installed / "x64-windows" / "debug" / "bin" / _VULKAN_LOADER]
    candidates += [path for path in build_dir.rglob(_VULKAN_LOADER) if path.is_file()]
    candidates = [path for path in candidates if path.is_file()]
    if not candidates:
        return None
    # Prefer a release loader over vcpkg's debug copy.
    release = [path for path in candidates if "debug" not in path.parts]
    return max(release or candidates, key=lambda path: path.stat().st_mtime)


def _clean() -> int:
    removed = 0
    for library in PACKAGE_DIR.iterdir():
        if not library.is_file():
            continue
        if _is_staged_file(library.name):
            library.unlink()
            print("removed", library.name)
            removed += 1
    if removed == 0:
        print("nothing to clean")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", default="build",
                        help="build directory to search (default: build)")
    parser.add_argument("--config", help="only look inside this configuration directory (e.g. Release)")
    parser.add_argument("--video", action="store_true",
                        help="also stage the optional OpenCV-based video library")
    parser.add_argument("--vulkan", action="store_true",
                        help="also stage the Vulkan loader (vulkan-1.dll) if present")
    parser.add_argument("--clean", action="store_true",
                        help="remove previously staged libraries instead of copying")
    args = parser.parse_args()

    if args.clean:
        return _clean()

    build_dir = Path(args.build_dir)
    if not build_dir.is_absolute():
        build_dir = (REPO_ROOT / build_dir).resolve()
    if not build_dir.is_dir():
        print(f"build directory not found: {build_dir}", file=sys.stderr)
        return 1

    if not args.video and _find(build_dir, _VIDEO_STEM, args.config):
        print("note: the video library was built but is not staged (pass --video)")

    stems = [_CORE_STEM] + ([_VIDEO_STEM] if args.video else [])
    staged = 0
    for stem in stems:
        for name, source in sorted(_newest_by_name(_find(build_dir, stem, args.config)).items()):
            shutil.copy2(source, PACKAGE_DIR / name)
            print(f"staged {name} <- {source}")
            staged += 1
    if staged == 0:
        print(f"no libraries found under {build_dir}", file=sys.stderr)
        return 1
    if args.vulkan:
        loader = _find_vulkan_loader(build_dir)
        if loader is None:
            print("Vulkan loader (vulkan-1.dll) not found; pass VULKAN_SDK or build with vcpkg",
                  file=sys.stderr)
            return 1
        shutil.copy2(loader, PACKAGE_DIR / _VULKAN_LOADER)
        print(f"staged {_VULKAN_LOADER} <- {loader}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
