#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/out"
PAYLOAD="${1:-$OUT/payload_lxx504.bin}"
mkdir -p "$OUT"

CLANG="${CLANG:-clang}"
LLD="${LLD:-ld.lld}"
OBJCOPY="${OBJCOPY:-/usr/bin/llvm-objcopy-21}"

[ -f "$PAYLOAD" ] || { echo "Missing payload: $PAYLOAD" >&2; exit 2; }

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

echo "[1/4] Compiling MT6877 XNU loader shim..."
"$CLANG" "${CFLAGS[@]}" -c "$ROOT/xnu_loader/start.S" -o "$OUT/loader_s.o"
"$CLANG" "${CFLAGS[@]}" -c "$ROOT/xnu_loader/loader_lxx504.c" -o "$OUT/loader_c.o"

echo "[2/4] Linking loader_lxx504.elf -> raw Image..."
"$LLD" -T "$ROOT/xnu_loader/loader.ld" -o "$OUT/loader_lxx504.elf" \
  "$OUT/loader_s.o" "$OUT/loader_c.o"
"$OBJCOPY" -O binary "$OUT/loader_lxx504.elf" "$OUT/Image_xnu_lxx504"

echo "[3/4] Padding Image to _end (so .bss/stack exist) and appending SWEETXNU payload..."
end_hex=$(/usr/bin/llvm-nm-21 "$OUT/loader_lxx504.elf" 2>/dev/null || nm "$OUT/loader_lxx504.elf" | awk '$3=="_end"{print $1}')
end_addr=$((16#$(echo "$end_hex" | awk '$3=="_end"{print $1}')))
# Fallback if llvm-nm-21 already filtered
[ "$end_addr" -gt 0 ] || end_addr=$((16#$(nm "$OUT/loader_lxx504.elf" | awk '$3=="_end"{print $1}')))
aligned=$(( (end_addr + 4095) & ~4095 ))
echo "  _end=0x$(printf '%x' "$end_addr") -> payload_off=0x$(printf '%x' "$aligned")"
truncate -s "$aligned" "$OUT/Image_xnu_lxx504"
cat "$PAYLOAD" >> "$OUT/Image_xnu_lxx504"
# Patch ARM64 Image header image_size (offset 16) to cover payload
python3 -c 'import os,struct,sys; f=open(sys.argv[1],"r+b"); f.seek(16); f.write(struct.pack("<Q", os.path.getsize(sys.argv[1])))' "$OUT/Image_xnu_lxx504"

echo "[4/4] Wrapping into LXX504 40 MiB Android boot image v4 (offline only)..."
python3 "$ROOT/tools/mkboot_v4_agni2.py" wrap \
  --payload "$OUT/Image_xnu_lxx504" \
  --pad-partition \
  --out "$OUT/boot_xnu_agni2.img"
python3 "$ROOT/tools/mkboot_v4_agni2.py" inspect --base "$OUT/boot_xnu_agni2.img"
