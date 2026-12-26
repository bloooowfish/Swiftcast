# Changelog

## [1.4.0](https://github.com/bloooowfish/Swiftcast/compare/v1.3.1...v1.4.0) (2026-12-26)


### Features

* **boost:** add non-menu Extra Boost suite and 5-card Boost tab ([#11](https://github.com/bloooowfish/Swiftcast/issues/11)) ([ed892d6](https://github.com/bloooowfish/Swiftcast/commit/ed892d6b68eb590eaea73f78aff006f68a04f47e))

## [1.3.1](https://github.com/bloooowfish/Swiftcast/compare/v1.3.0...v1.3.1) (2026-12-25)


### Bug Fixes

* **gpu:** remove GTAO preset-lowering toggle from Extra Boost ([#9](https://github.com/bloooowfish/Swiftcast/issues/9)) ([5290d87](https://github.com/bloooowfish/Swiftcast/commit/5290d87a3f67dc312264e734139f088d70ce678a))

## [1.3.0](https://github.com/bloooowfish/Swiftcast/compare/v1.2.0...v1.3.0) (2026-12-25)


### Features

* add 25th lossless optimization, opt-in Extra Boost GPU mode, and 5-tab UI ([#7](https://github.com/bloooowfish/Swiftcast/issues/7)) ([8dd149b](https://github.com/bloooowfish/Swiftcast/commit/8dd149b899e4f79b61a7abbf634c3b2346e89b58))
* **cpu:** add bone_spinlock TTAS spinlock, lock-free staging capacity registry, epoch chain-wake throttle, and 2-bone AVX2 skinning ([8dd149b](https://github.com/bloooowfish/Swiftcast/commit/8dd149b899e4f79b61a7abbf634c3b2346e89b58))
* **dlss:** match stock integer-truncated render width, cache RCAS views/CB, and add 1-SRV no-motion RCAS shader ([8dd149b](https://github.com/bloooowfish/Swiftcast/commit/8dd149b899e4f79b61a7abbf634c3b2346e89b58))
* **gpu:** add zero-restore shadow SRV swap, user-mode viewport/scissor dirty filtering, and opt-in Extra Boost (VIEW_28 shadow throttle + standard GTAO) with 4-way auto-bypass ([8dd149b](https://github.com/bloooowfish/Swiftcast/commit/8dd149b899e4f79b61a7abbf634c3b2346e89b58))
* **ui:** expand Direct2D tray UI to 5 tabs with Extra Boost controls and cfg_ver=3 INI upgrade migration ([8dd149b](https://github.com/bloooowfish/Swiftcast/commit/8dd149b899e4f79b61a7abbf634c3b2346e89b58))

## [1.2.0](https://github.com/bloooowfish/Swiftcast/compare/v1.1.0...v1.2.0) (2026-12-24)


### Features

* add lossless GPU optimizations, native DLSS enhancement, and 4-tab UI ([#5](https://github.com/bloooowfish/Swiftcast/issues/5)) ([c835e13](https://github.com/bloooowfish/Swiftcast/commit/c835e1302cce81345766bd8e77d36e190f28ab02))
* **dlss:** add native NVIDIA NGX DLSS enhancement bridge, HUD-free post-DLSS RCAS sharpening, and PE-verified OptiScaler coexistence ([c835e13](https://github.com/bloooowfish/Swiftcast/commit/c835e1302cce81345766bd8e77d36e190f28ab02))
* **gpu:** add 4 lossless D3D11 pipeline optimizations (gpu_copy_dedup, gpu_shadow_cache, gpu_query_dnf, gpu_cmd_batch) ([c835e13](https://github.com/bloooowfish/Swiftcast/commit/c835e1302cce81345766bd8e77d36e190f28ab02))
* **ui:** expand Direct2D tray UI to 4 tabs with per-category toggles, live DLSS controls, and UTF-16LE INI persistence ([c835e13](https://github.com/bloooowfish/Swiftcast/commit/c835e1302cce81345766bd8e77d36e190f28ab02))

## [1.1.0](https://github.com/bloooowfish/Swiftcast/compare/v1.0.2...v1.1.0) (2026-12-20)


### Features

* **config:** store settings and logs under %LOCALAPPDATA%\Swiftcast ([9199ae0](https://github.com/bloooowfish/Swiftcast/commit/9199ae00cda2daa87c48b920a08287717e7164b8))

## [1.0.2](https://github.com/bloooowfish/Swiftcast/compare/v1.0.1...v1.0.2) (2026-12-14)


### Bug Fixes

* **ui:** defer startup toast until game window is visible ([09a37db](https://github.com/bloooowfish/Swiftcast/commit/09a37dbb74d510d5e2fce2180270ef350728e4d6))

## [1.0.1](https://github.com/bloooowfish/Swiftcast/compare/v1.0.0...v1.0.1) (2026-12-14)


### Bug Fixes

* **ui:** show startup status toast on every launch and add ui_toast option ([4bc9462](https://github.com/bloooowfish/Swiftcast/commit/4bc946290ef659ae7f0c649cafc9cc7434a19e41))

## [1.0.0](https://github.com/bloooowfish/Swiftcast/compare/v0.8.0...v1.0.0) (2026-12-13)


### Features

* **core:** add feature activity flags, overwriter lookup, and 4 UI groups ([f1d5c90](https://github.com/bloooowfish/Swiftcast/commit/f1d5c903bb02a1394348608815c4c45c932a95fe))
* **ui:** add About card, group headers, two-step reset and auto-clearing footer messages ([a938286](https://github.com/bloooowfish/Swiftcast/commit/a9382860a6050dcbd4f32bf215515d1e8c5a19c2))
* **ui:** redesign tray UI with fixed layout, tooltips, banners, hotkey, and tray menu ([c001781](https://github.com/bloooowfish/Swiftcast/commit/c001781f4eff723415686bd7f1215d74f12150ab))
* **ui:** replace NIF_INFO tray balloons with instant native Direct2D toast ([b3d5c4d](https://github.com/bloooowfish/Swiftcast/commit/b3d5c4dc092423690ceaca225209ae3c9e1fa7a5))


### Bug Fixes

* **core:** harden DllMain detach, JSON/path formatting, AOB bounds, and hook engine ([49df5e0](https://github.com/bloooowfish/Swiftcast/commit/49df5e0b2b6e27d7c6cfda8f81420bd61b738729))
* **engine:** resolve live-toggle races, SIMD/allocator guards, and DXGI flip lifecycle ([c285cac](https://github.com/bloooowfish/Swiftcast/commit/c285cac39c96217d90deb25e9a759a2929c099e0))
* **test:** allow transient Windows threadpool handle jitter in ui_selftest ([f1eaf4b](https://github.com/bloooowfish/Swiftcast/commit/f1eaf4becf1a8c9dd8c3a85b0373d4dc44907eca))
* **test:** isolate ui_selftest from physical mouse events and sync repaints ([69fba54](https://github.com/bloooowfish/Swiftcast/commit/69fba547dcc1125a1ae093b173d39a280373c766))
* **ui:** increase spacing between troubleshooting description and buttons ([c29a6b1](https://github.com/bloooowfish/Swiftcast/commit/c29a6b10ee5a0a82f7b2198e58836c4f437027c3))
* **ui:** keep consistent dot gutter alignment on detail tiles ([d711da4](https://github.com/bloooowfish/Swiftcast/commit/d711da4fc9735f64103a12166bcc3c129b46c123))
* **ui:** keep credits in the documentation and show the standard notice in the About card ([7ad2f2d](https://github.com/bloooowfish/Swiftcast/commit/7ad2f2d1e77a4b7a69487c004c71c3d1c4587ddb))
* **ui:** label the About card link button GitHub ([20d5193](https://github.com/bloooowfish/Swiftcast/commit/20d519309f8fc9687628c67a68343197cfe19c0d))
* **ui:** use DPI-aware window sizing, preserve pending INI edits, and harden D2D init ([4db1464](https://github.com/bloooowfish/Swiftcast/commit/4db1464153a2e439df119e2b65654583e2969bbb))


### Miscellaneous Chores

* prepare 1.0.0 release ([cdf0270](https://github.com/bloooowfish/Swiftcast/commit/cdf02700c48302048d1d9758acfc9e308d40db10))
