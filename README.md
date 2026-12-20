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
- **Bit-exact or output-equivalent**: Speeds up CPU bottlenecks across collision, animation, culling, memory allocation, and worker scheduling while keeping original client behavior.
- **Optional latency reduction**: Limits queued frames (`dxgi_max_latency=2` by default) without hooking swap-chain `Present` or `ResizeBuffers`.
- **Live tray UI**: Toggle individual optimizations on the fly from the Windows system tray, switch between English and Korean, and auto-save settings to `swiftcast.ini`.

## Quick Start

> Make sure the game is closed before installing, and do not overwrite an existing `version.dll` from another mod.

1. Download the latest archive from [Releases](https://github.com/bloooowfish/Swiftcast/releases/latest) (or click the download button above) and extract `version.dll` into your FINAL FANTASY XIV `game` folder.
2. Launch the game. On first run, `swiftcast.ini` and `swiftcast_logs` are created automatically under `%LocalAppData%\Swiftcast` with recommended settings (if an earlier version's `swiftcast.ini` is present in the `game` folder, it is migrated once automatically); on every launch, a brief status toast confirms that Swiftcast is running (set `ui_toast=0` in `swiftcast.ini` to disable).
3. Open **Swiftcast** from the system tray to toggle features on the fly or adjust language and frame latency settings.
4. Press `Ctrl+Shift+F12` at any time to toggle **CPU Optimization** on or off from in-game (configurable via `ui_hotkey` in `swiftcast.ini`; set `ui_hotkey=none` to disable).

### Uninstall

Close the game and delete `version.dll` from your `game` folder (and optionally delete `%LocalAppData%\Swiftcast` to remove saved settings and logs).

## Compatibility & Notice

- **Terms of Service**: Swiftcast patches executable code in memory at runtime; use at your own risk.
- **Filename compatibility**: Releases ship as `version.dll`, avoiding filename clashes with XivAlexander (`dinput8.dll`), ReShade (`dxgi.dll`), and OptiScaler (`winmm.dll`).
- **Dalamud plugins**: If a plugin hooks or signature-scans the same function bytes, disable that single item in the tray UI or INI.

## Build & Documentation

- Full build (all DLL variants + 17 offline self-tests): `.\scripts\build.ps1`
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
