#!/usr/bin/env python3
"""Build Test 15:
  - Installs a minimal 16-entry EL1 exception vector table at 0x50000800
    (aligned 0x800, clear of XNU segments at 0x51004000+).
  - On ANY unexpected exception before XNU installs LowExceptionVectorBase,
    paints the top half of 0x7c406000 (pitch 4320) bright YELLOW (#FFFF00)
    and flushes DISP_MUTEX0 + DSI0_START!
  - Paints bottom half MAGENTA (#FF00FF), flushes, and jumps to XNU _start (+0x1c64).
"""
import os
import struct
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PAYLOAD = os.path.join(ROOT, "out", "payload_lxx504.bin")
OUT = os.path.join(ROOT, "out", "payload_lxx504_exc.bin")

b = bytearray(open(PAYLOAD, "rb").read())
ver, nsegs = struct.unpack_from("<II", b, 8)
vb, eva, ao, asz, ke, pb, ms = struct.unpack_from("<7Q", b, 0x10)
entry_fileoff = None
for i in range(nsegs):
    vm, vs, fo, fs = struct.unpack_from("<4Q", b, 0x2a8 + i * 32)
    if vm <= eva < vm + fs:
        entry_fileoff = fo + (eva - vm)
        break
assert entry_fileoff is not None
orig_b = struct.unpack_from("<I", b, entry_fileoff)[0]
orig_target_off = (orig_b & 0x03FFFFFF) * 4

# Tiny exception stub + 16-entry vector table written to 0x50000800 by entry trampoline
# Even simpler: put vector handler inline inside the 64-NOP sled? 16*128B > 256B.
# So copy 16*b_handler directly to 0x50000800 at runtime!
asm = """
    .text
    .globl _stub
_stub:
    mov  x19, x0
    /* Build 16-entry vector table at 0x50000800: every slot jumps to 0x50001000 */
    movz x0, #0x0800
    movk x0, #0x5000, lsl #16
    mov  x1, x0
    /* Branch offset from slot i (0x50000800 + i*0x80) to 0x50001000 */
    mov  w2, #16
    movz w3, #0x0200            /* (0x800)/4 = 0x200 insns */
    movk w3, #0x1400, lsl #16   /* B opcode */
1:  str  w3, [x1]
    add  x1, x1, #0x80
    sub  w3, w3, #0x20          /* next slot is 0x80 bytes closer */
    subs w2, w2, #1
    b.ne 1b
    /* Copy yellow-screen handler from _exc_handler -> 0x50001000 */
    adr  x1, _exc_handler
    movz x2, #0x1000
    movk x2, #0x5000, lsl #16
    mov  w3, #32
2:  ldr  w4, [x1], #4
    str  w4, [x2], #4
    subs w3, w3, #1
    b.ne 2b
    dsb  sy
    ic   iallu
    dsb  sy
    isb
    msr  vbar_el1, x0
    isb
    /* Bottom half MAGENTA omitted (already proven); jump right into XNU with vbar_el1 armed! */
    mov  x0, x19
    b    _end_stub
_exc_handler:
    /* Paint TOP half bright YELLOW (#FFFF00) + flush DSI0 and spin */
    movz x0, #0x6000
    movk x0, #0x7c40, lsl #16
    movz w1, #0xff00
    movk w1, #0xffff, lsl #16
    mov  x2, #1200
    mov  x4, #4320
5:  mov  x3, #1080
    mov  x5, x0
6:  str  w1, [x5], #4
    subs x3, x3, #1
    b.ne 6b
    add  x0, x0, x4
    subs x2, x2, #1
    b.ne 5b
    dsb  sy
    movz x0, #0x1020
    movk x0, #0x1400, lsl #16
    mov  w1, #1
    str  w1, [x0]
    movz x0, #0x3000
    movk x0, #0x1401, lsl #16
    ldr  w1, [x0]
    bic  w1, w1, #1
    str  w1, [x0]
    dsb  sy
    orr  w1, w1, #1
    str  w1, [x0]
7:  b    7b
_end_stub:
    nop
"""
open("/tmp/exc_stub.S", "w").write(asm)
subprocess.check_call(["clang", "--target=aarch64-none-elf", "-c", "/tmp/exc_stub.S", "-o", "/tmp/exc_stub.o"])
subprocess.check_call(["/usr/bin/llvm-objcopy-21", "-O", "binary", "/tmp/exc_stub.o", "/tmp/exc_stub.bin"])
stub = bytearray(open("/tmp/exc_stub.bin", "rb").read())
print(f"stub size: {len(stub)} B ({len(stub)//4} insns)")
# Note: only 64 NOPs (256 B) exist at entry+4; keep exc_stub placed right in payload tail?
# Actually check how many NOPs fit!
assert len(stub) <= 256, f"stub {len(stub)} B > 256 B NOP sled!"
# Patch the branch right before _exc_handler (`b _end_stub`)
# Find last branch opcode 0x140000xx before _exc_handler
patched = False
for off in range(0, len(stub) - 4, 4):
    w = struct.unpack_from("<I", stub, off)[0]
    if (w & 0xFC000000) == 0x14000000 and ((w & 0x03FFFFFF) * 4 + off) == len(stub) - 4:
        delta = (orig_target_off - (4 + off)) // 4
        struct.pack_into("<I", stub, off, 0x14000000 | (delta & 0x03FFFFFF))
        print(f"patched b _end_stub at stub+0x{off:x} -> XNU _start (+0x{orig_target_off:x})")
        patched = True
        break
assert patched, "could not find b _end_stub"
stub = stub[:-4]
struct.pack_into("<I", b, entry_fileoff, 0x14000001)
b[entry_fileoff + 4 : entry_fileoff + 4 + len(stub)] = stub
open(OUT, "wb").write(b)
print(f"OK: Test 15 payload written -> {OUT}")
