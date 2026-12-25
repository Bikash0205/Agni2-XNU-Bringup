# Agni2-XNU-Bringup (`LXX504` / MediaTek `MT6877`)

Bare-metal **XNU (`xnu-8796.141.3`) / iOS 16.7.16** bring-up research for the **Lava Agni 2 5G (`LXX504`, Dimensity 7050 `MT6877`)**, using [`lky005/ruby-ios-bringup`](https://github.com/lky005/ruby-ios-bringup) (`v0.11.0`) as the reference.

See [`PORT_PLAN.md`](PORT_PLAN.md) for the verified hardware comparison table (`ruby` vs `LXX504`).

## Layout
- `.github/workflows/xnu-lxx504.yml` — `macos-15` + Xcode 16.0 GitHub Actions workflow (`ALLOW_PUBLIC_UPSTREAM=1`, no private secrets required).
- `tools/mkboot_v4_agni2.py` — offline Android boot image **v4** (`40 MiB`, page `4096`) packer/inspector (`inspect`, `inject`, `wrap --arm64-header --pad-partition`).
- `shim/` — freestanding AArch64 early FDT & framebuffer probe (`fb_probe.{S,c,ld}`, `build.sh`).
- `dtb/` — decompiled stock `LXX504` DTS files (`lxx504_dtb_0.dts`, `lxx504_dtbo_0.dts`).

## Build `fb_probe` locally (Ubuntu)
```bash
./shim/build.sh
```
Produces `out/fb_probe.bin` and `out/boot_fb_probe_lxx504.img` (`40.00 MiB`, v4, **offline only**).

## Run the XNU kernel build on GitHub Actions
1. Create an empty repository on GitHub (e.g. `Agni2-XNU-Bringup`).
2. Push this branch:
   ```bash
   git remote add origin https://github.com/<your-user>/Agni2-XNU-Bringup.git
   git push -u origin main
   ```
3. Open **Actions → `xnu-lxx504-0360` → Run workflow** (`macos-15`, Xcode `16.0`).
4. Download the `xnu-lxx504-kernel` artifact when finished.

## Safety
- Nothing in this repository flashes partitions automatically.
- Keep a verified stock/working ROM backup before any `fastboot` test boot.
- Never overwrite device-unique partitions (`nvram`, `nvdata`, `nvcfg`, `protect1/2`, `persist`, `proinfo`).
