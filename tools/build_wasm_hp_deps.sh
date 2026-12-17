#!/usr/bin/env bash
# Build static GMP + MPFR libraries for Emscripten/WASM. Used by the optional
# browser high-precision (MPFR/HP) module. Requires emconfigure/emmake/emcc on
# PATH (or an activated emsdk).
set -euo pipefail

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
deps_dir="${1:-$repo/build/wasm-deps}"
prefix="$deps_dir/prefix-wasm"
src_dir="$deps_dir/src"
mkdir -p "$deps_dir" "$src_dir"

if [ -f "$prefix/lib/libgmp.a" ] && [ -f "$prefix/lib/libmpfr.a" ] && \
   [ -f "$prefix/include/gmp.h" ] && [ -f "$prefix/include/mpfr.h" ]; then
    echo "GMP/MPFR WASM libraries already present in $prefix"
    exit 0
fi

if ! command -v emcc >/dev/null 2>&1; then
    echo "error: emcc not found; activate emsdk first" >&2
    exit 1
fi

fetch() {
    local output="$1"
    shift
    if [ -f "$output" ]; then
        return 0
    fi
    local url
    for url in "$@"; do
        if curl -fL --retry 3 --max-time 180 -o "$output.part" "$url"; then
            mv "$output.part" "$output"
            return 0
        fi
        rm -f "$output.part"
    done
    echo "error: failed to download $output" >&2
    return 1
}

gmp_tar="$deps_dir/gmp-6.3.0.tar.xz"
mpfr_tar="$deps_dir/mpfr-4.2.2.tar.xz"
fetch "$gmp_tar" \
    "https://mirror.nju.edu.cn/debian/pool/main/g/gmp/gmp_6.3.0%2Bdfsg.orig.tar.xz" \
    "https://gmplib.org/download/gmp/gmp-6.3.0.tar.xz"
fetch "$mpfr_tar" \
    "https://mirror.nju.edu.cn/debian/pool/main/m/mpfr4/mpfr4_4.2.2.orig.tar.xz" \
    "https://ftp.gnu.org/gnu/mpfr/mpfr-4.2.2.tar.xz"

rm -rf "$src_dir/gmp-src" "$src_dir/mpfr-src"
mkdir -p "$src_dir/gmp-src" "$src_dir/mpfr-src"
tar -xf "$gmp_tar" -C "$src_dir/gmp-src" --strip-components=1
tar -xf "$mpfr_tar" -C "$src_dir/mpfr-src" --strip-components=1

# Debian's dfsg GMP tarball drops doc/Makefile.in; provide a no-op stub and
# skip tests/demos/tune/doc when building the library.
mkdir -p "$src_dir/gmp-src/doc"
cat > "$src_dir/gmp-src/doc/Makefile.in" <<'EOF'
all:
install:
uninstall:
clean:
distclean:
maintainer-clean:
mostlyclean:
check:
info:
dvi:
html:
ps:
pdf:
install-info:
EOF
sed -i 's/^SUBDIRS = .*/SUBDIRS = mpn mpz mpq mpf printf scanf rand/' \
    "$src_dir/gmp-src/Makefile.in"

echo "Building GMP (wasm)..."
(
    cd "$src_dir/gmp-src"
    emconfigure ./configure --host=wasm32-unknown-emscripten \
        --build=x86_64-pc-linux-gnu --disable-assembly --disable-shared \
        --enable-static --prefix="$prefix" CFLAGS="-O2" \
        > "$deps_dir/gmp-configure.log" 2>&1
    emmake make -j"$(nproc 2>/dev/null || echo 4)" > "$deps_dir/gmp-make.log" 2>&1
    emmake make install > "$deps_dir/gmp-install.log" 2>&1
)

echo "Building MPFR (wasm)..."
(
    cd "$src_dir/mpfr-src"
    emconfigure ./configure --host=wasm32-unknown-emscripten \
        --build=x86_64-pc-linux-gnu --disable-shared --enable-static \
        --with-gmp="$prefix" --prefix="$prefix" CFLAGS="-O2" \
        > "$deps_dir/mpfr-configure.log" 2>&1
    emmake make -j"$(nproc 2>/dev/null || echo 4)" > "$deps_dir/mpfr-make.log" 2>&1
    emmake make install > "$deps_dir/mpfr-install.log" 2>&1
)

echo "Built GMP/MPFR WASM libraries in $prefix"
