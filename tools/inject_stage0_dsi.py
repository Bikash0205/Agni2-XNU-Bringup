#!/usr/bin/env python3
"""Inject LXX504 (MT6877) Stage 0 marker + DISP_MUTEX0/DSI0_START flush into 0010 patch.

Removes the `#if defined(SWEET)` guard around Stage 0 so it compiles
unconditionally into XNU's arm64 start.s (verified against Run 6 binary where
`#if defined(SWEET)` evaluated false).
"""
import re
import sys

p = sys.argv[1] if len(sys.argv) > 1 else "dxb/patches/0010-sweet-early-framebuffer-debug.patch"
s = open(p, "r").read()

old_head = "+#if defined(SWEET)\n+\t/* Stage 0: white 64x32 band, no stack or page tables needed. */"
new_head = "+\t/* LXX504 Stage 0 (unconditional): white 200x100 band, no stack or MMU needed. */"
assert old_head in s, f"Stage 0 start anchor not found in {p}!"
s = s.replace(old_head, new_head, 1)

# Make Stage 0 band impossible to miss (200x100 white box at y=2200..2300)
s = s.replace("2368 * 4320", "2200 * 4320", 1)
s = s.replace("2368 * 4352", "2200 * 4320", 1)
s = s.replace("+	mov		x2, #32", "+	mov		x2, #100", 1)
s = s.replace("+	mov		x3, #64", "+	mov		x3, #200", 1)

old_tail = "+\tsubs\tx2, x2, #1\n+\tb.ne\tLsweet_mark_row\n+\tdsb\t\tsy\n+#endif"
new_tail = (
    "+\tsubs\tx2, x2, #1\n"
    "+\tb.ne\tLsweet_mark_row\n"
    "+\tdsb\t\tsy\n"
    "+\tMOV64\tx0, 0x14001020\n"
    "+\tmov\t\tw1, #1\n"
    "+\tstr\t\tw1, [x0]\n"
    "+\tMOV64\tx0, 0x14013000\n"
    "+\tldr\t\tw1, [x0]\n"
    "+\tbic\t\tw1, w1, #1\n"
    "+\tstr\t\tw1, [x0]\n"
    "+\tdsb\t\tsy\n"
    "+\torr\t\tw1, w1, #1\n"
    "+\tstr\t\tw1, [x0]\n"
    "+\tdsb\t\tsy"
)
assert old_tail in s, f"Stage 0 tail anchor not found in {p}!"
s = s.replace(old_tail, new_tail, 1)

# Net line delta in hunk 1: removed 2 (#if/#endif), added 11 = +9
def bump(m):
    a, b, c, d = map(int, m.groups())
    return f"@@ -{a},{b} +{c},{d + 9} @@"

s, n = re.subn(r"@@ -(\d+),(\d+) \+(\d+),(\d+) @@", bump, s, count=1)
assert n == 1, f"Expected 1 hunk header match in {p}, got {n}"

open(p, "w").write(s)
print(f"OK: injected unconditional Stage 0 white 200x100 + DSI0 flush into {p} (+9 lines)")
