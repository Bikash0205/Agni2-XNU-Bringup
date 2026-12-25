# Lava Agni 2 5G (`LXX504`) — Bare-Metal XNU / iOS Bring-Up Plan

**Last Updated:** `2026-12-25 14:47 IST`  
**Workspace:** `/home/bikash/Downloads/Antigravity Projects/Agni2-XNU-Bringup/`  
**Reference Repo:** `ruby-ios-bringup/` (`https://github.com/lky005/ruby-ios-bringup`, `v0.11.0`, `xnu-8796.141.3` + iOS 16.7.16)  
**Decompiled Agni 2 DTBs:**
- `dtb/lxx504_dtb_0.dts` (`9,294` lines, `232,210` bytes, from `base/vendor_boot.img`)
- `dtb/lxx504_dtbo_0.dts` (`2,232` lines, `49,439` bytes, from `base/dtbo.img`)
**Safety Status:** **Read-only research.** Nothing flashed. ColorOS 16 backup untouched at `/home/bikash/Downloads/Antigravity Projects/Lava Rom Port/output/ColorOS16_Agni2_LXX504_20261225.zip`.

---

## 1. Verified Hardware Comparison (`ruby` vs `LXX504`)
| Component | Redmi Note 12 Pro 5G (`ruby`) | Lava Agni 2 5G (`LXX504`) — **Verified from DTB/DTBO** | Match |
|---|---|---|---|
| SoC | `MT6877` (Dimensity 1080) | `MT6877` (Dimensity 7050) | ✅ Identical |
| CPU (Little) | 6× Cortex-A55, MIDR `0x412fd050` | 6× Cortex-A55, `0x412fd050` (live `/proc/cpuinfo`) | ✅ Identical |
| CPU (Big) | 2× Cortex-A78 | 2× Cortex-A78 | ✅ Identical |
| GPU | `ARM Mali-G68 MC4` | `ARM Mali-G68 MC4` (`OpenGL ES 3.2`) | ✅ Identical |
| DTB load addr (`x0`) | **`0x47c80000`** | **`0x47c80000`** (`vendor_boot v4` header) | ✅ Identical |
| UFS Host | `11270000.ufshci`, `mt8183-ufshci`, IRQ `137` | `11270000.ufshci`, `mt8183-ufshci`, IRQ `0x89` (`137`) | ✅ Identical |
| UART0 / UART1 | `0x11002000` / `0x11003000` | `0x11002000` / `0x11003000` | ✅ Identical |
| Main PMIC | `MT6359P` | `MT6359P` (`mediatek,mt6359p`) | ✅ Identical |
| Sub-PMIC / Charger | `MT6360` | `MT6360` (`subpmic_mtk:mt6360`) | ✅ Identical |
| Touch IC | Goodix `GT9916R`, **EINT `14`** (**SPI3**) | Goodix `gt9916@5d` (`goodix,brl-d`), **EINT `0x0e` (`14`)**, reset GPIO `15` (**I2C 400 kHz**) | ⚠️ Same IC/IRQ, I2C vs SPI |
| Display Panel | 1080×2400 OLED | `Raydium,rm692e5,cmd` (`1080×2400` AMOLED) | ⚠️ Panel DCS differs |
| `boot_a` Header | **`128 MiB`**, **v2**, page `2048` | **`40 MiB`**, **v4**, page `4096` + `vendor_boot` `64 MiB` | ⚠️ **Must adapt packer** |
| RAM / Free Storage | 8 GB / 256 GB UFS | `7.3 GB` usable / **`205 GB` free** on `/data` | ✅ Plenty |
| Wi-Fi / BT / Cell / Audio / Cam | Not implemented | Not implemented | Upstream WIP |

---

## 2. Exact Next Steps (Phase 2)
1. ~~**Adapt `src/bringup/` boot packer** for Agni 2's `40 MiB` v4 `boot_a` (page `4096`) geometry~~ — **DONE (offline verified):** [`tools/mkboot_v4_agni2.py`](tools/mkboot_v4_agni2.py) (`inspect`, `inject`, `wrap`).
2. ~~**Prepare GitHub Actions `macos-15` workflow** to build `xnu-8796.141.3` with `ruby-ios-bringup`'s `0360` patchset (`ALLOW_PUBLIC_UPSTREAM=1`, no private secrets)~~ — **READY:** [`.github/workflows/xnu-lxx504.yml`](.github/workflows/xnu-lxx504.yml) (push to a GitHub repo and trigger `workflow_dispatch`).
3. ~~**Prepare early ARM64 FDT / framebuffer probe shim** (`x0 = 0x47c80000`, dynamic FDT parse + UART0 `0x11002000` telemetry, no hardcoded `ruby` `FB_BASE`)~~ — **READY:** [`shim/fb_probe.c`](shim/fb_probe.c), [`shim/fb_probe.S`](shim/fb_probe.S), [`shim/fb_probe.ld`](shim/fb_probe.ld).
4. ~~**Compile `fb_probe` & pack with `mkboot_v4_agni2.py`**~~ — **DONE (offline verified):** [`shim/build.sh`](shim/build.sh) compiled with `clang 21.1.8` + `ld.lld` (`aarch64-none-elf`, `cortex-a55`) → `out/fb_probe.bin` (`10,244` B) → `out/boot_fb_probe_lxx504.img` (`40.00 MiB`, v4, `hdr_sz=1584`, `page=4096`, gzip `2,842` B, `ARMd` header). **Not flashed.**
5. **Adapt Goodix `gt9916@5d` driver** from SPI3 to **I2C (`0x5d`, 400 kHz)** once kernel boots past LK.
6. **User-supplied iOS 16.7.16 rootfs:** Build from your own iPhone X IPSW only when ready for first-boot testing.
