#!/usr/bin/env python3
"""Wire shim/lxx504_goodix_i2c0.c into the darwin-xnu-build patchset.

Leaves 0085..0177 completely untouched so zero earlier context hunks break:
  1. Redirects sweet_ufs_init() inside 0178-ruby-eint-child-oneshot.patch
     to call lxx504_goodix_i2c0_init() directly (no RubyEINT dependency).
  2. Emits dxb/patches/0372-lxx504-goodix-i2c0.patch containing:
     - bsd/conf/files entry for bsd/dev/lxx504_goodix_i2c0.c
     - new file bsd/dev/lxx504_goodix_i2c0.c
"""
import pathlib
import sys

patches_dir = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else "dxb/patches")
src_path = pathlib.Path(sys.argv[2] if len(sys.argv) > 2 else "shim/lxx504_goodix_i2c0.c")

p178 = patches_dir / "0178-ruby-eint-child-oneshot.patch"
s = p178.read_text()
orig_s = s

a_decl = "+extern void sweet_goodix_spi_kick(void);\n"
r_decl = "+extern void lxx504_goodix_i2c0_init(void);\n"
assert a_decl in s, f"sweet_ufs extern anchor missing in {p178}"
s = s.replace(a_decl, r_decl, 1)

a_call = "+\tsweet_goodix_spi_kick();\n"
r_call = "+\tlxx504_goodix_i2c0_init();\n"
assert a_call in s, f"sweet_ufs call anchor missing in {p178}"
s = s.replace(a_call, r_call, 1)

assert s != orig_s
p178.write_text(s)

lines = src_path.read_text().splitlines()
body = "\n".join(f"+{ln}" for ln in lines) + "\n"

out_patch = patches_dir / "0372-lxx504-goodix-i2c0.patch"
patch_text = (
    "diff --git a/bsd/conf/files b/bsd/conf/files\n"
    "--- a/bsd/conf/files\n"
    "+++ b/bsd/conf/files\n"
    "@@ -117,4 +117,5 @@\n"
    " bsd/dev/sweet_goodix_spi.c\t\tstandard\n"
    "+bsd/dev/lxx504_goodix_i2c0.c\t\tstandard\n"
    " bsd/dev/ruby_usb.c\t\t\tstandard\n"
    " bsd/dev/ruby_usb_ep.c\t\t\tstandard\n"
    " bsd/dev/ruby_usb_qmu.c\t\t\tstandard\n"
    "diff --git a/bsd/dev/lxx504_goodix_i2c0.c b/bsd/dev/lxx504_goodix_i2c0.c\n"
    "new file mode 100644\n"
    "index 0000000..1111111\n"
    "--- /dev/null\n"
    "+++ b/bsd/dev/lxx504_goodix_i2c0.c\n"
    f"@@ -0,0 +1,{len(lines)} @@\n"
    + body
)
out_patch.write_text(patch_text)
print(f"OK: redirected sweet_ufs_init() -> lxx504_goodix_i2c0_init() in {p178.name} and emitted {out_patch} ({len(lines)} lines)")
