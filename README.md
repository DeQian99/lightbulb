# New shooting UI for Lumix S5 II

My fork of [LoredCast/lightbulb](https://github.com/LoredCast/lightbulb) (GPL-2.0). It injects my own shooting UI through the upstream zero-write RAM shell; the stock system and menus keep running underneath, value changes go through stock, exit or battery pull returns to stock.

I'm pausing. I don't have the energy for round after round of real-camera testing. The code, readout mappings, and method are all here — pick it up if you want. Daily-use progress is roughly 35%.

[简体中文](README.zh-CN.md) | English

> [!WARNING]
> S5 II firmware **3.7** only. Read the [disclaimer (Chinese)](DISCLAIMER.zh-CN.md) first. Unofficial; use at your own risk.

## Working

- Five live readouts: shutter, aperture, ISO, photo style (incl. Real Time LUT), colour temperature.
- Q toggles the control centre; DISP toggles stock/new UI.
- Power-cycling returns cleanly to stock; warm boot is off by default.
- True-colour baked UI has run on the real rear screen; no more unconditional full-frame redraw while idle.
- Unmapped items show `--`. No invented values.

## Not done

- Mode, exposure compensation, touch coordinates, auto ISO: unmapped.
- Stock info and focus/detection boxes share the GR1 layer, so releasing the boxes overlaps information.
- WB/ISO/EV secondary screens not drawn yet; changes go through stock.
- Long-exposure encoding mapped to 4 s; beyond that and Bulb uncollected.
- Power work done, no controlled comparison yet. Playback, portrait, level: not done.

## Not in this repo

UI assets (`LBUI.BIN`, baked sprites/glyphs), raw logs, RAM snapshots. Make your own 960x640 assets or draw in-camera. Some build references are missing too — supply them or trim the target. Re-collect on your own camera to verify the mappings.

## If you continue

Order I'd suggest: mode and exposure compensation, then touch coordinates, then auto ISO, white-balance position, detection type, shots remaining, battery bars, orientation, long exposure/Bulb. Method: [readout mapping (Chinese)](docs/research/读数映射与方法.md).

One variable at a time, hold 3 s. Stop on heat, abnormal drain, black screen, frozen values. Power off or exit before removing the card.

## Dependencies

- Payload: clang, ld.lld, llvm-objcopy, llvm-objdump, make, python3.
- USB script: `pyusb>=1.2`; Windows service mode may need a WinUSB driver.
- Studio: CMake 3.22+, C++20, SDL3; Android also needs JDK/SDK/NDK.

## Links

- [Disclaimer (Chinese)](DISCLAIMER.zh-CN.md)
- [Readout mapping and method (Chinese)](docs/research/读数映射与方法.md)
- [Progress preview](docs/preview/index.html)
- [Third-party notices](THIRD_PARTY.md)
- [File index (Chinese)](docs/文件作用索引.md)
