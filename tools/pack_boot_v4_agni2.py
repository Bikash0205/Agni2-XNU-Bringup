#!/usr/bin/env python3
"""Pack a freestanding MT6877 shim + SWEETXNU payload into LXX504's stock
40 MiB Android boot image v4 while preserving:
  - exact stock header (header_version=4, header_size=1584, page_size=4096)
  - exact stock kernel_size (14,623,212 B gzip, FEXTRA padded, no trailing 0s)
  - exact stock tail & AVBf footer at 0x27fffc0

Adapted from ruby-ios-bringup/tools/image/pack_boot.py (which assumes v2).
"""
import argparse
import hashlib
import os
import struct
import zlib

V4_PAGE = 4096


def parse_int(v: str) -> int:
    return int(v, 0)


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def filler_bytes(seed: int, size: int) -> bytes:
    out = bytearray()
    ctr = 0
    while len(out) < size:
        out += hashlib.sha256(struct.pack("<QQ", seed, ctr)).digest()
        ctr += 1
    return bytes(out[:size])


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--base", required=True, help="stock 40 MiB v4 boot.img")
    ap.add_argument("--image", required=True, help="raw Image (shim + SWEETXNU payload appended at _end)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--seed", type=parse_int, default=0x504)
    args = ap.parse_args()

    base = bytearray(open(args.base, "rb").read())
    image = open(args.image, "rb").read()

    if base[:8] != b"ANDROID!":
        raise SystemExit("not an Android boot image")
    ksize, _rsz, _osv, hdr_sz, _r0, _r1, _r2, _r3, hdr_ver = struct.unpack_from("<9I", base, 8)
    if hdr_ver != 4:
        raise SystemExit(f"expected header_version=4, got v{hdr_ver}")

    raw = zlib.decompress(bytes(base[V4_PAGE : V4_PAGE + ksize]), 16 + zlib.MAX_WBITS)
    if image[0x38:0x3C] != b"ARM\x64":
        raise SystemExit(f"ARM64 magic missing in input Image: {image[0x38:0x3C]!r}")
    if len(image) > len(raw):
        raise SystemExit(f"Image ({len(image)}) > stock raw kernel buffer ({len(raw)})")

    target = ksize - 20
    # Start filler right after the Image on a 64 KiB boundary so it never touches payload
    fill_off = (len(image) + 0xFFFF) & ~0xFFFF
    max_fill = len(raw) - fill_off
    filler_all = filler_bytes(args.seed, max_fill)
    # Estimate initial filler length from compressed size of image alone
    co0 = zlib.compressobj(9, zlib.DEFLATED, -15)
    base_def = len(co0.compress(image) + co0.flush())
    filler = max(0, min(max_fill, target - base_def - 4096))

    deflate = b""
    extra = -1
    buf = None
    for _ in range(64):
        if filler < 0 or filler > max_fill:
            raise SystemExit(f"filler {filler} out of range (max {max_fill})")
        buf = bytearray(len(raw))
        buf[: len(image)] = image
        buf[fill_off : fill_off + filler] = filler_all[:filler]
        co = zlib.compressobj(9, zlib.DEFLATED, -15)
        deflate = co.compress(bytes(buf)) + co.flush()
        extra = target - len(deflate)
        if 0 <= extra <= 0xFFFF:
            break
        if extra < 0:
            filler -= (-extra) + 4096
        else:
            filler += (extra - 0xFFFF) + 4096
    else:
        raise SystemExit(f"cannot size-match gzip: deflate={len(deflate)} target={target} extra={extra}")

    gz_hdr = b"\x1f\x8b\x08\x04" + b"\x00" * 4 + b"\x02\x03" + struct.pack("<H", extra)
    gz_ftr = struct.pack("<II", zlib.crc32(buf) & 0xFFFFFFFF, len(buf) & 0xFFFFFFFF)
    gz = gz_hdr + b"\x00" * extra + deflate + gz_ftr
    assert len(gz) == ksize, f"gz {len(gz)} != {ksize}"

    out = bytearray(base)
    out[V4_PAGE : V4_PAGE + ksize] = gz

    # Strict round-trip checks
    check = zlib.decompress(bytes(out[V4_PAGE : V4_PAGE + ksize]), 16 + zlib.MAX_WBITS)
    assert check[: len(image)] == image, "Image readback mismatch"
    assert out[V4_PAGE + ksize :] == base[V4_PAGE + ksize :], "tail/AVBf modified!"

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "wb") as f:
        f.write(out)

    avb_off = out.rfind(b"AVBf")
    print(f"OK [stock-layout v4]: {args.out}")
    print(f"  size     : {len(out)} B ({len(out)/1048576:.2f} MiB)")
    print(f"  header   : v{hdr_ver} hdr_sz={hdr_sz} page={V4_PAGE} kernel_size={ksize} (unchanged)")
    print(f"  raw      : {len(raw)} B (image={len(image)} B, fill_off=0x{fill_off:x}, filler={filler} B, extra={extra} B)")
    print(f"  AVBf     : offset 0x{avb_off:x} (exact byte-match with stock)")
    print(f"  sha256   : {sha256(out)}")


if __name__ == "__main__":
    main()
