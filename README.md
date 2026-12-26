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

- **Single-file drop-in, clean uninstall**: Runs with zero modifications to game files on disk — just place `version.dll` in `game`, while settings and logs live separately under `%LocalAppData%\Swiftcast`.
- **25 lossless optimizations**: Eliminates redundant CPU and GPU work in crowded cities and large-scale duties without lowering graphics quality or altering gameplay behavior.
- **Optional Extra Boost with auto-protection**: Improves frame rates in lighting-heavy interiors and crowds by pacing shadow, refraction-copy, and distant crowd updates — without hiding housing furniture or lowering in-game settings — and automatically restores full quality during cutscenes and `/gpose`.
- **Optional latest DLSS & UI-safe sharpening**: Upgrades DLSS to the latest NVIDIA driver version without external upscaler mods, with `DLAA`, custom render scale, dynamic-resolution lock, and 3D-only sharpening that keeps text and HUD crisp.
- **Lower input latency & live controls**: Reduces pre-queued frames for snappier response, with a system-tray window and `Ctrl+Shift+F12` hotkey to toggle optimizations in-game at any time.

## Quick Start

> Make sure the game is closed before installing, and do not overwrite an existing `version.dll` from another mod.

1. Download the latest archive from [Releases](https://github.com/bloooowfish/Swiftcast/releases/latest) (or click the download button above) and extract `version.dll` into your FINAL FANTASY XIV `game` folder.
2. Launch the game. Recommended settings and logs are created automatically under `%LocalAppData%\Swiftcast`, and a brief startup toast confirms that Swiftcast is active.
3. Open **Swiftcast** from the system tray to adjust features, input latency, `Extra Boost`, `DLSS`, or language on the fly.
4. Press `Ctrl+Shift+F12` at any time to toggle **Performance Optimization** on or off in-game.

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
