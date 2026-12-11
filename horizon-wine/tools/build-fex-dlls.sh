#!/bin/sh
# Cross-compile FEX-2612 CPU modules (libarm64ecfex.dll and libwow64fex.dll)
# for Autorun Horizon OS using llvm-mingw and horizon-wine/fex/horizon.patch.
set -eu

here="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
horizon_wine="$(CDPATH= cd -- "$here/.." && pwd)"
autorun="$(CDPATH= cd -- "$horizon_wine/.." && pwd)"
source_dir="${WINE_NX_FEX_DIR:-$horizon_wine/toolchains/fex-2612}"
build="${WINE_NX_FEX_BUILD_DIR:-$horizon_wine/toolchains/build-fex-2612-horizon}"
wow64_build="$build-wow64"
out_dir="${WINE_NX_FEX_OUT_DIR:-$horizon_wine/build-fex-2612}"
revision=76adaa0f69d5534cd4d6978983d3a165ae39242c
version=FEX-2612
patch="$horizon_wine/fex/horizon.patch"
jobs="${WINE_NX_JOBS:-$(nproc 2>/dev/null || echo 4)}"

if [ -n "${WINE_NX_LLVM_MINGW:-}" ]; then
    export PATH="$WINE_NX_LLVM_MINGW/bin:$PATH"
fi

for tool in git cmake ninja python3 llvm-readobj llvm-objdump llvm-strip \
    arm64ec-w64-mingw32-clang arm64ec-w64-mingw32-clang++ \
    aarch64-w64-mingw32-clang aarch64-w64-mingw32-clang++; do
    command -v "$tool" >/dev/null || { echo "Missing $tool; set WINE_NX_LLVM_MINGW." >&2; exit 1; }
done

if [ ! -d "$source_dir/.git" ]; then
    if [ -e "$source_dir" ]; then
        echo "Refusing to overwrite $source_dir" >&2
        exit 1
    fi
    mkdir -p "$source_dir"
    git -C "$source_dir" init -q
    git -C "$source_dir" remote add origin https://github.com/FEX-Emu/FEX.git
    git -C "$source_dir" fetch --depth=1 origin "$revision"
    git -C "$source_dir" checkout -q --detach FETCH_HEAD
fi

if [ "$(git -C "$source_dir" rev-parse HEAD)" != "$revision" ]; then
    echo "FEX must be at $revision; no files were reset." >&2
    exit 1
fi

applied="$source_dir/.git/horizon-applied.patch"
if git -C "$source_dir" apply --reverse --check "$patch" 2>/dev/null; then
    :
else
    if [ -n "$(git -C "$source_dir" status --porcelain)" ]; then
        if [ -f "$applied" ] && git -C "$source_dir" apply --reverse --check "$applied" 2>/dev/null; then
            git -C "$source_dir" apply --reverse "$applied"
        fi
        if [ -n "$(git -C "$source_dir" status --porcelain)" ]; then
            echo "FEX has unexpected changes; no files were reset." >&2
            exit 1
        fi
    fi
    git -C "$source_dir" apply --check "$patch"
    git -C "$source_dir" apply "$patch"
fi
cp "$patch" "$applied"

git -C "$source_dir" submodule update --init --depth=1 \
    External/fmt External/xxhash External/range-v3 External/unordered_dense \
    External/rpmalloc Source/Common/cpp-optparse

source_dir="$(CDPATH= cd -- "$source_dir" && pwd)"

build_module()
{
    cmake -S "$source_dir" -B "$1" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$source_dir/Data/CMake/toolchain_mingw.cmake" \
        -DMINGW_TRIPLE="$2" -DCMAKE_BUILD_TYPE=Release \
        -DOVERRIDE_VERSION="$version" -DOVERRIDE_HASH="$revision" \
        -DENABLE_LTO=OFF -DBUILD_TESTING=OFF -DBUILD_FEXCONFIG=OFF \
        -DENABLE_JEMALLOC_GLIBC_ALLOC=OFF -DENABLE_OFFLINE_TELEMETRY=OFF -DTUNE_CPU=none \
        -DFEX_HORIZON=ON -DFEX_HORIZON_ABI_DIR="$horizon_wine/fex"
    cmake --build "$1" --target "$3" -j "$jobs"
}

build_module "$build" arm64ec-w64-mingw32 arm64ecfex
build_module "$wow64_build" aarch64-w64-mingw32 wow64fex

mkdir -p "$out_dir"
llvm-strip --strip-debug -o "$out_dir/libarm64ecfex.dll" "$build/Bin/libarm64ecfex.dll"
llvm-strip --strip-debug -o "$out_dir/libwow64fex.dll" "$wow64_build/Bin/libwow64fex.dll"

# Horizon OS traps EL0 reads of CNTVCT_EL0 / CNTVCTSS_EL0 with STATUS_ILLEGAL_INSTRUCTION.
for dll in "$out_dir/libarm64ecfex.dll" "$out_dir/libwow64fex.dll"; do
    if llvm-objdump -d "$dll" | grep -iE 'CNTVCT(SS)?_EL0'; then
        echo "ERROR: Horizon-trapped CNTVCT_EL0 instruction found in $dll" >&2
        exit 1
    fi
done

ntdll="$autorun/horizon-dlls/switch/wine/drive_c/windows/system32/ntdll.dll"
wow64="$autorun/horizon-dlls/switch/wine/drive_c/windows/system32/wow64.dll"
if [ -f "$ntdll" ] && [ -f "$wow64" ]; then
    python3 "$horizon_wine/tests/check_fex_contract.py" \
        "$out_dir/libarm64ecfex.dll" "$out_dir/libwow64fex.dll" "$ntdll" "$wow64"
fi

ls -lh "$out_dir/libarm64ecfex.dll" "$out_dir/libwow64fex.dll"
