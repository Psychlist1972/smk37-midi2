# Installing the MIDI 2.0 firmware on an M-VAVE SMK-37 Pro or Elite

This firmware turns an M-VAVE SMK-37 Pro or SMK-37 Elite into a MIDI 2.0 keyboard controller. Over USB it's a USB MIDI 2.0 device. It also does MIDI 2.0 over Bluetooth LE, but only as a preview: that part is based on a draft of the Bluetooth LE MIDI 2.0 specification, so it will change. Don't use it as a reference for your own work. Use the official specification from the MIDI Association when it's released, which is expected in early 2027.

This firmware replaces M-VAVE's firmware, so the keyboard doesn't have M-VAVE's own features until you put M-VAVE's firmware back.

This is an unofficial project. It isn't made or supported by M-VAVE or JieLi. Installing custom firmware is at your own risk. You make a full backup first, and the steps below show how to go back.

## What you need

- An SMK-37 Pro or an SMK-37 Elite.
- A USB **data** cable. Charge-only cables don't work. Plug it straight into the computer, not through a hub.
- A Windows, macOS or Linux computer for M-Flasher, the free tool that writes the firmware.
- The firmware package for your model. There's one for each model, and they must not be mixed:
  - SMK-37 Pro: `smk37-pro-midi2-<version>.fwsc`
  - SMK-37 Elite: `smk37-elite-midi2-<version>.fwsc`

Ready-made packages aren't published yet. The README explains why. Until they are, build the package yourself, as described in [Building it yourself](#building-it-yourself) below.

Installing the Pro package on an Elite makes the keyboard report itself as a Pro until you restore your backup.

## Step 1: Get M-Flasher

M-Flasher is a free, open-source tool by Julius Vitkauskas. It backs up, restores and installs firmware on M-VAVE keyboards over USB. It isn't from M-VAVE either.

1. Download it from the [M-Flasher download page](https://jvitkauskas.github.io/m-apps/flasher/), which picks the right file for your computer. All versions are on its [releases page](https://github.com/jvitkauskas/m-flasher/releases).
2. On Windows, extract the zip and run `M-Flasher.exe`. If Windows says "Windows protected your PC", choose **More info**, then **Run anyway**. If Microsoft Defender flags a brand-new release, see "Microsoft Defender" in the `README.txt` that comes with it.
3. When M-Flasher finds the keyboard, Windows asks to let it make changes. It needs administrator rights to send the keyboard commands.

M-Flasher has its own [step-by-step guide](https://jvitkauskas.github.io/m-apps/flasher/guide/). Use it if anything below doesn't match what you see.

## Step 2: Back up the whole keyboard

Do this before you change anything. The backup is how you get the keyboard back exactly as it came, including its factory calibration and Bluetooth address.

1. Switch the keyboard on with M-VAVE's firmware running, and connect it.
2. M-Flasher finds it over USB MIDI. Click **DOWNLOAD MODE**. The keyboard restarts into the chip's download mode. Its screen doesn't change, and nothing shows up in File Explorer or Finder. That's normal.
3. M-Flasher reads the keyboard and shows its model, firmware and bootloader. Click **Back up the whole flash**.
4. Keep the backup somewhere safe. On Windows, M-Flasher saves it in `Documents\M-Flasher\backups`.

## Step 3: Install m-bootloader (once per keyboard)

m-bootloader is a free, open-source replacement for the keyboard's bootloader, also by Julius Vitkauskas. Install it before the MIDI 2.0 firmware. Here's why it matters:

- M-Flasher's **DOWNLOAD MODE** button only works while M-VAVE's firmware (or a firmware that knows the same message) is running. This firmware doesn't answer it.
- M-VAVE's bootloader has no button combination for download mode.
- With m-bootloader, holding **SEQ REC** while you switch the keyboard on always starts download mode. So you can always reinstall, restore your backup or go back to M-VAVE's firmware, whatever firmware is on the keyboard.

To install it:

1. With the keyboard still in download mode from step 2, M-Flasher offers to install m-bootloader after it reads the keyboard. Choose **Yes**, check the change it shows you, and confirm. If you skipped it, M-Flasher's **Flash bootloader** button installs it later.
2. Unplug the keyboard and switch it off.
3. Test it: hold **SEQ REC**, switch the keyboard on, and connect it. M-Flasher should find it in download mode.

This firmware was tested with m-bootloader 2.4. M-Flasher includes the current version, and newer versions start firmware the same way.

M-VAVE's own updates put M-VAVE's bootloader back. If you install one later, install m-bootloader again afterward.

## Step 4: Install the MIDI 2.0 firmware

1. Put the keyboard in download mode: switch it off, hold **SEQ REC**, switch it on, and connect it.
2. In M-Flasher, choose **Install firmware (.fwsc)** and pick the package for your model.
3. M-Flasher checks that the package matches the keyboard and shows what it will write. Check it and confirm. It takes about 10 seconds. It keeps the bootloader, and it never writes the keyboard's factory data.
4. Unplug the keyboard and switch it off and on again.

The screen shows **MIDI 2.0** with the octave under it. Above it, **USB** appears in purple while a computer has the keyboard open over USB, and **BLUETOOTH** in light blue while it's connected over Bluetooth.

From the command line, the same steps are `m-flasher firmware <package>.fwsc` and then `m-flasher restart`.

## Using the keyboard

Over USB, the keyboard shows up as **SMK-37 Pro MIDI 2.0** or **SMK-37 Elite MIDI 2.0**, with three function blocks, each on its own group:

| Control | Function block (group) | Sends |
| --- | --- | --- |
| 37 keys | Keyboard (1) | Notes on channel 1, with high-resolution velocity |
| Pitch wheel | Keyboard (1) | High-resolution pitch bend, channel 1 |
| Mod wheel | Keyboard (1) | Modulation (CC 1), channel 1, high resolution |
| Pedal | Keyboard (1) | Sustain (CC 64), channel 1 |
| 16 pads | Pads (2) | Notes 36 to 51 on channel 10, with polyphonic pressure while held. Each pad lights up when hit, in a color that follows how hard you hit it. |
| 4 faders | Controllers (3) | CC 20 to 23, channel 1 |
| 8 encoders | Controllers (3) | CC 24 to 31, channel 1, high resolution |
| Other buttons | Controllers (3) | CC 102 to 119 (except 106 and 107), channel 1, off or on |

- **OCT-** and **OCT+** (**OCTAVE-** and **OCTAVE+** on the Elite) move the keys down or up an octave, from -4 to +3. Press both together to go back to 0.
- **<** and **>** step through the programs of a synth that supports MIDI-CI Property Exchange program lists, and show the program's name on the screen. The in-box General MIDI Synth in Windows MIDI Services is one. For its replies to come back, route the synth's output to the keyboard's input.

For Bluetooth, power the keyboard from a charger or power bank instead of the computer, because whenever a computer has it open over USB, USB wins. Then connect to it from your computer's Bluetooth MIDI settings. Bluetooth MIDI 2.0 needs a host with preview support for it, such as the preview in Windows MIDI Services. Because both sides are based on a draft, a newer host may stop working with this firmware until the firmware is updated to the official specification. The keyboard also offers standard Bluetooth MIDI 1.0 for other hosts, but that hasn't been tested yet. Bluetooth has been tested on the Elite. The Pro has the same radio, but Bluetooth hasn't been tried on one yet.

## Going back to M-VAVE's firmware

Either of these works:

- **Restore your backup.** Put the keyboard in download mode (hold **SEQ REC** while switching on), then use **Restore a backup** in M-Flasher. This puts back everything from step 2, M-VAVE's bootloader included. To keep m-bootloader instead, tick **Keep this unit's bootloader**.
- **Install M-VAVE's firmware package.** Download the SMK-37 Pro or Elite firmware from [M-VAVE's downloads page](https://www.m-vave.com/download), and install it with **Install firmware (.fwsc)**, the same way as step 4.

## If something goes wrong

- **M-Flasher doesn't find the keyboard:** use a USB data cable, plug it straight into the computer, and try another USB port.
- **The keyboard doesn't start after an install:** hold **SEQ PLAY** while switching it on to open m-bootloader's recovery menu. Or hold **SEQ REC** for download mode, and install the firmware again or restore your backup. m-bootloader also opens its menu by itself if the firmware is damaged.
- **Newer keyboards:** some SMK-37 Elites sold from late 2026 have a different flash chip. M-Flasher shows it under **Device info** as `0xB36014 (new)`. This firmware has only been tested on two keyboards whose flash chip shows as `0x856014`.

## Building it yourself

You need Windows and PowerShell 7 (`pwsh`). Put each of these where the build scripts look for them, inside your copy of this repository:

| What | Where to get it | Where it goes |
| --- | --- | --- |
| JieLi AC79 SDK (Apache-2.0) | `git clone https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK.git`, then check out tag `AC79NN_SDK_V1.2.14_2026-10-13` (commit `5fa84a9b2f723a5e9337ad79dc2ad741fc98fe2d`) | `third_party\fw-AC79_AIoT_SDK` |
| JieLi pi32v2 toolchain 2.5.3 for Windows | [2.5.3.exe](https://jl-update.oss-cn-shenzhen.aliyuncs.com/2.5.3.exe), 52,860,672 bytes, SHA-256 `399BD518A28E47A7A0394506CEBD5BF658748A58CD6B7C02512E24B4B88C5A5E`. It's the version M-VAVE's open SDK names. See also [JieLi's toolchain page](https://doc.zh-jieli.com/Tools/zh-cn/dev_tools/dev_env/jl_toolchain.html). | The installer puts it in `C:\JL`. Copy that folder to `toolchain\jl-extract\C\JL`, so the compiler is at `toolchain\jl-extract\C\JL\pi32\bin\clang.exe`. |
| M-VAVE SMK37 Open, for its MIT-licensed packer (`sdk\Package.cs`) and its boot and update files (`sdk\tools\pack`, Apache-2.0) | `git clone https://github.com/m-vave/smk37_open.git` (built against commit `931d8c0b8c07b0f8ab7a3b4904553a34575e18db`) | `third_party\smk37_open` |

`make` comes with the SDK. To build and package the Elite firmware with Bluetooth:

```powershell
pwsh -NoProfile -File tools\build-fw.ps1 -Ble -Elite
pwsh -NoProfile -File tools\package-fw.ps1 -Ble -Elite
```

The package is in `fw\build-scan-ble-elite\generated\`. Leave out `-Elite` for the Pro, and `-Ble` for a USB-only image.

The portable code in `src\core` has host tests. They build with the clang that comes with Visual Studio, so install Visual Studio or its Build Tools with the **C++ Clang Compiler for Windows** component:

```powershell
pwsh -NoProfile -File tools\run-host-tests.ps1
```

The Python scripts in `tools` read captures and reports. They need Python 3, and the capture analyzers also need NumPy (`pip install numpy`).
