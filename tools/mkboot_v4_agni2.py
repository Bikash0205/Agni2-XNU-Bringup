#!/usr/bin/env python3
"""Offline Android boot image v4 packer for Lava Agni 2 5G (LXX504, MT6877).

Unlike ruby-ios-bringup's src/bringup/build_full_a.py (which assumes boot
image header v2 with page size at offset 36 and 128 MiB boot_a), LXX504 uses:
  - Android boot image header v4 (header_size=1584, page_size=4096 fixed)
  - 40 MiB (41,943,040 bytes) boot_a partition
  - gzip-compressed ARM64 kernel image (magic 'ARMd' at 0x38)
  - ramdisk lives in init_boot_a; DTBs live in vendor_boot_a (x0=0x47c80000)

This tool NEVER flashes anything. It builds and round-trip verifies images
offline only.
"""
import argparse
import os
import struct
import zlib

BOOT_MAGIC = b"ANDROID!"
V4_PAGE_SIZE = 4096
V4_HEADER_SIZE = 1584
LXX504_BOOT_SIZE = 40 * 1024 * 1024  # 41,943,040 bytes


def parse_int(val: str) -> int:
    return int(val, 0)


def read_v4_header(img: bytes) -> dict:
    if img[:8] != BOOT_MAGIC:
        raise SystemExit("Not an Android boot image (bad ANDROID! magic)")
    k_sz, r_sz, os_ver, hdr_sz, _r0, _r1, _r2, _r3, hdr_ver = struct.unpack_from(
        "<9I", img, 8
    )
    if hdr_ver != 4:
        raise SystemExit(
            f"Expected boot header_version=4 for LXX504, got v{hdr_ver}"
        )
    return {
        "kernel_size": k_sz,
        "ramdisk_size": r_sz,
        "os_version": os_ver,
        "header_size": hdr_sz,
        "header_version": hdr_ver,
        "page_size": V4_PAGE_SIZE,
    }


def pad_to(data: bytes, align: int) -> bytes:
    rem = len(data) % align
    return data if rem == 0 else data + b"\x00" * (align - rem)


def cmd_inspect(args: argparse.Namespace) -> None:
    data = open(args.base, "rb").read()
    hdr = read_v4_header(data)
    print(f"File: {args.base} ({len(data)} bytes, {len(data)/1048576:.2f} MiB)")
    print(f"Header: v{hdr['header_version']} hdr_sz={hdr['header_size']} page={hdr['page_size']}")
    print(f"kernel_size={hdr['kernel_size']} ramdisk_size={hdr['ramdisk_size']} os_version=0x{hdr['os_version']:08x}")
    comp = data[V4_PAGE_SIZE : V4_PAGE_SIZE + hdr["kernel_size"]]
    if comp[:2] == b"\x1f\x8b":
        raw = zlib.decompress(comp, 16 + zlib.MAX_WBITS)
        print(f"Kernel: gzip -> {len(raw)} bytes ({len(raw)/1048576:.2f} MiB), ARM64 magic={raw[0x38:0x3c]!r}")
    else:
        print(f"Kernel: uncompressed/other, head={comp[:8].hex()}")
    avb_off = data.rfind(b"AVBf")
    print(f"AVB footer ('AVBf'): {'not found' if avb_off < 0 else f'offset {avb_off} (0x{avb_off:x})'}")


def cmd_inject(args: argparse.Namespace) -> None:
    img = bytearray(open(args.base, "rb").read())
    payload = open(args.payload, "rb").read()
    hdr = read_v4_header(bytes(img))
    k_sz = hdr["kernel_size"]

    comp = bytes(img[V4_PAGE_SIZE : V4_PAGE_SIZE + k_sz])
    if comp[:2] != b"\x1f\x8b":
        raise SystemExit("Stock kernel is not gzip-compressed")
    raw = zlib.decompress(comp, 16 + zlib.MAX_WBITS)
    if raw[0x38:0x3C] != b"ARM\x64":
        raise SystemExit(f"ARM64 magic missing at 0x38: {raw[0x38:0x3C].hex()}")
    if args.payload_off % 4 != 0:
        raise SystemExit("--payload-off must be 4-byte aligned")
    if args.payload_off + len(payload) > len(raw):
        raise SystemExit("Payload exceeds decompressed kernel buffer size")

    mod = bytearray(raw)
    # AArch64 unconditional branch B #payload_off
    branch = 0x14000000 | (args.payload_off // 4)
    mod[0:4] = struct.pack("<I", branch)
    mod[args.payload_off : args.payload_off + len(payload)] = payload

    co = zlib.compressobj(9, zlib.DEFLATED, -15)
    deflate = co.compress(bytes(mod)) + co.flush()
    extra_len = k_sz - 20 - len(deflate)
    if extra_len < 0 or extra_len > 0xFFFF:
        raise SystemExit(
            f"Cannot size-match gzip into {k_sz} bytes: deflate={len(deflate)}, extra={extra_len}"
        )

    gz_hdr = b"\x1f\x8b\x08\x04" + b"\x00" * 4 + b"\x02\x03" + struct.pack("<H", extra_len)
    gz_ftr = struct.pack("<II", zlib.crc32(mod) & 0xFFFFFFFF, len(mod) & 0xFFFFFFFF)
    gz = gz_hdr + b"\x00" * extra_len + deflate + gz_ftr
    assert len(gz) == k_sz

    img[V4_PAGE_SIZE : V4_PAGE_SIZE + k_sz] = gz
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "wb") as f:
        f.write(img)

    # Round-trip verify
    check_raw = zlib.decompress(bytes(img[V4_PAGE_SIZE : V4_PAGE_SIZE + k_sz]), 16 + zlib.MAX_WBITS)
    assert check_raw[0x38:0x3C] == b"ARM\x64"
    assert struct.unpack_from("<I", check_raw, 0)[0] == branch
    assert check_raw[args.payload_off : args.payload_off + len(payload)] == payload
    print(f"OK [inject]: {args.out} ({len(img)} bytes, exact v4 size match)")
    print(f"  kernel_size={k_sz} (gzip extra={extra_len}), raw={len(mod)}")
    print(f"  branch=0x{branch:08x} -> payload_off=0x{args.payload_off:x} ({len(payload)} bytes)")


def cmd_wrap(args: argparse.Namespace) -> None:
    payload = open(args.payload, "rb").read()
    if args.arm64_header:
        # 4 KiB ARM64 Linux Image header matching fb_probe.ld base 0x40081000
        hdr64 = bytearray(0x1000)
        struct.pack_into("<I", hdr64, 0x00, 0x14000400)  # b #0x1000
        struct.pack_into("<Q", hdr64, 0x08, 0x00080000)  # text_offset (512 KiB)
        struct.pack_into("<Q", hdr64, 0x10, 0x1000 + len(payload))  # image_size
        hdr64[0x38:0x3C] = b"ARM\x64"
        payload = bytes(hdr64) + payload
    if args.no_gzip:
        kernel = payload
    else:
        co = zlib.compressobj(9, zlib.DEFLATED, 16 + zlib.MAX_WBITS)
        kernel = co.compress(payload) + co.flush()

    hdr = bytearray(V4_HEADER_SIZE)
    hdr[0:8] = BOOT_MAGIC
    struct.pack_into(
        "<9I",
        hdr,
        8,
        len(kernel),
        0,  # ramdisk_size (in init_boot_a)
        0,  # os_version
        V4_HEADER_SIZE,
        0,
        0,
        0,
        0,
        4,  # header_version = 4
    )
    image = pad_to(bytes(hdr), V4_PAGE_SIZE) + pad_to(kernel, V4_PAGE_SIZE)
    if args.pad_partition:
        if len(image) > LXX504_BOOT_SIZE:
            raise SystemExit(
                f"Image ({len(image)} bytes) exceeds LXX504 40 MiB boot_a ({LXX504_BOOT_SIZE})"
            )
        image += b"\x00" * (LXX504_BOOT_SIZE - len(image))

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "wb") as f:
        f.write(image)

    v = read_v4_header(image)
    print(f"OK [wrap]: {args.out} ({len(image)} bytes, {len(image)/1048576:.2f} MiB)")
    print(f"  Header: v{v['header_version']} hdr_sz={v['header_size']} page={v['page_size']} kernel_size={v['kernel_size']}")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_ins = sub.add_parser("inspect", help="Inspect an Android boot image v4")
    p_ins.add_argument("--base", required=True)
    p_ins.set_defaults(func=cmd_inspect)

    p_inj = sub.add_parser("inject", help="Inject AArch64 payload into stock gzipped ARM64 kernel slot")
    p_inj.add_argument("--base", required=True)
    p_inj.add_argument("--payload", required=True)
    p_inj.add_argument("--out", required=True)
    p_inj.add_argument("--payload-off", type=parse_int, default=0x1000)
    p_inj.set_defaults(func=cmd_inject)

    p_wrp = sub.add_parser("wrap", help="Wrap standalone payload/kernel into a fresh v4 boot image")
    p_wrp.add_argument("--payload", required=True)
    p_wrp.add_argument("--out", required=True)
    p_wrp.add_argument("--no-gzip", action="store_true")
    p_wrp.add_argument("--arm64-header", action="store_true", help="Prepend 4 KiB ARM64 Image header (b #0x1000, ARMd)")
    p_wrp.add_argument("--pad-partition", action="store_true", help="Pad output to 40 MiB LXX504 boot_a size")
    p_wrp.set_defaults(func=cmd_wrap)

    args = ap.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
