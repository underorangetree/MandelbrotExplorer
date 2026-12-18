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
cp "$repo/web/index.html" "$repo/web/styles.css" "$repo/web/manifest.webmanifest" \
   "$repo/web/sw.js" "$out_dir/"
cp -R "$repo/web/src" "$repo/web/vendor" "$repo/web/icons" "$out_dir/"
cp "$build_dir/mandelbrot_core.js" "$build_dir/mandelbrot_core.wasm" "$out_dir/wasm/"

if [ "${MANDELBROT_WEB_HP:-1}" != "0" ]; then
    deps_dir="$repo/build/wasm-deps"
    prefix="$deps_dir/prefix-wasm"
    bash "$repo/tools/build_wasm_hp_deps.sh" "$deps_dir"
    echo "Building high-precision (MPFR/HP) WASM module..."
    em++ -std=c++20 -O3 -fexceptions -ffp-contract=off \
        -DMANDELBROT_EXPLORER_SINGLE_THREAD=1 \
        -DMANDELBROT_EXPLORER_WASM_NO_FMA=1 \
        -I "$repo/src" -I "$prefix/include" \
        "$repo/wasm/hp_render.cpp" \
        "$repo/src/ColorPalette.cpp" \
        "$repo/src/Mandelbrot.cpp" \
        "$repo/src/MandelbrotKernel.cpp" \
        "$repo/src/MandelbrotKernel_scalar.cpp" \
        "$repo/src/MandelbrotPerturbation.cpp" \
        "$repo/src/BlaTable.cpp" \
        "$repo/src/SeriesApproximation.cpp" \
        "$prefix/lib/libmpfr.a" \
        "$prefix/lib/libgmp.a" \
        -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createMandelbrotHp \
        -sENVIRONMENT=web,worker,node \
        -sALLOW_MEMORY_GROWTH=1 -sFILESYSTEM=0 -sSTACK_SIZE=1048576 \
        -sINITIAL_MEMORY=8388608 \
        -sEXPORTED_FUNCTIONS=_malloc,_free,_mbh_render,_mbh_render_region,_mbh_color_reset,_mbh_color_set_palette,_mbh_color_set_cycle,_mbh_color_set_smooth,_mbh_color_set_interior,_mbh_color_add_stop,_mbh_color_commit,_mbh_last_ms,_mbh_last_bits,_mbh_last_error \
        -sEXPORTED_RUNTIME_METHODS=ccall,cwrap \
        -o "$out_dir/wasm/mandelbrot_hp.js"
fi

echo "Built static web site: $out_dir"
echo "Serve locally with: python3 -m http.server 8000 --directory \"$out_dir\""
