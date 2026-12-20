#!/bin/sh
# Build the uam GLSL -> .dksh compiler as a relocatable object for the Switch
# runtime (horizon-wine/toolchains/uam/libuam_runtime.o). Runs inside the
# switch-dev image. Exits non-zero on any failure so CI never ships uam=0
# silently.
set -eu

root="$(cd "$(dirname "$0")" && pwd)"
src="$root/toolchains/uam-src"
build="$root/toolchains/uam-build"
out="$root/toolchains/uam"
uam_rev="${UAM_REV:-master}"
dka64="${DEVKITPRO:-/opt/devkitpro}/devkitA64"

if [ ! -d "$src/.git" ]; then
    git clone https://github.com/devkitPro/uam.git "$src"
fi
git -C "$src" fetch -q --depth 1 origin "$uam_rev" 2>/dev/null || true
git -C "$src" checkout -q -f FETCH_HEAD 2>/dev/null || git -C "$src" checkout -q -f "$uam_rev"

cp "$root/source/deko3d_uam_bridge.cpp" "$src/source/"
python3 - "$src" <<'PY'
import re, sys, pathlib
src = pathlib.Path(sys.argv[1])
top = src / "meson.build"
t = top.read_text()
t = re.sub(r"uam\s*=\s*executable\(\s*'uam'", "uam = static_library('uam'", t)
t = t.replace("install: true,", "install: false,")
# distutils is gone in newer Pythons; the version gate is not needed here.
t = re.sub(r"has_mako = run_command\((.|\n)*?'''\)", "has_mako = run_command(prog_python, '-c', 'import mako', check: false)", t)
top.write_text(t)
s = src / "source" / "meson.build"
st = s.read_text().replace("'main.cpp'", "'deko3d_uam_bridge.cpp'")
s.write_text(st)
assert "static_library('uam'" in t, "failed to patch uam meson.build"
PY

cross=/tmp/switch-uam-cross.txt
{
    echo "[binaries]"
    echo "c = '$dka64/bin/aarch64-none-elf-gcc'"
    echo "cpp = '$dka64/bin/aarch64-none-elf-g++'"
    echo "ar = '$dka64/bin/aarch64-none-elf-ar'"
    echo "strip = '$dka64/bin/aarch64-none-elf-strip'"
    echo "[built-in options]"
    echo "c_args = ['-march=armv8-a+crc+crypto', '-mtune=cortex-a57', '-mtp=soft', '-fPIE', '-ffunction-sections', '-fdata-sections', '-D__SWITCH__', '-I${DEVKITPRO:-/opt/devkitpro}/libnx/include']"
    echo "cpp_args = ['-march=armv8-a+crc+crypto', '-mtune=cortex-a57', '-mtp=soft', '-fPIE', '-ffunction-sections', '-fdata-sections', '-D__SWITCH__', '-I${DEVKITPRO:-/opt/devkitpro}/libnx/include']"
    echo "[host_machine]"
    echo "system = 'horizon'"
    echo "cpu_family = 'aarch64'"
    echo "cpu = 'cortex-a57'"
    echo "endian = 'little'"
} > "$cross"

rm -rf "$build"
meson setup "$build" "$src" --cross-file "$cross" --buildtype=release -Db_staticpic=true
ninja -C "$build" -j"$(nproc)" libuam.a

mkdir -p "$out"
"$dka64/bin/aarch64-none-elf-ld" -r --force-group-allocation --whole-archive "$build/libuam.a" -o "$out/libuam_runtime.o"
"$dka64/bin/aarch64-none-elf-objcopy" --keep-global-symbol=deko3d_uam_compile_glsl_to_dksh "$out/libuam_runtime.o"
"$dka64/bin/aarch64-none-elf-nm" "$out/libuam_runtime.o" | grep -q " T deko3d_uam_compile_glsl_to_dksh"
rm -f "$out/libuam_runtime.a"
"$dka64/bin/aarch64-none-elf-ar" rcs "$out/libuam_runtime.a" "$out/libuam_runtime.o"
rm -f "$out/libuam_runtime.o"
ls -lh "$out/libuam_runtime.a"
