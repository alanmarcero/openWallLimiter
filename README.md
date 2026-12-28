# openWallLimiter

Mastering brickwall limiter with five response styles, pre-limiter high-pass and low-pass filters, true-peak protection, up to 16x oversampling, and BS.1770 loudness metering.

[Download latest release](https://github.com/alanmarcero/openWallLimiter/releases/latest) | [Install with OpenVST Manager](https://github.com/alanmarcero/alan-m-OpenVSTManager-releases/releases/latest) | [All plugins](https://alanmarcero.com/plugins)

![openWallLimiter mastering limiter editor](docs/screenshots/preview.png)

## Features

- Five limiting styles tuned for different mastering targets:

| Style | Character |
| --- | --- |
| Modern | Balanced response with fast transient recovery. |
| Smooth | Slower attack and rounded recovery for transparent limiting. |
| Aggressive | Fast recovery with higher transient clipping allowance. |
| Safe | Slow recovery with intentional clipping disabled. |
| Classic | Steady recovery profile. |

- Pre-limiter linear-phase high-pass filter (10 to 200 Hz) and low-pass filter (8 to 24 kHz), each bypassable with selectable 12, 24, 48, 72, or 96 dB/oct Butterworth slopes.
- Threshold (-30 to 0 dB) and Ceiling (-30 to 0 dB) with optional level linking, plus Input drive (-12 to +12 dB), Stereo width (0% to 200%), and Spectral tilt (-6 to +6 dB).
- Detailed dynamics shaping: Release multiplier (0.1x to 10x), Clip allowance (0% to 100%), Upward compression (0 to +10 dB), Transient link (0% to 100%), Release link (0% to 100%), and Lookahead (0 to 10 ms).
- True peak guard with selectable Off, 2x, 4x, 8x, or 16x linear-phase FIR oversampling (True peak enforces at least 4x). Host latency remains fixed across lookahead, oversampling, and true-peak changes and is displayed in milliseconds and samples in the status bar.
- BS.1770 short-term and integrated loudness metering, 8-second input/output/gain-reduction trace, 1-second peak hold, True peak max readout, clip indicators, and Loudness target helpers (Streaming -14 LUFS, Club -9 LUFS, or Custom) with one-click Drive to target.
- Gain match, Delta auditioning, global Bypass, and psychoacoustic noise-shaped TPDF dither (Off, 24-bit Shaped, 16-bit Shaped).
- 48 factory presets across seven dance genres (12 Uplifting plus 6 each in Rolling, Progressive, Psy, Tech, Bass & Breaks, and Classic), exposed as DAW programs alongside a searchable user preset library in `Documents/Alan Marcero/openWallLimiter/Presets`.
- Resizable editor window, Undo/Redo (Cmd/Ctrl+Z, Shift+Cmd/Ctrl+Z), A/B comparison slots with copy controls, right-click MIDI CC mapping, and per-parameter locking. Supports mono and stereo tracks.

## Installation

Recommended: install and keep the plugin updated with [OpenVST Manager](https://github.com/alanmarcero/alan-m-OpenVSTManager-releases/releases/latest).

Manual install on Windows x64:

1. Download `openWallLimiter-Windows-x64.zip` from the [latest release](https://github.com/alanmarcero/openWallLimiter/releases/latest) (SHA-256 checksums are included in `SHA256SUMS.txt`).
2. Extract `openWallLimiter.vst3` into `C:\Program Files\Common Files\VST3\`.
3. Rescan plugins in your DAW.

Standard plugin folders if building or installing on other platforms:

| Platform | Format | Default folder |
| --- | --- | --- |
| Windows | VST3 | `C:\Program Files\Common Files\VST3\` |
| macOS | VST3 | `~/Library/Audio/Plug-Ins/VST3/` |
| macOS | AU | `~/Library/Audio/Plug-Ins/Components/` |
| Linux | VST3 | `~/.vst3/` |

## Formats and platforms

| Platform | CMake targets | Prebuilt GitHub release |
| --- | --- | --- |
| Windows x64 | VST3, Standalone | `openWallLimiter-Windows-x64.zip` |
| macOS 11+ | VST3, Audio Unit (AU), Standalone | Build from source |
| Linux | VST3, Standalone | Build from source |

All plugins in this suite are in beta. macOS and Linux release builds are not kept up to date yet, so the Windows x64 build is the current prebuilt download. Features and UI layouts can change between releases.

## Build from source

Requires CMake 3.22 or newer and a C++20 compiler. CMake fetches JUCE 8.0.9 automatically via `FetchContent`.

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

To build only the core limiter library and unit tests without JUCE:

```sh
cmake -B build-core -DCMAKE_BUILD_TYPE=Release -DOWL_BUILD_PLUGIN=OFF
cmake --build build-core --parallel
ctest --test-dir build-core --output-on-failure
```

## License

GNU Affero General Public License v3.0 (AGPL-3.0). See [LICENSE](LICENSE) and [THIRD_PARTY.md](THIRD_PARTY.md) for terms and attributions. JUCE remains under its own license.
