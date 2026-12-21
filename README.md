# MIDI 2.0 firmware for the M-VAVE SMK-37 Pro and Elite

This is experimental firmware that turns an M-VAVE SMK-37 Pro or SMK-37 Elite keyboard into a MIDI 2.0 controller. Over USB, it's a USB MIDI 2.0 device. Over Bluetooth LE, it offers an early preview of Bluetooth MIDI 2.0 that's based on a draft specification.

It's a personal project by Pete Brown. It isn't made, supported or endorsed by M-VAVE, JieLi, Microsoft or the MIDI Association. Product names are used only to say which hardware it runs on. Installing custom firmware is at your own risk.

Nothing here conveys any additional rights over the third-party licenses contained in this repo.

## What it does

- **USB MIDI 2.0.** The keyboard shows up as **SMK-37 Pro MIDI 2.0** or **SMK-37 Elite MIDI 2.0** and sends Universal MIDI Packets (UMP). It tells the host its name, a unique ID, and three function blocks, each on its own group: Keyboard, Pads and Controllers. Hosts without USB MIDI 2.0 support see a USB MIDI 1.0 device instead.
- **High-resolution controls.** Key velocity from the timing of each key's two contacts, polyphonic pressure on the 16 pads, high-resolution pitch bend and modulation from the wheels, and high-resolution encoders. If the host asks for the MIDI 1.0 Protocol, the same controls send MIDI 1.0 messages.
- **MIDI-CI.** The **<** and **>** buttons step through a synth's programs by name, using MIDI-CI Property Exchange, and show each name on the screen. The keyboard also answers MIDI-CI Discovery.
- **Display and pad lights.** The screen shows how the keyboard is connected (**USB** or **BLUETOOTH**), "MIDI 2.0", and the octave. Each pad lights up when you hit it, in a color that shows how hard you hit it.
- **Bluetooth LE MIDI 2.0 preview.** UMP over Bluetooth LE with JR Timestamps, plus standard Bluetooth MIDI 1.0 for other hosts. See [About the Bluetooth preview](#about-the-bluetooth-preview).

There's a full list of what each control sends in [Using the keyboard](docs/install.md#using-the-keyboard).

## Supported keyboards

| Model | USB MIDI 2.0 | Bluetooth LE MIDI 2.0 preview |
| --- | --- | --- |
| SMK-37 Pro | Tested | Built, but not tried yet |
| SMK-37 Elite | Tested | Tested |

It's been tested on one keyboard of each model, with MIDI 2.0 hosts. The USB MIDI 1.0 fallback and Bluetooth MIDI 1.0 haven't been tested yet. Some SMK-37 Elites sold from late 2026 have a different flash chip, and haven't been tested either.

## Installing it

Ready-made firmware packages aren't published yet. The [License](#license) section explains why. For now, you build the package yourself and install it with two free tools by Julius Vitkauskas: M-Flasher, which installs firmware, and m-bootloader, which lets you always get back to download mode.

[docs/install.md](docs/install.md) walks you through it: back up the keyboard, install m-bootloader, install the firmware, and go back to M-VAVE's firmware whenever you like. It also covers [building it yourself](docs/install.md#building-it-yourself).

## About the Bluetooth preview

The Bluetooth LE MIDI 2.0 support is based on a draft of the specification. It's here so people can try MIDI 2.0 over Bluetooth early, and it may change. It's not a reference, and neither is any host's preview support for it. If you're building your own product, use the official specification from the MIDI Association when it's released, which is expected in early 2027.

To use it, you need a host with preview support for Bluetooth LE MIDI 2.0, such as the preview in Windows MIDI Services. A newer host may stop working with this firmware until the firmware is updated to the official specification.

## What's in the repository

| Folder | What's in it |
| --- | --- |
| `src/core` | Portable C code with no hardware access: UMP, the USB MIDI 2.0 descriptors, Bluetooth LE MIDI, MIDI-CI, the key and controller scan logic, and the map from controls to MIDI messages |
| `fw` | The firmware itself: the JieLi SDK set-up, the USB and Bluetooth drivers, the display, the scan hardware, and the tasks that tie them together |
| `test` | Tests for `src/core` that run on a PC |
| `tools` | Scripts to build, package and test the firmware, and scripts that analyze captures from the keyboard |
| `docs` | The install guide and the development log |

## How it was made

AI coding agents wrote this firmware. Pete Brown directed the work, tested it on the keyboards, and made the decisions. The agents wrote the code, the tests and the [development log](docs/development-log.md). The log records the work as it happened, including the measurements behind the pad and wheel tuning.

## IDs it uses

- **USB vendor and product ID:** `1209:0001`, a [pid.codes](https://pid.codes) test ID. It's only for testing, so anyone who publishes packages needs a product ID of their own.
- **System Exclusive ID:** `7D`, the ID for non-commercial use. The firmware uses it in its device identity and its development messages.

## License

This repository uses three licenses:

- Code written for this project is under the [MIT License](LICENSE).
- Files based on M-VAVE's SMK-37 Open are under the GNU GPL version 3 only, with M-VAVE's linking exception.
- Files adapted from JieLi's AC79 SDK are under both the MIT License and the Apache License 2.0.

Each file says which in its first lines. [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) lists the files, where they came from, and the full license texts.

Ready-made firmware packages aren't published yet. A package combines M-VAVE's GPL-licensed code with JieLi's prebuilt libraries, which come without source, so packages will wait until that's been cleared with M-VAVE.

## Thanks

- **M-VAVE**, for publishing SMK-37 Open. This firmware's scan, display and pad light code is based on it.
- **JieLi**, for the AC79 AIoT SDK.
- **Julius Vitkauskas**, for M-Flasher and m-bootloader, which make it safe to try custom firmware and to go back.
- **Andrey Grigoryev (kagaimiq)**, whose jl-misctools are the basis of M-VAVE's packager.
- **Windows MIDI Services**, whose Bluetooth LE MIDI transport's JR Clock schedule this firmware adapts.
- **Géry Casiez, Nicolas Roussel and Daniel Vogel**, for the 1€ filter (CHI 2012), which smooths the wheels.
