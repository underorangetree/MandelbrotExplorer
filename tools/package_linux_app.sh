#!/usr/bin/env bash
# Makes a staged Linux install tree self-contained: copies the non-glibc
# shared-library dependencies into lib/ and sets $ORIGIN RUNPATHs.
#
# Usage: tools/package_linux_app.sh <stage-dir>
# Requires: ldd, objdump, patchelf (apt/pip), tar/gzip are used by the caller.
set -euo pipefail

if [ "$#" -ne 1 ]; then
    echo "usage: $0 <stage-dir>" >&2
    exit 2
fi

ROOT=$1
BIN="$ROOT/bin/MandelbrotExplorer"
PREVIEW_BIN="$ROOT/bin/MandelbrotExplorerPreview"
LIB="$ROOT/lib"
PATCHELF=${PATCHELF:-patchelf}

if [ ! -x "$BIN" ]; then
    echo "missing executable: $BIN" >&2
    exit 1
fi
if ! command -v "$PATCHELF" >/dev/null 2>&1; then
    echo "patchelf is required (set PATCHELF or install it)" >&2
    exit 1
fi

bins=("$BIN")
if [ -x "$PREVIEW_BIN" ]; then
    bins+=("$PREVIEW_BIN")
fi

declare -A seen
queue=("${bins[@]}")

# The installed C ABI/video libraries are already part of the package; seed
# them so their dependencies are processed but the files are not copied over.
while IFS= read -r -d '' lib; do
    seen["$(basename "$lib")"]=1
    queue+=("$lib")
done < <(find "$LIB" -maxdepth 1 -type f -name '*.so.*' -print0 2>/dev/null)

copy_lib() {
    local path=$1
    local base
    base=$(basename "$path")
    case "$base" in
        libc.so.6|libm.so.6|libdl.so.2|libpthread.so.0|librt.so.1|libresolv.so.2| \
        ld-linux*|linux-vdso*|libnsl*|libutil*|libcrypt*|libanl*|libmvec*)
            return
            ;;
    esac
    if [ -n "${seen[$base]:-}" ]; then
        return
    fi
    if [ -e "$LIB/$base" ]; then
        seen[$base]=1
        queue+=("$LIB/$base")
        return
    fi
    seen[$base]=1
    cp -L "$path" "$LIB/$base"
    queue+=("$LIB/$base")
}

while [ ${#queue[@]} -gt 0 ]; do
    path="${queue[0]}"
    queue=("${queue[@]:1}")
    while IFS= read -r dep; do
        copy_lib "$dep"
    done < <(ldd "$path" 2>/dev/null | awk '/=> \// {print $3}')
done

for bin in "${bins[@]}"; do
    "$PATCHELF" --set-rpath '$ORIGIN/../lib' "$bin"
done
while IFS= read -r -d '' lib; do
    "$PATCHELF" --set-rpath '$ORIGIN' "$lib"
done < <(find "$LIB" -maxdepth 1 -type f -name '*.so.*' -print0)

max_glibc=$(objdump -T "${bins[@]}" $(find "$LIB" -maxdepth 1 -type f -name '*.so.*' -print) 2>/dev/null |
    grep -o 'GLIBC_[0-9.]*' | sort -V | tail -n1)
echo "maximum GLIBC symbol: ${max_glibc:-unknown}" | tee "$ROOT/glibc_requirement.txt"

echo "bundled libraries: $(find "$LIB" -maxdepth 1 -type f -name '*.so.*' | wc -l)"
