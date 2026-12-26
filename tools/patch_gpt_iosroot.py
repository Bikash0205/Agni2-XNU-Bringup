#!/usr/bin/env python3
"""Carve a 16.00 GiB Apple_HFS `iosroot` partition off the tail of `userdata`
in LXX504's CRC-verified GPT backup (leaving `mrdump`, `flashinfo`, and every
device-unique partition 100% untouched).
"""
import struct
import uuid
import zlib
from pathlib import Path

BLOCK = 4096
IOSROOT_SIZE = 16 * 1024 * 1024 * 1024  # 16.00 GiB
IOSROOT_LBAS = IOSROOT_SIZE // BLOCK    # 0x400000
APPLE_HFS_GUID = uuid.UUID("48465300-0000-11AA-AA11-00306543ECAC")

LIVE = Path("/home/bikash/Downloads/Antigravity Projects/Agni2-XNU-Bringup/out/live")
orig = bytearray((LIVE / "gpt.bin").read_bytes())
assert len(orig) == 33 * BLOCK

hdr = bytearray(orig[BLOCK:BLOCK + 92])
sig, rev, hsz, hcrc, rsv, cur_lba, alt_lba, first_u, last_u = struct.unpack_from("<8sIIIIQQQQ", hdr, 0)
pe_lba, num_pe, pe_sz, pe_crc = struct.unpack_from("<QIII", hdr, 72)
assert sig == b"EFI PART" and cur_lba == 1 and pe_lba == 2 and num_pe == 128 and pe_sz == 128
assert zlib.crc32(hdr[:16] + b"\x00\x00\x00\x00" + hdr[20:]) == hcrc

pe_off = pe_lba * BLOCK
pe = bytearray(orig[pe_off:pe_off + num_pe * pe_sz])
assert zlib.crc32(pe) == pe_crc

# Verify slot 58 is userdata, 59 is mrdump, 60 is flashinfo, 61 is empty.
def entry_name(idx):
    e = pe[idx * pe_sz:(idx + 1) * pe_sz]
    return e[56:128].decode("utf-16le").rstrip("\x00")

assert entry_name(58) == "userdata"
assert entry_name(59) == "mrdump"
assert entry_name(60) == "flashinfo"
assert pe[61 * pe_sz:61 * pe_sz + 16] == b"\x00" * 16

ud_first, ud_last, ud_attr = struct.unpack_from("<QQQ", pe, 58 * pe_sz + 32)
new_ud_last = ud_last - IOSROOT_LBAS
ios_first = new_ud_last + 1
ios_last = ud_last
assert ios_last - ios_first + 1 == IOSROOT_LBAS
assert new_ud_last > ud_first

# Shrink userdata
struct.pack_into("<Q", pe, 58 * pe_sz + 40, new_ud_last)

# Create iosroot in slot 61
e61 = bytearray(pe_sz)
e61[0:16] = APPLE_HFS_GUID.bytes_le
e61[16:32] = uuid.uuid4().bytes_le
struct.pack_into("<QQQ", e61, 32, ios_first, ios_last, 0)
name_bytes = "iosroot".encode("utf-16le")
e61[56:56 + len(name_bytes)] = name_bytes
pe[61 * pe_sz:62 * pe_sz] = e61

new_pe_crc = zlib.crc32(pe)

# Primary GPT (LBA 0..32)
phdr = bytearray(hdr)
struct.pack_into("<I", phdr, 88, new_pe_crc)
struct.pack_into("<I", phdr, 16, 0)
struct.pack_into("<I", phdr, 16, zlib.crc32(phdr))

out_pri = bytearray(orig)
out_pri[BLOCK:BLOCK + 92] = phdr
out_pri[pe_off:pe_off + len(pe)] = pe

# Backup GPT (entries at alt_lba - 4, header at alt_lba)
bk_pe_lba = alt_lba - (len(pe) // BLOCK)
bhdr = bytearray(hdr)
struct.pack_into("<QQ", bhdr, 24, alt_lba, 1)      # cur_lba=alt_lba, alt_lba=1
struct.pack_into("<Q", bhdr, 72, bk_pe_lba)
struct.pack_into("<I", bhdr, 88, new_pe_crc)
struct.pack_into("<I", bhdr, 16, 0)
struct.pack_into("<I", bhdr, 16, zlib.crc32(bhdr))
bk_hdr_sec = bytearray(BLOCK)
bk_hdr_sec[:92] = bhdr

# Verify zero corruption on primary and backup
assert zlib.crc32(out_pri[pe_off:pe_off + len(pe)]) == new_pe_crc
assert zlib.crc32(out_pri[BLOCK:BLOCK + 16] + b"\x00\x00\x00\x00" + out_pri[BLOCK + 20:BLOCK + 92]) == struct.unpack_from("<I", phdr, 16)[0]
assert zlib.crc32(bk_hdr_sec[:16] + b"\x00\x00\x00\x00" + bk_hdr_sec[20:92]) == struct.unpack_from("<I", bhdr, 16)[0]

(LIVE / "gpt_iosroot_primary.bin").write_bytes(out_pri)
(LIVE / "gpt_iosroot_backup_entries.bin").write_bytes(pe)
(LIVE / "gpt_iosroot_backup_hdr.bin").write_bytes(bk_hdr_sec)

print(f"OK userdata : LBA {hex(ud_first)}..{hex(new_ud_last)} (off {hex(ud_first*BLOCK)}, len {hex((new_ud_last-ud_first+1)*BLOCK)})")
print(f"OK iosroot  : LBA {hex(ios_first)}..{hex(ios_last)} (off {hex(ios_first*BLOCK)}, len {hex(IOSROOT_SIZE)})")
print(f"OK mrdump   : untouched")
print(f"OK flashinfo: untouched")
print(f"OK bk_pe_lba: {hex(bk_pe_lba)} (off {hex(bk_pe_lba*BLOCK)}, len {len(pe)} B)")
print(f"OK bk_hdr   : {hex(alt_lba)} (off {hex(alt_lba*BLOCK)}, len {BLOCK} B)")
print(f"OK pe_crc   : {hex(new_pe_crc)}")
