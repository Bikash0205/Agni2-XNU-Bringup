#!/usr/bin/env python3
"""Inject 16K-page-aligned LXX504 (MT6877) DISP_MUTEX0 + DSI0_START flush
directly into 0003-sweet-framebuffer-serial-console.patch.

XNU uses 16 KiB (0x4000) pages:
  - DISP_MUTEX0 = 0x14001020 -> map 0x14000000 (0x4000), index 0x1020 / 4
  - DSI0_START  = 0x14013000 -> map 0x14010000 (0x4000), index 0x3000 / 4
  - fbcon_base  = 0x7c406000 -> map (reg[0] & ~0x3fff), add (reg[0] & 0x3fff)
"""
import re
import sys

p = sys.argv[1] if len(sys.argv) > 1 else "dxb/patches/0003-sweet-framebuffer-serial-console.patch"
orig_s = open(p, "r").read()
s = orig_s

# 1. Add globals + 16K-aligned fbcon_dsi_flush() right after fbcon_cols/rows/col/row
a1 = "+static uint32_t fbcon_cols, fbcon_rows, fbcon_col, fbcon_row;\n"
r1 = (
    "+static uint32_t fbcon_cols, fbcon_rows, fbcon_col, fbcon_row;\n"
    "+static volatile uint32_t *fbcon_mutex_base;\n"
    "+static volatile uint32_t *fbcon_dsi_base;\n"
    "+\n"
    "+void fbcon_dsi_flush(void);\n"
    "+void\n"
    "+fbcon_dsi_flush(void)\n"
    "+{\n"
    "+\tif (!fbcon_mutex_base || !fbcon_dsi_base) {\n"
    "+\t\treturn;\n"
    "+\t}\n"
    "+\t__asm__ volatile(\"dsb sy\" ::: \"memory\");\n"
    "+\tfbcon_mutex_base[0x1020 / 4] = 1u;\n"
    "+\tuint32_t st = fbcon_dsi_base[0x3000 / 4] & ~1u;\n"
    "+\tfbcon_dsi_base[0x3000 / 4] = st;\n"
    "+\t__asm__ volatile(\"dsb sy\" ::: \"memory\");\n"
    "+\tfbcon_dsi_base[0x3000 / 4] = st | 1u;\n"
    "+\t__asm__ volatile(\"dsb sy\" ::: \"memory\");\n"
    "+\t/* Let DSI0 finish scanning out the frame so rm692e5 does not tear into static */\n"
    "+\tfor (volatile uint32_t w = 0; w < 0x200000u; w++) {\n"
    "+\t\t__asm__ volatile(\"\" ::: \"memory\");\n"
    "+\t}\n"
    "+}\n"
)
assert a1 in s, f"anchor 1 missing in {p}"
s = s.replace(a1, r1, 1)

# 2. Flush after fbcon_newline()
a2 = "+\tfbcon_clear_row((fbcon_row + 1) % fbcon_rows);\n+}\n"
r2 = "+\tfbcon_clear_row((fbcon_row + 1) % fbcon_rows);\n+\tfbcon_dsi_flush();\n+}\n"
assert a2 in s, f"anchor 2 missing in {p}"
s = s.replace(a2, r2, 1)

# 3. Flush after fbcon_init()
a3 = "+\tfor (uint32_t r = 0; r < fbcon_rows; r++) {\n+\t\tfbcon_clear_row(r);\n+\t}\n+}\n"
r3 = "+\tfor (uint32_t r = 0; r < fbcon_rows; r++) {\n+\t\tfbcon_clear_row(r);\n+\t}\n+\tfbcon_dsi_flush();\n+}\n"
assert a3 in s, f"anchor 3 missing in {p}"
s = s.replace(a3, r3, 1)

# 4. 16K-aligned map of fbcon_base, DISP_MUTEX0 (0x14000000), and DSI0_START (0x14010000)
a4 = "+\tfbcon_base = (volatile uint32_t *)ml_io_map_wcomb(reg[0], reg[1]);\n"
r4 = (
    "+\t{\n"
    "+\t\tuint64_t fb_pa = reg[0] & ~0x3fffULL;\n"
    "+\t\tuint64_t fb_off = reg[0] & 0x3fffULL;\n"
    "+\t\tuint64_t fb_va = ml_io_map_wcomb(fb_pa, reg[1] + fb_off);\n"
    "+\t\tfbcon_base = fb_va ? (volatile uint32_t *)(fb_va + fb_off) : NULL;\n"
    "+\t}\n"
    "+\tfbcon_mutex_base = (volatile uint32_t *)ml_io_map(0x14000000UL, 0x4000UL);\n"
    "+\tfbcon_dsi_base = (volatile uint32_t *)ml_io_map(0x14010000UL, 0x4000UL);\n"
)
assert a4 in s, f"anchor 4 missing in {p}"
s = s.replace(a4, r4, 1)

delta = s.count("\n") - orig_s.count("\n")
assert delta > 0

def bump(m):
    a, b, c, d = map(int, m.groups())
    return f"@@ -{a},{b} +{c},{d + delta} @@"

s, n = re.subn(r"@@ -(\d+),(\d+) \+(\d+),(\d+) @@", bump, s, count=1)
assert n == 1, f"expected 1 hunk header in {p}, got {n}"

open(p, "w").write(s)
print(f"OK: injected 16K-aligned fbcon_dsi_flush() + fbcon_base into {p} (+{delta} lines)")
