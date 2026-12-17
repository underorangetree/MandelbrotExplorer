#!/usr/bin/env bash
# Build the WASM module and static web site. Requires an activated Emscripten
# SDK (emcc/emcmake on PATH) or EMSDK pointing at an emsdk checkout.
set -euo pipefail

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${1:-$repo/build/wasm-emscripten-web}"
out_dir="${2:-$repo/web/dist}"

if ! command -v emcc >/dev/null 2>&1 && [ -z "${EMSDK:-}" ]; then
    echo "error: emcc not found; activate emsdk (source \$EMSDK/emsdk_env.sh) first" >&2
    exit 1
fi

generator=()
if command -v ninja >/dev/null 2>&1; then
    generator=(-G Ninja)
fi

if command -v emcmake >/dev/null 2>&1; then
    emcmake cmake -S "$repo/wasm" -B "$build_dir" "${generator[@]}" -DCMAKE_BUILD_TYPE=Release
else
    if [ -z "${EMSDK:-}" ]; then
        echo "error: emcmake not found and EMSDK is not set" >&2
        exit 1
    fi
    toolchain="$EMSDK/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake"
    cmake -S "$repo/wasm" -B "$build_dir" "${generator[@]}" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$toolchain"
fi
cmake --build "$build_dir"

if [ ! -f "$build_dir/mandelbrot_core.js" ] || [ ! -f "$build_dir/mandelbrot_core.wasm" ]; then
    echo "error: WASM build did not produce mandelbrot_core.js/.wasm" >&2
    exit 1
fi

rm -rf "$out_dir"
mkdir -p "$out_dir/wasm"
cp "$repo/web/index.html" "$repo/web/styles.css" "$out_dir/"
cp -R "$repo/web/src" "$repo/web/vendor" "$out_dir/"
cp "$build_dir/mandelbrot_core.js" "$build_dir/mandelbrot_core.wasm" "$out_dir/wasm/"
echo "Built static web site: $out_dir"
echo "Serve locally with: python3 -m http.server 8000 --directory \"$out_dir\""
