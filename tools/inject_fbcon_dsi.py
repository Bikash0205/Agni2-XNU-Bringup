#!/usr/bin/env python3
"""Inject LXX504 (MT6877) DISP_MUTEX0 + DSI0_START flush directly into
0003-sweet-framebuffer-serial-console.patch (with exact anchor & hunk updates).

Unlike unified-diff patch files that dxb/build.sh can silently skip, this
script fails loudly if any anchor is missing.
"""
import re
import sys

p = sys.argv[1] if len(sys.argv) > 1 else "dxb/patches/0003-sweet-framebuffer-serial-console.patch"
s = open(p, "r").read()

# 1. Add globals + fbcon_dsi_flush() right after fbcon_cols/rows/col/row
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
    "+\tfbcon_mutex_base[0x20 / 4] = 1u;\n"
    "+\tuint32_t st = fbcon_dsi_base[0] & ~1u;\n"
    "+\tfbcon_dsi_base[0] = st;\n"
    "+\t__asm__ volatile(\"dsb sy\" ::: \"memory\");\n"
    "+\tfbcon_dsi_base[0] = st | 1u;\n"
    "+\t__asm__ volatile(\"dsb sy\" ::: \"memory\");\n"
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

# 4. Map DISP_MUTEX0 + DSI0_START inside fbcon_probe()
a4 = "+\tfbcon_base = (volatile uint32_t *)ml_io_map_wcomb(reg[0], reg[1]);\n"
r4 = (
    "+\tfbcon_base = (volatile uint32_t *)ml_io_map_wcomb(reg[0], reg[1]);\n"
    "+\tfbcon_mutex_base = (volatile uint32_t *)ml_io_map(0x14001000UL, 0x1000UL);\n"
    "+\tfbcon_dsi_base = (volatile uint32_t *)ml_io_map(0x14013000UL, 0x1000UL);\n"
)
assert a4 in s, f"anchor 4 missing in {p}"
s = s.replace(a4, r4, 1)

# Compute exact line delta added in hunk 1 automatically
orig_lines = open(p, "r").read().count("\n")
new_lines = s.count("\n")
delta = new_lines - orig_lines
assert delta > 0

def bump(m):
    a, b, c, d = map(int, m.groups())
    return f"@@ -{a},{b} +{c},{d + delta} @@"

s, n = re.subn(r"@@ -(\d+),(\d+) \+(\d+),(\d+) @@", bump, s, count=1)
assert n == 1, f"expected 1 hunk header in {p}, got {n}"

open(p, "w").write(s)
print(f"OK: injected fbcon_dsi_flush() into {p} (+{delta} lines)")
