#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/out"
BASE_BOOT="${1:-/home/bikash/Downloads/Antigravity Projects/Lava Rom Port/base/boot.img}"
mkdir -p "$OUT"

OBJCOPY="${OBJCOPY:-/usr/bin/llvm-objcopy-21}"
CLANG="${CLANG:-clang}"
LLD="${LLD:-ld.lld}"

CFLAGS=(
  --target=aarch64-none-elf
  -mcpu=cortex-a55
  -ffreestanding
  -fno-builtin
  -fno-stack-protector
  -fno-pic
  -mgeneral-regs-only
  -O2
  -Wall -Wextra -Werror
)

echo "[1/3] Compiling fb_probe.S & fb_probe.c (aarch64-none-elf, cortex-a55)..."
"$CLANG" "${CFLAGS[@]}" -c "$ROOT/shim/fb_probe.S" -o "$OUT/fb_probe_s.o"
"$CLANG" "${CFLAGS[@]}" -c "$ROOT/shim/fb_probe.c" -o "$OUT/fb_probe_c.o"

echo "[2/3] Linking fb_probe.elf -> flat binary fb_probe.bin..."
"$LLD" -T "$ROOT/shim/fb_probe.ld" --gc-sections -o "$OUT/fb_probe.elf" \
  "$OUT/fb_probe_s.o" "$OUT/fb_probe_c.o"
"$OBJCOPY" -O binary "$OUT/fb_probe.elf" "$OUT/fb_probe.bin"
ls -la "$OUT/fb_probe.bin"

echo "[3/3] Wrapping into standalone LXX504 40 MiB v4 boot image (offline only, NOT flashed)..."
python3 "$ROOT/tools/mkboot_v4_agni2.py" wrap \
  --payload "$OUT/fb_probe.bin" \
  --arm64-header \
  --pad-partition \
  --out "$OUT/boot_fb_probe_lxx504.img"
python3 "$ROOT/tools/mkboot_v4_agni2.py" inspect --base "$OUT/boot_fb_probe_lxx504.img"
