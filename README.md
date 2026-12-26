<div align="center">

# Swiftcast

**English** | [한국어](README.ko.md)

![Platform](https://img.shields.io/badge/platform-Windows%20x64-0078D6?style=flat-square&logo=windows)
[![CI](https://github.com/bloooowfish/Swiftcast/actions/workflows/ci.yml/badge.svg)](https://github.com/bloooowfish/Swiftcast/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/bloooowfish/Swiftcast?style=flat-square)](https://github.com/bloooowfish/Swiftcast/releases)
[![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support-FF5E5B?style=flat-square&logo=ko-fi&logoColor=white)](https://ko-fi.com/blooowfish)

A lightweight performance tool that helps FINAL FANTASY XIV run more efficiently on Windows.

<br>

<a href="https://github.com/bloooowfish/Swiftcast/releases/latest">
  <img src="docs/download-en.svg" alt="Download Swiftcast - Latest Release (Windows x64)" width="420">
</a>

</div>

---

<p align="center">
  <img src="docs/PREVIEW.webp" alt="Swiftcast Preview" width="800">
</p>

## Overview

- **Drop-in and removable**: Works cleanly with zero modifications to any game files on disk.
- **25 lossless CPU & GPU pipeline optimizations**: Combines 21 CPU optimizations (collision, animation, culling, command sorting, allocator and bone spinlock contention relief, chained worker wakeup, lock-free staging pool) with 4 bit-exact D3D11 GPU pipeline optimizations (`gpu_copy_dedup`, `gpu_shadow_cache`, `gpu_query_dnf`, `gpu_cmd_batch`).
- **Optional non-menu Extra Boost suite with auto-protection**: All 4 options default strictly OFF (`gpu_v28_shadow_throttle=0`, `gpu_csm_far_throttle=0`, `gpu_refract_coalesce=0`, `cpu_crowd_anim_throttle=0`). Targets GPU- and crowd-heavy scenes without lowering any in-game graphics menu option and without hiding housing furniture or indirect lights (respecting Patch `7.51` display-culling rollback and indirect-lighting behavior) — pacing unchanged local-light shadows, staggered distant sun/moon cascades (`CSM2`/`CSM3`), redundant refraction scene-color copies (`CB.0..CB.C`), and distant (`>= 22m`) crowd bone math, while automatically restoring full original quality during cutscenes, `/gpose`, high-res captures, and camera cuts.
- **Native NVIDIA NGX DLSS bridge & HUD-less screen sharpening (optional)**: Switches between `NVIDIA Driver` (`310+`), `Game Built-in`, or a `Custom File` (`nvngx_dlss.dll`) without an external upscaler proxy DLL, exposing quality presets (`C`/`E`/`J`/`K`/`L`/`M`), upscaling modes (`DLAA` / `Ultra Q` / `Quality`–`Ultra P` / `Custom 33–100%, default 75%`), `Dynamic Resolution` lock (`Fixed Scale (Rec.)`), and post-DLSS `Screen Sharpening (Excludes UI)` (FidelityFX RCAS + motion clarity boost) that leaves menus and text untouched (`dlss_override=0` by default).
- **Optional input latency reduction**: Limits pre-queued frames (`dxgi_max_latency=2` by default) without hooking swap-chain `Present` or `ResizeBuffers`.
- **5-tab live Direct2D tray UI**: Provides a `General` tab (`Performance Optimization`, 5 clickable `Categories`, `DLSS Enhancement` summary, `Input Latency`), `Details` (5 group toggles and 25 per-feature tiles), `Extra Boost` (4 non-menu opt-in toggles with compact overview and live auto-protection pill), live `DLSS` controls, and troubleshooting/diagnostics copy (`Info`), storing settings, logs, and the DLSS cache under `%LocalAppData%\Swiftcast`.

## Quick Start

> Make sure the game is closed before installing, and do not overwrite an existing `version.dll` from another mod.

1. Download the latest archive from [Releases](https://github.com/bloooowfish/Swiftcast/releases/latest) (or click the download button above) and extract `version.dll` into your FINAL FANTASY XIV `game` folder.
2. Launch the game. On first run, `swiftcast.ini` and `swiftcast_logs` are created automatically under `%LocalAppData%\Swiftcast` with recommended settings (if an earlier version's `swiftcast.ini` is present in the `game` folder, it is migrated once automatically); on every launch, a brief status toast confirms that Swiftcast is running (set `ui_toast=0` in `swiftcast.ini` to disable).
3. Open **Swiftcast** from the system tray to toggle features on the fly or adjust language, input latency, `Extra Boost`, and `DLSS Enhancement` settings.
4. Press `Ctrl+Shift+F12` at any time to toggle **Performance Optimization** on or off from in-game (configurable via `ui_hotkey` in `swiftcast.ini`; set `ui_hotkey=none` to disable).

### Uninstall

Close the game and delete `version.dll` from your `game` folder (and optionally delete `%LocalAppData%\Swiftcast` to remove saved settings and logs).

## Compatibility & Notice

- **Terms of Service**: Swiftcast patches executable code in memory at runtime; use at your own risk.
- **Filename compatibility**: Releases ship as `version.dll`, avoiding filename clashes with XivAlexander (`dinput8.dll`), ReShade (`dxgi.dll`), and OptiScaler (`winmm.dll`).
- **OptiScaler coexistence**: If OptiScaler is detected in the `game` folder, only `DLSS Enhancement` yields cleanly without installing DLSS hooks; all 25 lossless optimizations and `Extra Boost` remain active.
- **Dalamud plugins**: If a plugin hooks or signature-scans the same function bytes, disable that single item in the tray UI or INI.

## Build & Documentation

- Full build (all DLL variants + 21 offline self-test binaries / 43 verification runs): `.\scripts\build.ps1`
- Release DLL only (`out\perf\version.dll`): `.\scripts\build.ps1 -ReleaseOnly`
- Offline verification suite: `.\scripts\run_offline_tests.ps1`

For code-level details on each optimization and its stock counterpart, see the Technical Reference ([English](docs/DEVELOPMENT.md) | [한국어](docs/DEVELOPMENT.ko.md)).

## Credits

The following projects were used as references during development. No code from either project is included in Swiftcast.

- [FFXIVClientStructs](https://github.com/aers/FFXIVClientStructs): research on game client structures and function names
- [Dalamud](https://github.com/goatcorp/Dalamud): hooking conventions and plugin compatibility

## License

Swiftcast is released under the [MIT License](LICENSE).

## Disclaimer

Swiftcast is an unofficial, fan-made tool and is not affiliated with, endorsed, sponsored, or approved by SQUARE ENIX CO., LTD. or any of its affiliates.

FINAL FANTASY is a registered trademark of Square Enix Holdings Co., Ltd.<br>
FINAL FANTASY XIV © SQUARE ENIX CO., LTD. All Rights Reserved.<br>
All other trademarks are the property of their respective owners.
