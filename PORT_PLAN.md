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
4. ~~**Compile `fb_probe` & pack with `mkboot_v4_agni2.py`**~~ — **DONE (offline verified):** [`shim/build.sh`](shim/build.sh) → `out/fb_probe.bin` (`10,244` B) → `out/boot_fb_probe_lxx504.img` (`40.00 MiB`, v4, `hdr_sz=1584`, `page=4096`). **Not flashed.**
5. ~~**Build `xnu-8796.141.3` on `macos-15` CI & assemble `boot_xnu_agni2.img`**~~ — **DONE (offline verified):**
   - Compiled kernel: `ruby-ios-bringup/xnu-lxx504-kernel/kernel.development.sweet` (`18,769,120` B, `exec_data_sha256: 6259f929386958904868d3e1a0cb35785225091170848c228c43e461a307f178`).
   - `LXX504` ADT: [`tools/mkadt_lxx504.py`](tools/mkadt_lxx504.py) → `out/lxx504.adt` (`8,360` B, DTB-verified `MT6877` `GICD`/`GICR`/`13 MHz` timer/`UFS`/6× A55).
   - `SWEETXNU` payload: `out/payload_lxx504.bin` (`18,172,288` B, 10 Mach-O segments, `entry=0xfffffe0007589488`).
   - Pure `MT6877` loader shim: [`xnu_loader/`](xnu_loader/) (`_end=0x5000`, `SWEETXNU` verified at `0x5000`, on-screen stage colors: amber = shim entered, teal = jumping into XNU, red/orange = payload error).
   - Final offline v4 boot image: **`out/boot_xnu_agni2.img`** (`40.00 MiB`, `kernel_size=6204531`, `ARMd` header). **Not flashed yet.**
## 3. First & Second Hardware Test Results + Live `expdb` / FDT Findings (`2026-12-25`)
- **Dumped from live phone (`out/live/`, gitignored):** `live_fdt.dtb` (`289K`), `cmdline.txt` (`704 B`), `expdb.bin` (`40M`).
- **Verified `LXX504` LK handoff & display geometry (from `expdb.bin` & `live_fdt.dts`):**
  - `boot linux-64 via EL2, pc=0x40080000, x0=0x47c80000, x1=0x0, mode=0x3c5` (`EL1h`).
  - `mblock_reserve-R[19]: 0x7ba10000, size 0x1df0000, name: framebuffer` (matches `ruby`!).
  - **Layer 0 (primary):** `addr=0x7ba10000`, **pitch `4352`**, `1080×2400`.
  - **Layer 1:** `addr=0x7c406000`, pitch `4320`, `1080×2400`.
  - **Panel:** `rm692e5_fhdp_dsi_cmd_boe_lcm_drv` — **command-mode (`cmd`) AMOLED!**
    - **Why Tests 1 & 2 appeared frozen on `Orange State`:** Even after our shim wrote directly to `0x7ba10000`, a **command-mode DSI panel holds its last frame inside internal GRAM** until a **DSI frame trigger (`DISP_MUTEX` / `DSI0`)** flushes the updated framebuffer!
- **Key safety lesson verified:** On `LXX504`, `fastbootd` uses `boot_a`'s Linux kernel, and LK fastboot (`0e8d:201c`) returns `unknown command` for `flash`/`getvar`/`boot`. **Verified 100% recovery path:** BROM mode (`0e8d:0003`, Vol Up + Vol Down) + `tools/mtkclient` + stock `Lava Rom Port/base/preloader_k6877v1_64.bin` restores `boot_a` cleanly. Restore golden `boot_kernelsu_6.6.118.img` via `fastbootd` afterwards for KernelSU-Next root.
- **Current device state:** Back online in **ColorOS 16** with golden `boot_kernelsu_6.6.118.img`.

## 4. HISTORIC MILESTONE — JUMPED INTO `xnu-8796.141.3` ON `LXX504` (`2026-12-25 16:34 IST`)
- **Test 6 (`out/boot_xnu_agni2_test6.img`, `sha256: 54ac9c528a1009590d1ca84623da19f6d4dfe634938528edcaa8a966781e5962`) REACHED `ROYAL BLUE` (`#1565C0`)!**
  - Stage 1 (**Neon Green `#00E676`**): asm `_start` entered + `rm692e5` `DSI0` flushed! ✅
  - Stage 2 (**Bright Amber `#FFB300`**): MMU/D-cache dropped, stack/BSS ready, C `xnu_loader_main` entered! ✅
  - Stage 3 (**Royal Blue `#1565C0`**): `SWEETXNU @ 0x6000` validated, **all 10 XNU Mach-O segments copied to `0x140000000+`**, `lxx504.adt` placed behind `kernel_end`, `boot_args` populated, I-cache flushed, **jumped into Apple `xnu-8796.141.3` at `entry_pa = 0x141589488`!** ✅
- **Verified `LXX504` boot header requirement:** `code0 = 0xfa405a4d` (`MZ`), `code1 = b _start`, `res5 = 0x40`, `ARMd` magic, stock `AVBf` at `0x27fffc0`.
- **Verified `LXX504` display pipeline:** `fb_base = 0x7ba10000`, `1080×2400`, pitch `4352`, flush via `DISP_MUTEX0` (`0x14001020 = 1`) + `DSI0_START` (`0x14013000` rising edge `0 → 1`).

## 5. HISTORIC VERIFIED MILESTONE — Apple `xnu-8796.141.3` MMU ENABLED on `LXX504` (`2026-12-25 18:47 IST`)
- **`out/boot_xnu_agni2_mag.img`:** Bottom half **Bright Magenta (`#FF00FF`)** painted from inside XNU `entry_pa` (`0x51589488`). ✅
- **`out/boot_xnu_agni2_test15_exc.img`:** No early EL1 exception before `LowExceptionVectorBase`. ✅
- **`out/boot_xnu_agni2_test16_mmu.img` (`sha256: baf63375d9589a498ea2fac86ac00218d1e62cbe0c799f07d416ad065c12a764`):** **Top half Bright Cyan (`#00FFFF`), bottom dark** — XNU completed ALL of `start.s` and enabled its **16K-page ARM64 MMU (`TTBR0` + `TTBR1` + `SCTLR_EL1.M=1`)!** ✅
- **`out/boot_xnu_agni2_test19_arm_init.img`:** **Top half Lime Green (`#00FF00`)** — entered **`_arm_init()`** (`0xfffffe0007c1b174`). ✅
- **`out/boot_xnu_agni2_test20_serial_init.img`:** Royal Blue — did NOT reach `_serial_init()` (`0xfffffe0007bbfbfc`). ❌
- **`out/boot_xnu_agni2_test21_arm_vm_init.img`:** **Top half Orange/Yellow (`#FF6D00`)** — entered **`_arm_vm_init()`** (`0xfffffe00075810f4`)! ✅
- **`out/boot_xnu_agni2_test23_mid_vminit.img`:** **Top half Teal (`#00BCD4`)** — passed `0xfffffe0007581478` (`_early_random`, `_phystokv`, `_kvtophys`, `_bzero`). ✅
- **`out/boot_xnu_agni2_test24_ttbr1.img`:** **Top half Magenta (`#FF00FF`)** — reached `_set_mmu_ttb_alternate` (`0xfffffe0007581ce0`). ✅
- **`out/boot_xnu_agni2_test25_ttbr0.img`:** **Top half White (`#FFFFFF`)** — reached `_set_mmu_ttb` (`0xfffffe0007581cf8`). ✅
- **`out/boot_xnu_agni2_test26_serial_psci.img`:** **AUTO-REBOOTED!** — reached `_serial_init()` (`0xfffffe0007bbfbfc`). ✅
- **`out/boot_xnu_agni2_test28_fbcon_init_psci.img`:** **AUTO-REBOOTED!** — reached `_fbcon_init()` (`0xfffffe0007bbf8b8`). ✅
- **`out/boot_xnu_agni2_test31_after_dsi.img`:** **AUTO-REBOOTED!** — ALL 3 `ml_io_map` calls succeeded and `fbcon_dsi_flush()` finished! ✅
- **ROOT CAUSE FOUND (`16K` page alignment!):** `0x14001000`, `0x14013000`, and `0x7c406000` were not 16K-aligned (`0x4000`), so XNU's `ml_io_map` rounded them down!
- **Fix committed & verified in `xnu-lxx504-kernel (7)` (`Test 32`):**
  - `_fbcon_dsi_flush` (`0xfffffe0007bbf864`) now uses exact **16K-aligned** `0x14000000+0x1020` (`DISP_MUTEX0`) and `0x14010000+0x3000` (`DSI0_START`).
  - **RESULT (`2026-12-25 20:04 IST` photo):** **Royal Blue 100% GONE!** Top ~38% is pure solid XNU jet-black (`0xFF000000`); bottom ~62% tore into static because `fbcon_newline()` pulsed `DSI0_START &= ~1` mid-scan with no DMA settle wait.
- **Next:** Added DMA settle wait inside `fbcon_dsi_flush()` (`tools/inject_fbcon_dsi.py`) → rebuild on `macos-15` CI for crisp, tear-free **white-on-black Apple `xnu-8796.141.3` boot text!**
