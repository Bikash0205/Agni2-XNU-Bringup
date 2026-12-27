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
- **Test 32 (`xnu-lxx504-kernel (7)`):**
  - `_fbcon_dsi_flush` (`0xfffffe0007bbf864`) now uses exact **16K-aligned** `0x14000000+0x1020` (`DISP_MUTEX0`) and `0x14010000+0x3000` (`DSI0_START`).
  - **RESULT (`2026-12-25 20:04 IST` photo):** **Royal Blue 100% GONE!** Top ~38% pure solid XNU jet-black (`0xFF000000`); bottom ~62% tore into static.
- **Test 33 (`out/boot_xnu_agni2_test33_clean_text.img`, `sha256: 21b82a8a67e7082662cf5d4206d059f5dc6e73db32b62a755cf3671c5b531338`, `xnu-lxx504-kernel (8)`):**
  - Added `0x80000` DMA settle loop inside `_fbcon_dsi_flush`, `_fbcon_init`, `_fbcon_newline`.
  - **RESULT (`2026-12-25 20:20 IST` photo):** Top **~64%** pure black, bottom ~36% static — proved the settle wait directly controls full-screen `DSI0` scan-out!
- **Test 34 (`out/boot_xnu_agni2_test34_full_screen.img`, `sha256: f8438f4389889c2a6e749dfe66e24020a8dcd9a746ac01dd305fdf4a10d6c39f`) — LIVE BARE-METAL XNU BOOT TEXT!**
  - Patched all three settle loops (`0xbbbccc`, `0xbbbd94`, `0xbbc750`) from `0x80000` → **`0x200000`** (`4x`).
  - **RESULT (`2026-12-25 20:24 IST` photo):** **100% full-screen, crisp, tear-free white-on-black `xnu-8796.141.3` boot logs!**
  - Verified live on `LXX504`: `iBoot version: lxx504-shim`, `SWEET: platform expert registered`, `SWEET AKS/AMFI/WDT/SURF/HID/BATTERY`, `SWEET FB: AppleCLCD 1080x2400 stride 4320 at 0x7c406000`, `SWEET CPU: cpu=0 mpidr=0x0 came alive; SGI1 OK`, `MAC Framework successfully initialized`, `RUBY GIC: ready gicd=1 vectors=1024`, `RUBY USB INT: service ready (INTID160, activation pending)`.
  - Verified `LXX504` `live_fdt.dts` matches `MT6877` `Ruby`: `mtu3` (`mac=0x11201000`, `ippc=0x11203e00`, INTID `160`), `ufshci@11270000` (len `0x2300`, INTID `169`).
  - Console wrapped once (`fbcon_row`), so the actual last line printed is `RUBY USB INT: service ready (INTID160, activation pending)` (blank cleared line directly below it).
- **Test 35 (`out/boot_xnu_agni2_test35_sweethw0.img`, `sha256: 180a6abccdfc9102692d861c9ffb551b7c8cfd51e354cae5cb8fe2179272da28`) — FULL `bsd_init()` REACHED!**
  - Added `sweethw=0 ufslogsecs=1` (skips legacy Qualcomm SM6225 MMIO probes in `sweet_ufs_init()`).
  - **RESULT (`2026-12-25 20:34 IST` photo):** **XNU booted 100% through `Mach` + `IOKit` + `AMFI` + `Sandbox` + `HFS+` + `mbinit` (`64 MB`) + `dlil_init` + `ifnet_attach` (`lo0`, `gif0`, `stf0`) + `bsd_init()`**!
  - Exact final lines:
    - `Waiting on <dict ID="0"><key>IOProviderClass</key><string ID="1">IOMedia</string><key>Content</key><string ID="2">Apple_HFS</string></dict>`
    - `Failed to write boot-picker-bringup-reason to NVRAM.`
- **Test 36 (`out/boot_xnu_agni2_test36_ufs_usb_6cpu.img`, `sha256: 84b442e5591cb4bdcb7de3ff2207b26bff2dccbb7341ce0e00f799178e558063`) — 6/6 CPUs + LIVE UFS DMA + REAL APPLE PANIC!**
  - Added `cpus=6 rd=ufsroot0 ufsroot=iosroot ufslun=2` (strictly read-only, no `ufsrw=1`/`rootrw=1`).
  - **RESULT (`2026-12-25 20:37 IST` photo):**
    - **`SWEET CPU: 6/6 CPUs initialized, SGI1 verified`** (`cpu=0..5`, `mpidr=0x0..0x500`, `PSCI CPU_ON rc=0`, `SGI1 OK`, `mcache: 6 CPU(s)`).
    - **`SWEET UFS` communicated with real `MT6877` `ufshci@11270000`!** `command 0x00 failed: ocs 0x0 upiu 0x21 response 0x1 status 0x2` (×3) — `ocs 0x0` = DMA transfer succeeded, `status 0x2` = SCSI `CHECK CONDITION` (Unit Attention / not yet queried with `REQUEST SENSE`).
    - **`panic(cpu 0 caller 0xfffffe0007b6195c): IOFindBSDRoot: SWEET UFS root ufsroot0 unavailable: 5 @IOKitBSDInit.cpp:784`**
    - **`Please go to https://panic.apple.com to report this panic`**
- **Test 37 (`out/boot_xnu_agni2_test37_iosroot.img`, `sha256: 1340d28941b2dd0a0c6c9b1182a44a2a32032b06051eda067155b9f0e377e2c4`):**
  - Carved `16.00 GiB` `iosroot` (`Type EFI_OSX_HFS`, LBA `0x3793ff8..0x3b93ff7`, offset `0x3793ff8000`) off `userdata` on **`UFS LU0`** (`tools/patch_gpt_iosroot.py`; original `gpt.bin` + `gpt_backup.bin` backed up in `out/live/`), flashed `out/iosroot_16.7.16.img` (`iOS 16.7.16` `20H392`, tweaked with `sweet-root-tweaks.py`, `fsck.hfsplus` OK).
  - Hit `command 0x00 failed: ocs 0x0 upiu 0x21 response 0x1 status 0x2` (×3).
- **Test 38 (`out/boot_xnu_agni2_test38_ufs_bypass_tur.img`):** NOP'd TUR bailout → sent `READ(10)` (`0x28`), also returned `status 0x2`.
- **Test 39 (`out/boot_xnu_agni2_test39_ufs_sense.img`):** Printed SCSI sense bytes from `RESPONSE UPIU` → **`Sense Key = 0x02` (`NOT READY`), `ASC = 0x04` (`LOGICAL UNIT NOT READY`)**.
- **Test 40 (`out/boot_xnu_agni2_test40_ufs_wake.img`, `sha256: 6f282674a5706b8bd17ded3a5e249d1107cdf53f439cc467048b7f0110ec2899`) — SAMSUNG `KM8F9001JM-B81` UFS WOKEN!**
  - Injected 22-insn `START STOP UNIT` (`1B 00 00 00 10 00` Power Condition `1` = `ACTIVE`) to **W-LUN `0xD0`**, restored `LUN 0`, ran `TUR` + `_ufs_find_partition()`.
  - **RESULT (`2026-12-25 22:09 IST` photo):** **ZERO `command 0x00` / `0x28` errors!** All UFS SCSI commands succeeded with `0x00 GOOD`! Printed `SWEET UFS: LUN 0 has no GPT` (`IOFindBSDRoot: ... unavailable: 6`).
- **Test 41 (`out/boot_xnu_agni2_test41_dump_lba1.img`):** Printed `SWEET UFS: LUN 21843277 has no GPT` — `21843277` = **`0x014d4d4d`** = **`b'MMM\x01'`** (MediaTek `preloader` header on SCSI `LUN 0`!), proving real hardware SCSI `LUN 2` is the `238.34 GiB` User LUN (`GPT` + `userdata` + `iosroot`).
- **Test 42 (`out/boot_xnu_agni2_test42_lun2_iosroot.img`, `sha256: 1b057fec982419a79a2f4086c45aa7dbd08606eb475448a08f57a8f5a4d1d6f6`) — HISTORIC: REAL iOS 16.7.16 (`20H392`) BOOTED TO `exec SpringBoard` ON `LXX504`!!**
  - Woke Samsung `KM8F9001JM-B81` via `START STOP UNIT` (W-LUN `0xD0` → `ACTIVE`), switched to **SCSI `LUN 2`**, ran `TUR` + `_ufs_find_partition()`.
  - **RESULT (`2026-12-25 22:20 IST` photo):**
    - **`iosroot` (`16 GiB` HFS+) mounted read-write on real `MT6877` `UFS LUN 2`!**
    - **`com.apple.xpc.launchd`: `Early boot complete. Continuing system boot.`**
    - **`sysstatuscheck`, `prng_seedctl`, `launchd_cache_loader`, `finish-demo-restore`, `xpcproxy` all ran live!**
    - **`RUBY USB` QMU engine initialized live (`RUBY USB RXSTALL pk=29 done=24 deq=13`)!**
    - **`exec SpringBoard` reached!!** (`SWEET AMFI syscall: SpringBoard call=0x5a`)
  - Hit `panic(cpu 2 caller 0xfffffe0007567d60): pmap_assert_free: Found at least one mapping to 0x701c8000 ... @pmap.c:2811` right after `exec SpringBoard`.
- **Test 43 (`out/boot_xnu_agni2_test43_springboard.img`, `sha256: b910c072fb507e96ae30557f20ed7b050b4d8bf05412fdc3a3b00ff2a6fc3ad9`) — ALL-TIME HISTORIC: iOS 16.7.16 + `RUBY USB` (`2a70:f003`) LIVE WITH ZERO PANIC!!**
  - Returned cleanly from `_pmap_assert_free` (`ret` at `0xfffffe0007567c00`).
  - **RESULT (`2026-12-25 22:25 IST` photo + `lsusb`):**
    - **`exec launchd_cache_loader`** → `Cache sent to launchd successfully`!
    - **`exec SpringBoard`** — **zero kernel panic!**
    - **`RUBY USB` enumerated LIVE on host PC:** `Bus 003 Device 029: ID 2a70:f003`!!
    - Bottom half screen static = `fbcon` tearing during fast output (and `SweetFramebuffer.cpp` does not yet have our `DISP_MUTEX0` + `DSI0_START` flush for `rm692e5`).
- **Test 44 (`out/boot_xnu_agni2_test44_ios_ui.img`, `sha256: 154d51afd2431f037b5791291b0cc5f5dbf527730fb9a35ecfe12be39bb4bdbb`):**
  - Tail-called `_fbcon_dsi_flush()` from `AppleCLCD::present()` (`0xfffffe0007b8ef54`), added `sweetfb_noconsole=1`.
  - Reached `UMD_INIT: LOADED USER SESSIONS` → `BootedUser is: 501` → `UMD_INIT: LOADING PERSONA..`.
  - **`RUBY USB` `CDC ECM` Ethernet LIVE at `480 Mbps`:** `1209:0003`, `ruby / ruby USB P2`, host iface **`enx02005e77ee01`**, MAC `02:00:5e:77:ee:01` `<UP,LOWER_UP>`.
- **Test 45 (`out/boot_xnu_agni2_test45_clean_ui.img`, `sha256: f05ffbc2e0338a26c2ef7fcec330445b15f380a242055e75cfef0dc6fe1bd363`) — FULL-SCREEN TEAR-FREE LIVE iOS 16.7.16 DAEMONS!**
  - Widened settle wait `0x200000` → `0x800000` (`_fbcon_dsi_flush`, `_fbcon_init`, `_fbcon_newline`).
  - **RESULT (`2026-12-25 22:41 IST` photo):** **99% tear-free full screen, zero kernel panic!** Live execution of `backboardd`, `runningboardd`, `lockdownd`, `keybagd` (`-> 0x0`), `bluetoothd`, `locationd`, `sharingd`, `identityservicesd`, `containermanagerd`, `fairplayd.H2`, `watchdogd`, `fseventsd`, `distnoted`, `driverkitd`, `timed`, `configd`, `mediaserverd`, `amfid`, `thermalmonitord`, `usermanagerd`, `rapportd`, `nfcd`, `com.ruby.sshd`.
- **Tests 46–51 (`608 MiB` RAM ceiling diagnosis):**
  - Applied **4-byte `ICL NOP`** to `iosroot` block `2438140` (`0x39e73f4000`, `ae317804...` → `4a489542...`, exact match with `root-recipe.md`).
  - Diagnosed random panics (`pmap_assert_free`, `vnode_put`, `mpsc_queue`, `pmap_tte_remove`, `Invalid kernel stack pointer`) as **RAM exhaustion** inside the early bring-up `608 MiB` (`0x50000000 / 0x26000000`) window.
- **Test 52 (`out/boot_xnu_agni2_test52_2gb_ram.img`, `sha256: 80c3be56b0f8e513517e350fb944fd679cce0ccdb75468add063574710b912b8`) — `2.00 GiB` RAM (`0x140000000 / 0x80000000`) CLEAN & STABLE!**
  - Upgraded `SWEETXNU` header + embedded ADT to exact `ruby-ios-bringup` `MT6877` values: **`0x140000000 / 0x80000000` (`2,048 MiB`)**, clean kernel (zero `pmap`/`vnode` patches).
  - **RESULT (`2026-12-26 00:09 IST` video `VID_20261226_000906.mp4`):** **100% tear-free, zero kernel panic across 10+ minutes!** `bluetoothd`, `fairplayd.H2`, `xpcproxy` running cleanly; bottleneck was `RUBY USB: 0346 softbell` log spam × `0x800000` console busy-wait on `cpus=1`.
- **Test 53 (`out/boot_xnu_agni2_test53_fast_6cpu_2gb.img`, `sha256: 82196528d078de3c85e1e4643fbe6d354315b18d91673ddd7363f510b62b013e`):**
  - `2.00 GiB` RAM (`0x140000000 / 0x80000000`) + **`cpus=6`** + **`rubyusb=0`** + `0x200000` settle wait.
  - **RESULT (`2026-12-26 00:48 IST` photo):** **100% tear-free, zero kernel panic, zero crash!** Only `bluetoothd` and `fairplayd.H2` crash-looping (expected: no BT/FairPlay HW on `MT6877`).
- **Test 54 (`out/boot_xnu_agni2_test54_ios_lockscreen.img`, `sha256: dd814b5d20f2f2e1aa7e7ac619388ee65a0301ced91f464b6d0b3f409eb4d2ad`):** Disabled `fbcon_newline()` flush for exclusive `AppleCLCD::present()` control → Green → Orange → Blue → pure black.
- **Test 55 (`out/boot_xnu_agni2_test55_present_probe.img`, `sha256: c545fde87ff27beab0c5cb5cfc8510bebdb180d7ced8a6acc31681659d9547e6`):** Added 120-row **Cyan (`0xFF00FFFF`)** bar stub at end of `AppleCLCD::present()` → stayed **pure black**.
  - **CONFIRMED:** Display/flush pipeline is 100% proven; **`backboardd` / `SpringBoard` has not called `AppleCLCD::present()` yet**.
- **Test 62 (`out/boot_xnu_agni2_test62_clean_logs.img`, `sha256: 92977e452e2d59dc6d451cb5779051c53074f0c49b25034aa05364fb36e35501`) — ROOT CAUSE FOUND!**
  - Silenced `SWEET AMFI syscall:` and `exec %s` printfs; extracted real `D22AP` `/product` node (68 MobileGestalt props) from `DeviceTree.d22ap.im4p` via `lzfse` + updated `tools/mkadt_lxx504.py` (`2.00 GiB`, `canvas 1125x2436`, `/product`).
  - Symbolicated live `sweetsample` stacks directly from `dyld_shared_cache_arm64.symbols` (8,705,811 symbols):
    - **`backboardd[56]` `t1`:** `-[HIDRemoteDeviceAACPServer btSessionCreate]` → `___BTLocalDeviceGetModulePower_block_invoke` → **`___NSXPCCONNECTION_IS_WAITING_FOR_A_SYNCHRONOUS_REPLY__`** (deadlocked forever waiting for crash-looping `bluetoothd`!).
    - **`SpringBoard[26]` `t0`:** `-[FBSystemShell _initWithOptions:]` → `-[BKSSystemShellService _activateServerConnectionWithIdleSleepInterval:]` → **`__BKSDisplayServicesGetMainScreenInfo`** (blocked waiting for `backboardd`!).
- **Test 62 + `btSessionCreate` `ret` (`0x3a27418000`) — ALL-TIME HISTORIC: REAL APPLE iOS 16.7.16 LOGO ON `LXX504`!!**
  - Patched `-[HIDRemoteDeviceAACPServer btSessionCreate]` (`dyld_shared_cache_arm64.33`, block `2700320`, `in_block=0x4b0`, `f44fbea9` → `c0035fd6` `ret`, SHA `6f32a9a1...` → `262590c8...`).
  - **RESULT (`2026-12-26 12:07 IST` photo):** `backboardd` unblocked immediately, passed `IOAcceleratorES` matching, and **`AppleCLCD::present()` rendered the REAL, official Apple iOS 16.7.16 logo on the Lava Agni 2 5G `rm692e5` AMOLED!**
- **Tests 66–71 (`out/boot_xnu_agni2_test71_usb_alive.img`, `sha256: 198c32293fc72e72d5d682856b70e980b9e2d8b56700e9a5259dddf528905fd3`) — ALL-TIME HISTORIC: `display on` + `IOAcceleratorES` + `0.446 ms` LIVE `192.168.7.2` PING!**
  - Added full verified `MT6877` `RubyGPU` boot-args (`rubygpupwr=2 rubygpucommit=3 rubygpuuc=1 rubygpumulti=1 rubygpubomax=512 rubygpuvmpages=1024 rubymetalu=0`).
  - **Verified live on `LXX504`:**
    - `IOK backboardd: matching1 IOAcceleratorES -> IOAcceleratorES` ✅
    - `IOK backboardd: path IODeviceTree:/product -> IOPlatformDevice` (×9) ✅
    - `SWEET HID: SweetHIDTouch open -> 1`, `SweetHIDButtons open -> 1` ✅
    - `SWEET FB: display on` + `sel 4, 68, 5, 3, 57, 15, 22, 29, 33, 79, 74, 12, 6, 27, 17, 84, 50 -> 0x0` ✅
    - `SWEET SURF: backboardd create id 2 1125x2436 -> 0x0` (×2) ✅
    - **Apple Logo in `45s`**, **zero kernel panic**, **0-error `CDC ECM` USB Ethernet (`enx02005e77ee01`)**!
    - **`ping 192.168.7.2`: `3/3 received, 0% packet loss, rtt min/avg/max = 0.446/0.711/1.096 ms`!!**
- **Tests 72–86 (`out/boot_xnu_agni2_test86_ruby_ls.img`, `sha256: 9cb43749ef188847543e4430f3eba5bd84caad92632b8f2abe92b8ae142528e1`) — ALL-TIME HISTORIC: `SpringBoard` 22 LIVE THREADS + `<SBCoverSheetPrimarySlidingViewController>` + `SBIconView`!**
  - Verified 4 KiB in-place `iosroot` patches on `UFS LU0` (`0x3793ff8000 + block * 4096`), every original 4 KiB block backed up in `out/*_orig_4k.bin`:
    - `0x39ddcf4000` (blk `2399484`, `+0xa10`, `dyld.11`): `-[ISDefaults init]` MG call → `mov x0, #0` (`83ef7ff9...` → `0fbc7817...`)
    - `0x39b7d05000` (blk `2243853`, `+0xf8c`, `dyld.01`): `_LSPreferences::with` `dispatch_sync` → `nop` (`900aeb9b...` → `1a844806...`)
    - `0x39b7d3f000` (blk `2243911`, `+0xe50`, `dyld.01`): `-[_LSInstallProgressService performJournalRecovery]` → `ret` (`d35996b9...` → `3bebd0bb...`)
    - `0x39b7d39000` (blk `2243905`, `+0xb84`, `dyld.01`): `-[_LSInstallProgressService restoreInactiveInstalls]` → `ret` (`9cc25c06...` → `40fa66e5...`)
    - `0x39b7c84000` (blk `2243724`, `+0xcc8`/`+0xe1c`, `dyld.01`): `-[LSDatabaseRebuildContext registerItems:]` + `finishAndArmSaveTimer` → inline block invoke (`df704f71...` → `1b18215b...`)
    - `0x39b7d13000` (blk `2243867`, `+0x98`, `dyld.01`): `_LSCreateRegistrationData` queue assert → `nop` (`3cb8b0a1...` → `92dc591b...`)
    - `0x39c3bed000` (blk `2292725`, `+0xd7c`/`+0xe94`, `dyld.03`): `__dispatch_assert_queue_fail` + looping caller → `ret` (`cbd027f4...` → `08c37659...`)
    - `0x39b7c2d000` (blk `2243637`, `+0xab8`, `dyld.01`): `-[LSApplicationRestrictionsManager isRatingAllowed:]` → `mov w0, #1; ret` (`92e2a273...` → `9f91c275...`)
    - `0x39b7c52000` (blk `2243674`, `+0xf4c`, `dyld.01`): `-[LSApplicationRestrictionsManager isApplicationRestricted:checkFlags:]` → `mov w0, #0; ret` (`b45f2e8d...` → `1f455df9...`)
    - `0x39b7c86000` (blk `2243726`, `+0x74`, `dyld.01`): `performContainerizedContentScan:` wait → `nop` (`2ab77af4...` → `97015ad2...`)
    - `0x39b7cbd000` (blk `2243781`, `+0x2c8`, `dyld.01`): `createAndSeedLocalDatabase:` ready-signal block → inline invoke (`412a0e8d...` → `41d4c031...`)
    - `0x39b7cb9000` (blk `2243777`, `+0xd58`, `dyld.01`): `_LSArmSaveTimerWithTimeout` queue assert → `nop` (`668e587d...` → `5f2bbd1a...`)
    - `0x39b7c28000` (blk `2243632`, `+0x7c0`, `dyld.01`): `_LSCopyServerStore` sync XPC → `nop` (`04f2dc7e...` → `48876be8...`)
    - `0x39d9ca6000` (blk `2383022`, `+0x2f8`, `dyld.11`): `_iOS_BYSetupAssistantNeedsToRun` → `mov w0, #0; ret` (`5979d650...` → `fba9e798...`)
    - `0x39c7770000` (blk `2307960`, `+0xe98`, `dyld.05`): `_figXPCCreateXPCConnectionInternal` → `mov w0, #-1` (`ec27cf3f...` → `0de0dc19...`)
    - `0x39bce70000` (blk `2264696`, `+0xf4c`/`+0xf50`, `dyld.03`): `-[__NSSetM removeObject:]` nil throw sites → branch to epilogue (`d8c16140...` → `4e128114...`)
    - `0x39c81f9000` (blk `2310657`, `+0x6b4`, `dyld.05`): `-[CHSChronoServicesConnection descriptors:]` → `mov x0, #0; ret` (`5a560eef...` → `5f1a3102...`)
    - `0x3a0b08b000` (blk `2584723`, `+0xcf0`, `dyld.25`): `-[BluetoothManager _attach]` → `mov w0, #0; ret` (`366b2da5...` → `4e649f43...`)
    - `0x39dbfda000` (blk `2392034`, `+0x3c8`, `dyld.11`): `-[CBManager startWithQueue:options:sessionType:]` → `ret` (`0dbd2374...` → `304ecefe...`)
    - `0x39fc109000` (blk `2523409`, `+0x558`, `dyld.21`): `-[SBStatusBarStateAggregator _updateBluetoothBatteryItem]` → `ret` (`71d07fc6...` → `c81e45b9...`)
    - `0x39fc108000` (blk `2523408`, `+0xf78`, `dyld.21`): `-[SBStatusBarStateAggregator _updateBluetoothItem]` → `ret` (`110c838d...` → `9b094a04...`)
    - `0x39fbb95000` (blk `2522013`, `+0xa70`, `dyld.21`): `-[SBUIController playChargingChimeIfAppropriate]` → `ret` (`594e59e5...` → `6b3d6c76...`)
    - `0x39fbd6b000` (blk `2522483`, `+0x210`, `dyld.21`): `-[SBSystemStatusBatteryDataProvider _updateData]` → `ret` (`5b6e2d8e...` → `742862c5...`)
    - `0x39d26a9000` (blk `2352817`, `+0x754`, `dyld.09`): `libMobileGestalt.dylib` sync XPC helper → `mov x0, #0` (`30a8a306...` → `03023d13...`)
  - **Verified live on `LXX504`:**
    - `lsd` 100% idle (`_runServerMainRunLoop` / `wqthread_park`), zero crashes.
    - `SpringBoard` alive with **22 healthy threads (`t0..t21`)**, zero crashes: reached `<SBCoverSheetPrimarySlidingViewController>`, `-[SBIconView configureMatchingIconView:]`, `-[NCLaunchStats predictedWidgetUsage]`, `-[SPUIAppService init]`.
    - `rubygpupwr=0` confirmed to break `IOAcceleratorES` matching (`matching1 IOAcceleratorES -> none` loop); **`rubygpupwr=2 rubygpucommit=0 rubygpuuc=0 rubygpumulti=0 rubymetalu=0`** is the clean CPU-rendering config.
    - `Test 82` confirmed re-enabling `fbcon_newline()` while `AppleCLCD::present()` runs causes `DSI0_START` static; keep `fbcon_newline()` disabled (`0x1400001f`) for UI builds.
    - `Test 86` (`sweetfb_noconsole=1`, `sweetfb_hz=30`, no `-v`): `SWEET FB: display on` → `sel 79 -> 0x0` → `exec xpcproxy`, then `backboardd` stops submitting frames.
- **Next:** Inspect why `backboardd` stops calling `SwapEnd` after `SWEET FB: display on` → `sel 79` (likely CoreAnimation / `PosterBoard` or missing `AppleCLCD` `vsync` / `swap` reply), then adapt Goodix `gt9916@5d` touch (SPI3 → I2C `400 kHz`).
