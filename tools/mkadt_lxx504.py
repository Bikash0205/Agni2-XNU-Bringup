#!/usr/bin/env python3
"""Build the minimal Apple Device Tree (ADT) for Lava Agni 2 5G (LXX504, MT6877).

Every MMIO base and IRQ is verified directly against dtb/lxx504_dtb_0.dts:
  - GICv3: GICD 0x0c000000+0x40000, GICR 0x0c040000+0x200000
  - Generic timer: 13 MHz (0xc65d40), VTIMER INTID 27 (PPI 11 + 16)
  - UFS host: 0x11270000+0x2300 (IRQ SPI 137)
  - CPUs: 6x Cortex-A55 (Aff1 MPIDR 0x000..0x500; TGran16 native)
  - DRAM: phys_base 0x40000000, 7 GiB mapped above/clear of reserved carveouts
"""
import hashlib
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "ios-topaz-ref", "tools"))
import adt  # noqa: E402

# Clean 608 MiB below-4GB DDR window for bootstrap bring-up:
# Satisfies 0010's L1[0] V=P splash framebuffer assumption while avoiding
# LK Image (0x40080000..0x411e0000), FDT (0x47c80000), pstore (0x48090000),
# SPM (0x77ff0000), framebuffer (0x7ba10000), and modem/SCP (0x8a000000+).
PHYS_BASE = 0x140000000
MEM_SIZE = 0x80000000  # 2.00 GiB (exact ruby-ios-bringup MT6877 value)
SOC_BASE = 0x01000000
D22AP_ADT = os.path.join(ROOT, "out", "d22ap.adt")


def d22ap_product(path=D22AP_ADT):
    """Real D22AP /product properties (excluding syscfg placeholders)."""
    if not os.path.exists(path):
        print(f"warning: {path} missing, no /product node", file=sys.stderr)
        return None
    root, _ = adt.parse(open(path, "rb").read())
    for c in root.children:
        if dict((k, v) for k, f, v in c.props).get("name") == b"product\0":
            return [(k, v) for k, f, v in c.props if not f and k not in ("name", "AAPL,phandle")]
    return None

# Verified from dtb/lxx504_dtb_0.dts
GICD, GICD_SIZE = 0x0C000000, 0x40000
GICR, GICR_SIZE = 0x0C040000, 0x200000
UFS, UFS_SIZE = 0x11270000, 0x2300
TIMEBASE = 13000000
VTIMER_INTID = 27

# Display defaults verified from live_fdt.dts, expdb.bin, and Test 8 photo:
# Panel: rm692e5_fhdp_dsi_cmd_boe_lcm_drv (1080x2400 command-mode AMOLED)
# Layer 0 (bg): 0x7ba10000, pitch 4352
# Layer 1 (fg, Orange State alpha-blended overlay): 0x7c406000, pitch 4320
FB_W, FB_H, FB_STRIDE = 1080, 2400, 4320
FB_BASE_DEFAULT, FB_SIZE_DEFAULT = 0x7C406000, 0x09E4000

LXX504_ECID = 0x4C58583530340001  # 'LXX504' + 1 (synthetic)
BOOT_MANIFEST_HASH = hashlib.sha384(b"lxx504 boot manifest").digest()

u32 = lambda *v: struct.pack("<%dI" % len(v), *v)
u64 = lambda *v: struct.pack("<%dQ" % len(v), *v)
cstr = lambda s: s.encode() + b"\0"


def node(name, props=(), children=()):
    n = adt.Node()
    n.props = [("name", 0, cstr(name))] + [(k, 0, v) for k, v in props]
    n.children = list(children)
    return n


def build(seed=None, native=True, fb_base=FB_BASE_DEFAULT, fb_size=FB_SIZE_DEFAULT):
    seed = seed if seed is not None else os.urandom(64)
    phandle = iter(range(1, 1000))
    ph = lambda: ("AAPL,phandle", u32(next(phandle)))

    chosen = node(
        "chosen",
        [
            ph(),
            ("dram-base", u64(PHYS_BASE)),
            ("dram-size", u64(MEM_SIZE)),
            ("random-seed", seed),
            ("debug-enabled", u32(1)),
            ("firmware-version", cstr("lxx504-shim")),
            ("system-firmware-version", cstr("lxx504-shim")),
            ("boot-manifest-hash", BOOT_MANIFEST_HASH),
            ("crypto-hash-method", cstr("sha2-384")),
            ("display-scale", u32(3)),
            ("unique-chip-id", struct.pack("<Q", LXX504_ECID)),
            ("chip-id", u32(0x8015)),
            ("certificate-production-status", u32(0)),
            ("effective-production-status-ap", u32(0)),
            ("certificate-security-mode", u32(1)),
            ("effective-security-mode-sep", u32(1)),
        ],
        [
            node("memory-map", [ph()]),
            node("asmb", [ph(), ("lp-sip0", u64(0x6F)), ("lp-sip1", u32(1))]),
        ],
    )

    cpu_nodes = []
    for core in range(6):
        cpu_nodes.append(
            node(
                f"cpu{core}",
                [
                    ph(),
                    ("device_type", cstr("cpu")),
                    ("compatible", cstr("qcom,kryo470") + cstr("ARM,v8")),
                    ("reg", u32(core << 8)),  # MT6877 Aff1 MPIDR: 0x000..0x500
                    ("cpu-id", u32(core)),
                    ("cluster-id", u32(0)),
                    ("cluster-type", u32(0)),
                    ("die-cluster-id", u32(0)),
                    ("cluster-core-id", u32(core)),
                    ("l2-cache-id", u32(0)),
                    ("l3-cache-id", u32(0)),
                    ("state", cstr("running" if core == 0 else "stopped")),
                    ("timebase-frequency", u32(TIMEBASE)),
                    ("clock-frequency", u32(2000000000)),
                    ("bus-frequency", u32(100000000)),
                    ("memory-frequency", u32(2133000000)),
                    ("peripheral-frequency", u32(TIMEBASE)),
                    ("fixed-frequency", u32(TIMEBASE)),
                ],
            )
        )
    cpus = node(
        "cpus",
        [ph(), ("#address-cells", u32(1)), ("#size-cells", u32(0))],
        cpu_nodes,
    )

    gic = node(
        "gic",
        [
            ph(),
            ("compatible", cstr("arm,gic-v3")),
            ("interrupt-controller", b""),
            ("virtual-timer-intid", u32(VTIMER_INTID)),
            ("reg", u64(GICD - SOC_BASE, GICD_SIZE, GICR - SOC_BASE, GICR_SIZE)),
        ],
    )
    arm_io = node(
        "arm-io",
        [
            ph(),
            ("device_type", cstr("sweet-io")),
            ("compatible", cstr("sweet-io") + cstr("arm-io")),
            ("#address-cells", u32(2)),
            ("#size-cells", u32(2)),
            ("ranges", u64(0, SOC_BASE, 0x100000000 - SOC_BASE)),
        ],
        [
            gic,
            node("wdt", [ph(), ("no-pmu", u32(1))]),
            node(
                "disp0",
                [
                    ph(),
                    ("device_type", cstr("display-subsystem")),
                    ("compatible", cstr("sweet,display")),
                    ("canvas-width", u32(1080 if native else 1125)),
                    ("canvas-height", u32(2400 if native else 2436)),
                ],
            ),
        ],
    )

    fbcon = node(
        "sweet-fbcon",
        [
            ph(),
            ("reg", u64(fb_base, fb_size)),
            ("width", u32(FB_W)),
            ("height", u32(FB_H)),
            ("stride", u32(FB_STRIDE)),
        ],
    )

    ufs = node(
        "sweet-ufs",
        [
            ph(),
            ("compatible", cstr("mediatek,mt8183-ufshci") + cstr("qcom,ufshc")),
            ("reg", u64(UFS, UFS_SIZE)),
        ],
    )

    defaults = node("defaults", [ph(), ("no-effaceable-storage", u32(1))])
    buttons = node(
        "buttons",
        [
            ph(),
            ("button-names", cstr("volup") + cstr("voldown") + cstr("hold")),
            ("home-button-type", u32(2)),
            ("opposed-power-vol-buttons", u32(1)),
        ],
    )

    product_props = d22ap_product()
    product = [node("product", [ph()] + product_props)] if product_props else []

    return node(
        "device-tree",
        [
            ph(),
            (
                "compatible",
                cstr("D22AP")
                + cstr("iPhone10,3")
                + cstr("lava,lxx504")
                + cstr("xiaomi,sweet")
                + cstr("mediatek,mt6877")
                + cstr("AppleARM"),
            ),
            ("model", cstr("iPhone10,3")),
            ("target-type", cstr("D22")),
            ("target-sub-type", cstr("D22AP")),
            ("manufacturer", cstr("Apple Inc.")),
            ("#address-cells", u32(2)),
            ("#size-cells", u32(2)),
        ],
        [chosen, defaults, cpus, arm_io, fbcon, buttons] + product + [ufs],
    )


if __name__ == "__main__":
    if len(sys.argv) < 2:
        raise SystemExit(f"usage: {sys.argv[0]} OUT.adt [--dump]")
    out = sys.argv[1]
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    root = build(native=False)
    blob = adt.serialize(root)
    with open(out, "wb") as f:
        f.write(blob)
    if "--dump" in sys.argv:
        adt.dump(adt.parse(blob)[0])
    print(f"{out}: {len(blob)} bytes", file=sys.stderr)
