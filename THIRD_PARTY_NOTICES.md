# Third-party notices

This repository uses three licenses. The first lines of each source file name its license, with an `SPDX-License-Identifier` tag.

| License | What it covers | Full text |
| --- | --- | --- |
| MIT | Everything written for this project | [LICENSE](LICENSE) |
| GPL-3.0-only, with M-VAVE's linking exception | The files based on M-VAVE's SMK-37 Open | [LICENSES/m-vave/LICENSE.md](LICENSES/m-vave/LICENSE.md) |
| MIT and Apache-2.0 | The files based on JieLi's AC79 SDK | [LICENSE](LICENSE) and [LICENSES/Apache-2.0.txt](LICENSES/Apache-2.0.txt) |

## M-VAVE SMK-37 Open

- Source: [github.com/m-vave/smk37_open](https://github.com/m-vave/smk37_open), commit `931d8c0b8c07b0f8ab7a3b4904553a34575e18db`.
- Copyright (c) 2026 珠海笙科智能科技有限公司 (M-VAVE).
- License: GNU GPL version 3 only, with M-VAVE's additional permission under section 7. The full text is in [LICENSES/m-vave/LICENSE.md](LICENSES/m-vave/LICENSE.md). M-VAVE's license asks for its [THIRD_PARTY.md](LICENSES/m-vave/THIRD_PARTY.md) to go with it, so that's there too.

These files are based on it. Each one says it was modified for this project in 2026, and what changed.

| File | Based on |
| --- | --- |
| `fw/src/display.c`, `fw/src/display.h` | `app/board/lcd.inc`, `app/board/fm1_lcd_hw.h`, `app/board/panel.c` and `app/screen.c` |
| `fw/src/scan_hw.c`, `fw/src/scan_hw.h` | `app/board/scan.c` |
| `src/core/smk37_scan.c`, `src/core/smk37_scan.h` | `app/board/scan.c` |
| `src/core/pad_lights.c`, `src/core/pad_lights.h` | `app/board/panel.c` |
| `tools/package-fw.ps1` | `sdk/Build.ps1` |
| `tools/wheel-replay.py` | The wheel filter in `app/board/scan.c` |

`tools/package-fw.ps1` also uses two things from your own copy of SMK-37 Open. Neither is in this repository:

- `sdk/Package.cs`, the packager. MIT, Copyright (c) 2023 Andrey Grigoryev (kagaimiq), 2026 M-VAVE.
- The boot and update files in `sdk/tools/pack`: `uboot.boot`, `ota.bin`, `cfg_tool.bin` and `boot-config.bin`. M-VAVE distributes them under the Apache License 2.0. Every firmware package includes them.

## JieLi AC79 AIoT SDK

- Source: [gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK](https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK), tag `AC79NN_SDK_V1.2.14_2026-10-13`, commit `5fa84a9b2f723a5e9337ad79dc2ad741fc98fe2d`.
- Copyright (c) 2024-2026 Zhuhai Jieli Technology Co., Ltd.
- License: Apache License 2.0. The full text is in [LICENSES/Apache-2.0.txt](LICENSES/Apache-2.0.txt). The SDK has no NOTICE file.

These files are adapted from the SDK. Each one says it was changed for this firmware in 2026.

| File | Based on |
| --- | --- |
| `fw/Makefile` | The compiler flags, defines and include paths in the demo Makefiles |
| `fw/include/app_config.h`, `fw/src/app_main.c` | `demo_hello` |
| `fw/src/board.c` | The `demo_hello` and `demo_audio` board files |
| `fw/src/usb/usb_core.c` | The SDK's USB device code: `usb_device.c`, `descriptor.c`, `user_setup.c` and `task_pc.c` |
| `fw/src/usb/midi2_usb.c` | The SDK's `cdc.c` and `hid.c` class drivers |

The SDK itself isn't in this repository. The firmware build compiles parts of it and links its prebuilt libraries.

## Windows MIDI Services

- Source: [github.com/microsoft/MIDI](https://github.com/microsoft/MIDI).
- Copyright (c) Microsoft Corporation.
- License: MIT, below.

`src/core/ble_jr.c` and `src/core/ble_jr.h` adapt the schedule that Windows MIDI Services' Bluetooth LE MIDI transport uses to send JR Clocks.

```text
MIT License

Copyright (c) Microsoft Corporation.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Built firmware

A firmware package built from this repository holds more than this repository's code:

- Code compiled from the JieLi SDK's sources.
- The SDK's prebuilt libraries, which come without source: `cpu`, `event`, `system`, `cfg_tool`, `fs`, `common_lib` and `update`, and, in Bluetooth builds, `wl_rf_common`, `btctrler`, `btstack`, `crypto_toolbox_Osize` and `lib_ccm_aes`. They're part of the SDK's Apache-2.0 release, and parts of them carry their own licenses and notices.
- The C, math, C++ and compiler runtime libraries that come with the SDK, from newlib and LLVM. They keep their own licenses and notices.
- M-VAVE's boot and update files, listed above.

Because the package includes the GPL-covered files, the firmware as a whole is covered by GPL-3.0-only. If you share a package you built, include the notices for everything above, and make sure you can meet the GPL's requirements for providing source. M-VAVE's [THIRD_PARTY.md](LICENSES/m-vave/THIRD_PARTY.md) has notices for most of these parts. This project doesn't publish packages yet. The [README](README.md) explains why.
