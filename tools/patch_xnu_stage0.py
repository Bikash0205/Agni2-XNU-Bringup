#!/usr/bin/env python3
"""Patch XNU's entry NOP sled (entry_pa + 0x04..0x60) in payload_lxx504.bin with
a tiny position-independent Stage 0 probe that:
  1. Preserves x0 (boot_args_pa) in x19.
  2. Paints a 200x100 bright WHITE box at (0x7c406000 + 2200*4320).
  3. Flushes DISP_MUTEX0 (0x14001020) + DSI0_START (0x14013000).
  4. Restores x0 from x19 and branches to XNU's original _start (+0x1c64).

Zero CI wait, zero touching XNU segments outside the dead NOP sled!
"""
import os
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PAYLOAD = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "out", "payload_lxx504.bin")
OUT = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "out", "payload_lxx504_stage0.bin")

b = bytearray(open(PAYLOAD, "rb").read())
ver, nsegs = struct.unpack_from("<II", b, 8)
vb, eva, ao, asz, ke, pb, ms = struct.unpack_from("<7Q", b, 0x10)

entry_fileoff = None
for i in range(nsegs):
    vm, vs, fo, fs = struct.unpack_from("<4Q", b, 0x2a8 + i * 32)
    if vm <= eva < vm + fs:
        entry_fileoff = fo + (eva - vm)
        break
assert entry_fileoff is not None, "entry_va not found in segments"

orig_b = struct.unpack_from("<I", b, entry_fileoff)[0]
assert (orig_b & 0xFC000000) == 0x14000000, f"expected B at entry, got 0x{orig_b:08x}"
orig_imm = orig_b & 0x03FFFFFF
orig_target_off = orig_imm * 4
print(f"entry @ fileoff=0x{entry_fileoff:x}, orig_b=0x{orig_b:08x} (-> +0x{orig_target_off:x})")

# Verify enough dead NOPs (0xd503201f) follow entry
nop_count = 0
while nop_count < 64 and struct.unpack_from("<I", b, entry_fileoff + 4 + nop_count * 4)[0] == 0xD503201F:
    nop_count += 1
print(f"dead NOP sled length: {nop_count} instructions ({nop_count * 4} bytes)")
assert nop_count >= 32, f"need >= 32 NOPs, found {nop_count}"

# Assemble tiny pure-ARM64 trampoline at entry_fileoff + 4
asm = f"""
    .text
    .globl _stub
_stub:
    mov x19, x0
    /* 0x7c406000 + 2200*4320 = 0x7cd1a800 */
    movz x0, #0xa800
    movk x0, #0x7cd1, lsl #16
    movn w1, #0
    mov  x2, #100
    mov  x4, #4320
1:  mov  x3, #200
    mov  x5, x0
2:  str  w1, [x5], #4
    subs x3, x3, #1
    b.ne 2b
    add  x0, x0, x4
    subs x2, x2, #1
    b.ne 1b
    dsb  sy
    /* DISP_MUTEX0 = 0x14001020 */
    movz x0, #0x1020
    movk x0, #0x1400, lsl #16
    mov  w1, #1
    str  w1, [x0]
    /* DSI0_START = 0x14013000 */
    movz x0, #0x3000
    movk x0, #0x1401, lsl #16
    ldr  w1, [x0]
    bic  w1, w1, #1
    str  w1, [x0]
    dsb  sy
    orr  w1, w1, #1
    str  w1, [x0]
    dsb  sy
    mov  x0, x19
    b    _end_stub
_end_stub:
    nop
"""
open("/tmp/s0_stub.S", "w").write(asm)
subprocess.check_call(["clang", "--target=aarch64-none-elf", "-c", "/tmp/s0_stub.S", "-o", "/tmp/s0_stub.o"])
subprocess.check_call(["/usr/bin/llvm-objcopy-21", "-O", "binary", "/tmp/s0_stub.o", "/tmp/s0_stub.bin"])
stub = bytearray(open("/tmp/s0_stub.bin", "rb").read())
# Patch final branch (`b _end_stub`) to jump straight to orig_target_off
stub_len_insns = len(stub) // 4
assert stub_len_insns <= nop_count, f"stub too big: {stub_len_insns} > {nop_count}"
last_b_off = (stub_len_insns - 2) * 4  # before trailing nop
delta_insns = (orig_target_off - (4 + last_b_off)) // 4
struct.pack_into("<I", stub, last_b_off, 0x14000000 | (delta_insns & 0x03FFFFFF))
stub = stub[:-4]  # drop trailing nop

# Write entry -> +4 and stub at entry + 4
struct.pack_into("<I", b, entry_fileoff, 0x14000001)  # b +4
b[entry_fileoff + 4 : entry_fileoff + 4 + len(stub)] = stub

with open(OUT, "wb") as f:
    f.write(b)
print(f"OK: patched {len(stub)} B Stage 0 white 200x100 + DSI0 flush -> {OUT}")
print(f"    entry (+0x00) -> +0x04 -> stub ({len(stub)//4} insns) -> XNU _start (+0x{orig_target_off:x})")
