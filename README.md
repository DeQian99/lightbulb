# New shooting UI for Lumix S5 II — DeQian99 fork of Lightbulb

## Development paused

Active development is paused due to personal time and real-camera testing costs. The current base is published for the community to continue: readout mappings and the HUD framework are in place, unmapped items remain for follow-up. The project is not terminated; contributions are welcome. Upstream is [LoredCast/lightbulb](https://github.com/LoredCast/lightbulb) (GPL-2.0); the original work here is the new shooting UI, readout mappings, and method. See the [file index (Chinese)](docs/文件作用索引.md) for the purpose of each file.

[简体中文](README.zh-CN.md) | English

> [!WARNING]
> Experimental research for the Panasonic LUMIX S5 II on firmware **3.7** only. Read the [disclaimer (Chinese)](DISCLAIMER.zh-CN.md) before using, building, installing, or continuing this work. This is not an official Panasonic product and carries no guarantee of safety or fitness; use is at your own risk.

## Before you start: scope and missing pieces

This repository provides only the comparatively low-risk, publishable parts: the shooting-UI framework idea, HUD code, verified readout mappings, collection method, and known issues. It does **not** provide probe, dump, or memory-write tools, firmware, keys, the GPT image pack, raw camera logs, RAM snapshots, or personal files. Those omissions are intentional; successors must prepare and judge the rest themselves and bear their own risk. A disclaimer reduces risk; it cannot guarantee complete immunity.

This is not a turnkey product and a fresh clone is not guaranteed to build or run on camera:

- UI assets are missing: `LBUI.BIN`, baked sprites, glyphs, and whole-word assets are not included. Prepare your own 960x640 transparent assets and coordinates, or draw in-camera.
- Build references are incomplete: some sources, tools, fonts, catalog data, and third-party directories referenced by the Makefile/CMake files were removed during cleanup. Restore them from lawful sources or remove the references and narrow the build target.
- Raw evidence is missing: mappings are documented without raw logs or snapshots. Re-collect on your own camera to verify them.
- Unmapped items remain blank: mode, exposure compensation, touch coordinates, auto ISO, detection type, shots remaining, white-balance position, long exposures beyond 4 seconds/Bulb, battery-bar calibration, and orientation. Keep showing `--`; do not invent values.

## Framework idea (fill in the rest yourself)

Zero-write RAM injection through the upstream shell; custom drawing on the private display plane at 960x640; stock system/menu/value changes underneath; provider exposes only multi-evidence verified readings; Q control centre, DISP two-state toggle, stock shutter/REC behaviour while menus are open; signature-based redraw suppression. Stock information and focus/detection boxes share the GR1 layer, so releasing stock boxes overlaps information until coordinates are mapped and custom boxes replace them.

## Prerequisites and dependencies

S5 II (DC-S5M2) on firmware exactly 3.7, spare battery, backed-up card, card reader or data-capable USB-C cable, disclaimer and GPL-2.0 read first, recovery by normal exit or battery pull, no live card removal. Payload build needs clang, ld.lld, llvm-objcopy, llvm-objdump, make, and python3. Python helper needs `pyusb>=1.2`. Studio framework needs CMake 3.22+, C++20, and SDL3; libusb is optional; Android also needs JDK/SDK/NDK. Missing assets and third-party pieces must be supplied lawfully or their references removed.

## Real-camera mapping order

1. Log integrity and five-readout regression. 2. Shooting mode and exposure compensation. 3. Touch coordinates. 4. Auto ISO, white-balance position, detection type, shots remaining, battery bars, orientation, long exposure/Bulb. 5. Secondary screens and custom focus/detection boxes, then controlled power comparison. Change one variable at a time; stop on heat, abnormal drain, black screen, or frozen values.

## Progress preview


A read-only progress page is at [`docs/preview/index.html`](docs/preview/index.html).

## Current progress (2026-12-21)

Custom shooting UI injected through Lightbulb's zero-write, RAM-only shell; stock menu logic unchanged; exit or battery pull returns to stock. Five live readouts follow the camera (shutter, aperture, ISO, photo style, colour temperature); unmapped items show `--`. Q toggles the control centre, DISP toggles stock/new UI, power-cycling returns cleanly to stock. Shooting mode, exposure compensation, touch coordinates and auto ISO are not yet mapped. Daily-use progress is roughly 35%.

## Repository boundaries

- [Disclaimer (Chinese)](DISCLAIMER.zh-CN.md)
- [Readout mapping and method (Chinese)](docs/research/读数映射与方法.md)
- [Progress preview](docs/preview/index.html)
- [Third-party notices](THIRD_PARTY.md)
- [File index (Chinese)](docs/文件作用索引.md)

This repository contains the original HUD code, method, and mapping conclusions. It does **not** contain the GPT image pack, raw camera logs, RAM snapshots, or personal files. Upstream documentation and research material have been removed; see the upstream link above.
