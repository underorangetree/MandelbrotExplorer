#!/usr/bin/env bash
# Builds the Linux wheel inside a manylinux container.
#
# The wheel is platform specific and bundles the core library; building inside
# the manylinux image keeps the glibc requirement low, so the wheel installs on
# much older distributions than one built on a recent host.
#
# Run it through docker; the repository root must be mounted at /work. The
# container installs the Vulkan headers/loader as root, builds, and chowns the
# generated files back to the caller:
#
#   docker run --rm -v "$PWD:/work" -w /work -e HOME=/tmp \
#       -e HOST_UID="$(id -u)" -e HOST_GID="$(id -g)" \
#       quay.io/pypa/manylinux_2_28_x86_64 \
#       bash -c 'yum install -y vulkan-devel && \
#                bash /work/bindings/python/manylinux_build.sh dist && \
#                chown -R "$HOST_UID:$HOST_GID" /work'
#
# The wheel is written to <outdir> (default: dist) inside the repository.
# Set MANDELBROT_WHEEL_WITH_GPU=OFF to build a CPU-only wheel (no Vulkan).
set -euo pipefail

OUTDIR=${1:-dist}
cd /work

# Newest /opt/python interpreter that ships pip (the distro python3 has none).
PYTHON=""
for candidate in $(ls -d /opt/python/cp3[0-9][0-9]-cp3[0-9][0-9]/bin/python3 2>/dev/null | sort -V); do
    if "$candidate" -m pip --version >/dev/null 2>&1; then
        PYTHON="$candidate"
    fi
done
if [ -z "$PYTHON" ]; then
    echo "no /opt/python interpreter with pip found" >&2
    exit 1
fi
echo "using $("$PYTHON" --version) at $PYTHON"

BUILD_DIR="build/linux-manylinux-wheel"
rm -rf "$BUILD_DIR" bindings/python/build "$OUTDIR"
"$PYTHON" bindings/python/stage_libraries.py --clean

"$PYTHON" -m pip install --quiet --user cmake build wheel auditwheel patchelf
export PATH="$HOME/.local/bin:$PATH"

# The official wheel includes the Vulkan backend; the loader is bundled by
# auditwheel. Set MANDELBROT_WHEEL_WITH_GPU=OFF for a CPU-only wheel (the
# Vulkan headers/loader are then not required).
WHEEL_WITH_GPU=${MANDELBROT_WHEEL_WITH_GPU:-ON}

cmake -S . -B "$BUILD_DIR" -DMANDELBROT_EXPLORER_WITH_VIDEO=OFF \
    -DMANDELBROT_EXPLORER_WITH_GPU="$WHEEL_WITH_GPU" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD_DIR" -j"$(nproc)" --target mandelbrot_explorer

if [ "$WHEEL_WITH_GPU" = "ON" ]; then
    if ! readelf -d "$BUILD_DIR/libmandelbrot_explorer.so" | grep -q "libvulkan.so.1"; then
        echo "the Vulkan backend was not linked into the core library" >&2
        exit 1
    fi
fi

"$PYTHON" bindings/python/stage_libraries.py --build-dir "$BUILD_DIR"
"$PYTHON" -m build --wheel bindings/python --outdir "$BUILD_DIR/dist"
"$PYTHON" bindings/python/retag_wheel.py "$BUILD_DIR/dist"

auditwheel repair "$BUILD_DIR"/dist/*.whl -w "$BUILD_DIR/repaired"
mkdir -p "$OUTDIR"
cp "$BUILD_DIR"/repaired/*.whl "$OUTDIR/"

if [ "$WHEEL_WITH_GPU" = "ON" ]; then
    "$PYTHON" - "$OUTDIR"/*.whl <<'PY'
import sys
import zipfile

for path in sys.argv[1:]:
    names = zipfile.ZipFile(path).namelist()
    if not any("libvulkan" in name for name in names):
        sys.exit(f"{path} does not bundle the Vulkan loader")
    print("bundled Vulkan loader in", path)
PY
fi

"$PYTHON" bindings/python/stage_libraries.py --clean

echo "manylinux wheel(s):"
ls "$OUTDIR"/*manylinux*.whl
