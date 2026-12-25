#!/usr/bin/env python3
"""Inject LXX504 (MT6877) Stage 0 DISP_MUTEX0 + DSI0_START flush into 0010 patch."""
import re
import sys

p = sys.argv[1] if len(sys.argv) > 1 else "dxb/patches/0010-sweet-early-framebuffer-debug.patch"
s = open(p, "r").read()

old = "+\tsubs\tx2, x2, #1\n+\tb.ne\tLsweet_mark_row\n+\tdsb\t\tsy\n+#endif"
new = (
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
    "+\tdsb\t\tsy\n"
    "+#endif"
)

assert old in s, f"Stage 0 anchor not found in {p}!"
s = s.replace(old, new, 1)

def bump(m):
    a, b, c, d = map(int, m.groups())
    return f"@@ -{a},{b} +{c},{d + 11} @@"

s, n = re.subn(r"@@ -(\d+),(\d+) \+(\d+),(\d+) @@", bump, s, count=1)
assert n == 1, f"Expected 1 hunk header match in {p}, got {n}"

open(p, "w").write(s)
print(f"OK: injected Stage 0 DSI0 flush into {p} (+11 lines)")
