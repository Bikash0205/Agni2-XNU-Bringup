#!/usr/bin/env python3
"""Reusable VA->PA safe top-half color probe at any XNU virtual address.
Usage: build_va_probe.py --va 0xfffffe0007bbfbfc --color 0xffffff00 --out out/test20.img
"""
import argparse
import os
import struct
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE_BOOT = "/home/bikash/Downloads/Antigravity Projects/Lava Rom Port/base/boot.img"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--va", type=lambda x: int(x, 0), required=True)
    ap.add_argument("--color", type=lambda x: int(x, 0), default=0xFFFFFF00)
    ap.add_argument("--out", required=True)
    ap.add_argument("--payload", default=os.path.join(ROOT, "out", "payload_lxx504.bin"))
    args = ap.parse_args()

    b = bytearray(open(args.payload, "rb").read())
    ver, nsegs = struct.unpack_from("<II", b, 8)
    vb, eva, ao, asz, ke, pb, ms = struct.unpack_from("<7Q", b, 0x10)

    def va_to_fo(va):
        for i in range(nsegs):
            vm, vs, fo, fs = struct.unpack_from("<4Q", b, 0x2a8 + i * 32)
            if vm <= va < vm + fs:
                return fo + (va - vm)
        raise SystemExit(f"VA 0x{va:x} not found")

    entry_fo = va_to_fo(eva)
    tgt_fo = va_to_fo(args.va)
    lo = args.color & 0xFFFF
    hi = (args.color >> 16) & 0xFFFF

    asm = f"""
    .text
    .globl _stub
_stub:
    adr  x0, _pa_code
    movz x1, #0x0000
    movk x1, #0xfe00, lsl #32
    movk x1, #0xffff, lsl #48
    movz x2, #0x0600, lsl #16
    orr  x1, x1, x2
    sub  x0, x0, x1
    movz x2, #0x5000, lsl #16
    add  x0, x0, x2
    br   x0
_pa_code:
    mrs  x0, sctlr_el1
    bic  x0, x0, #1
    bic  x0, x0, #4
    msr  sctlr_el1, x0
    isb
    movz x0, #0x6000
    movk x0, #0x7c40, lsl #16
    movz w1, #0x{lo:04x}
    movk w1, #0x{hi:04x}, lsl #16
    mov  x2, #1200
    mov  x4, #4320
1:  mov  x3, #1080
    mov  x5, x0
2:  str  w1, [x5], #4
    subs x3, x3, #1
    b.ne 2b
    add  x0, x0, x4
    subs x2, x2, #1
    b.ne 1b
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
    dsb  sy
3:  wfe
    b    3b
"""
    open("/tmp/vp.S", "w").write(asm)
    subprocess.check_call(["clang", "--target=aarch64-none-elf", "-c", "/tmp/vp.S", "-o", "/tmp/vp.o"])
    subprocess.check_call(["/usr/bin/llvm-objcopy-21", "-O", "binary", "/tmp/vp.o", "/tmp/vp.bin"])
    stub = bytearray(open("/tmp/vp.bin", "rb").read())
    os.remove("/tmp/vp.S"); os.remove("/tmp/vp.o"); os.remove("/tmp/vp.bin")
    assert len(stub) <= 256, f"stub too big: {len(stub)}"
    b[entry_fo + 4 : entry_fo + 4 + len(stub)] = stub
    delta = ((entry_fo + 4) - tgt_fo) // 4
    struct.pack_into("<I", b, tgt_fo, 0x14000000 | (delta & 0x03FFFFFF))
    tmp_pay = os.path.join(ROOT, "out", "payload_lxx504_probe.bin")
    open(tmp_pay, "wb").write(b)
    subprocess.check_call([os.path.join(ROOT, "xnu_loader", "build.sh"), tmp_pay])
    subprocess.check_call([
        "python3", os.path.join(ROOT, "tools", "pack_boot_v4_agni2.py"),
        "--base", BASE_BOOT,
        "--image", os.path.join(ROOT, "out", "Image_xnu_lxx504"),
        "--out", args.out,
    ])
    print(f"OK: probe @ 0x{args.va:x} (color 0x{args.color:08x}) -> {args.out}")


if __name__ == "__main__":
    main()
