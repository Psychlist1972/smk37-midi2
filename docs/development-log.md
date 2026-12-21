# Development log

This is the development log kept while bringing the firmware up on two keyboards, an SMK-37 Pro and an SMK-37 Elite. AI coding agents wrote it as the work went on, while Pete tested on the keyboards and made the decisions, so "I" in the log is an agent. Every live step (launching a program, flashing, plugging in, opening a MIDI port) needed Pete's OK first, and no JieLi vendor program (`isd_download`, `fw_add`, `ufw_maker`, `fat_image_tool`, `SM01-DFU`) was run without asking.

It's a record of the work as it happened, so some early sections describe plans, guesses, and code that changed later. The captures and flash backups it names, under `captures\` and `backup\`, aren't in the repository. Neither is the source of other projects under `third_party\`, such as M-VAVE's open firmware and M-Flasher.

The Bluetooth LE MIDI 2.0 support is based on a draft of the specification, and the specification will change. If you're building your own Bluetooth LE MIDI 2.0 product, use the official specification from the MIDI Association when it's released in early 2027.

## The images

All of them are built by `tools\build-fw.ps1` and packed by `tools\package-fw.ps1` with M-VAVE's MIT packer. Product string `SMK-37 Pro_8999001`. The eighth Dec 19 2026 rebuild splits the panel into three function blocks on three groups, makes buttons 4 and 5 the octave buttons, and draws "MIDI 2.0" and the octave on the display (see "Function blocks, octave and display" below; the self-test image changed too, because it presents the same blocks). The seventh reports a moving wheel up to every 2.4 ms instead of 10, and reports where a wheel actually stopped once it has been still for a whole window (see "Wheel resolution and the unit ID" below). The sixth read the wheels in fractions of a count and sent the unit ID as the Product Instance Id. The fifth widened the mod wheel's stop margin from 3 to 10 counts at each end (see the Dec 19 checklist result in step 5). The fourth stopped the USB task spinning while the host is slow, raised the cable check's offline limit, and added USB start and stop counts to the reset report (see "Dropping off the bus" below). The third added the reset report. The second read the factory wheel calibration, stopped repeating unchanged wheel values, and ignored an empty pedal jack (see the scan result below). The first served the interface and Group Terminal Block name strings.

| Image | What it does | File |
| --- | --- | --- |
| Self-test | Enumerates as a USB MIDI 2.0 device and plays a note with a CC 74 sweep. Reads no keys, and doesn't drive the display. | `fw\build-selftest\generated\SMK37_MIDI2_SELFTEST.fwsc` |
| Scan | The keyboard: keys, pads, pad pressure, faders, encoders, buttons, pedal and wheels, and the display. Dec 20 2026 evening build: also shows "USB" in purple above "MIDI 2.0" while a USB host has it. | `fw\build-scan\generated\SMK37_MIDI2_SCAN.fwsc` |
| Scan with raw wheels | The scan image, plus the wheels' readings as 15-bit controllers 110 (pitch wheel) and 111 (modulation wheel) on channel 16, in 1/32 counts. For tuning only. | `fw\build-scan-raw\generated\SMK37_MIDI2_SCAN_RAW.fwsc` |
| Scan with Bluetooth LE MIDI | The scan image, plus BLE MIDI (UMP and MIDI 1.0 characteristics). Build only so far: do not flash before the BLE steps below. | `fw\build-scan-ble\generated\SMK37_MIDI2_SCAN_BLE.fwsc` |
| Elite, scan with Bluetooth LE MIDI | Dec 20 2026, third build: the scan image with BLE MIDI, named "SMK-37 Elite MIDI 2.0", package product `SMK-37 Elite_8999001`. Asks for exactly 7.5 ms first, sends JR Timestamps and JR Clocks, and shows "BLUETOOTH" or "USB" above "MIDI 2.0". For Pete's Elite. Ran Dec 20 2026 8:12 PM: Windows shows timestamps from the device. See "The Elite BLE image" below. | `fw\build-scan\generated\SMK37_MIDI2_SCAN_BLE_ELITE.fwsc` (a copy of `fw\build-scan-ble-elite\generated\`) |

`tools\dump-descriptors.ps1` prints the USB descriptors the firmware will present. Compare them with USBView once the board runs.

## The reset report

Every USB image sends a System Exclusive message right after each Endpoint Info Notification, so any monitor that records discovery records it too. It's for development and goes on group 1 (UMP group 0). It is three Data 64 packets, `3016 7D52 xxxx xxxx`, `3026 xxxx xxxx xxxx` and `3034 xxxx xxxx 0000`, carrying 16 bytes: `7D 52`, then the SDK's reset reason (3 bytes), the PMU's raw reset source (2 bytes), the low byte of the system's raw reset source (2 bytes), the seconds since start-up (3 bytes), the USB start count (2 bytes) and the USB stop count (2 bytes). Each field is split into 7-bit groups, most significant first. A start is the SDK's cable check seeing a host. A stop is it deciding the host has gone, which takes the keyboard off the bus. (The third rebuild's version had two packets and no counts.) Reset reason bits (`enum sys_reset_type`): 0x002 core 1.2 V, 0x004 watchdog, 0x008 VCM, 0x010 software (also what an exception does), 0x020 alarm wake, 0x040 port wake, 0x080 long press, 0x100 power on, 0x200 low supply voltage, 0x400 low-power timer wake.

To ask for it at any time, send an Endpoint Discovery for endpoint info only: `midi endpoint send-message 0xF0000101 0x00000001 0x00000000 0x00000000 --endpoint-id <id>`, with a monitor open. Uptime that goes down between two reports means the chip reset. Uptime that keeps counting across a USB re-arrival means only the USB link dropped.

Why: during Pete's own capture on Dec 19 2026 (scan image `B67F7A3B…`), the keyboard dropped off USB and came back at 20:28:38, about 17 minutes after it started, and the capture ended with the service's rediscovery. MIDI Monitor didn't crash. The chip has a 4-second watchdog that the idle task feeds, and the SDK's exception handler resets the chip, so the report tells those apart from a power dip or a host-side reset.

## Dropping off the bus (Dec 19 2026)

With the third rebuild (`329A940F…`) the keyboard dropped off USB and came back twice in its first few minutes, at 20:51:00 and 20:53:03, while Pete played pads, wheels and keys. The report after the first return said power-on reset, 118 seconds up: the chip had not reset. Windows logged no USB errors. So the firmware took itself off the bus.

What the SDK library does (from its code in the linked image): a check on the `sys_timer` task, every 50 ms, watches the USB lines. Once a host is seen, it decides the host has gone after more than twice `slave_offline_cnt` checks in a row see a particular line-state bit. The SDK default is 2, so five checks in a row, about 250 ms. Then it posts the event our handler answers by stopping USB. It isn't known what makes that bit read true while plugged in.

The likely cause: `sys_timer` runs at priority 9, under our control (20) and USB (22) tasks, and the SDK's timer queues every missed tick rather than dropping it. The SDK's `usb_g_bulk_write` spins until the host takes the previous packet, for up to 200 jiffies, and our USB task called it whenever there was something to send. A busy USB task can hold `sys_timer` off, and then its late checks run back to back, microseconds apart, all seeing the same line state.

Changes in the fourth rebuild: the USB task writes only when the IN endpoint is free, and the endpoint's transmit interrupt wakes it to send the next packet. The offline limit is 100 (200 checks, 10 seconds). The report counts USB starts and stops. A start count above 1 with a matching stop count means the cable check did it. A drop with no new stop means something else did.

**Result, Dec 19 2026 (fourth rebuild, scan `4F6F8CC2…`):** flashed at about 21:08. No drop in 40 minutes: several minutes of play, then 30.71 minutes untouched, then play again. The first key after the idle stretch arrived normally, the device's arrival time stayed 21:08:47, and Windows logged no USB events. USB selective suspend is on in the test PC's power plan, and the USB MIDI 2.0 driver allows Windows to suspend the device after 15 minutes. Whether it did suspend isn't known, but input worked either way, so no keep-alive (clock or Active Sensing) is needed.

## Wheel resolution and the unit ID (sixth and seventh rebuilds, Dec 19 2026)

The fifth rebuild's wheels had about 96 steps each way (pitch) and 212 (mod), and updated every 38.6 ms or more. The scan took M-VAVE's approach: a block of 32 samples, all moving the same way, averaged and shifted back to whole 10-bit counts.

Now each wheel keeps a running sum of its last 32 samples (about 1.2 ms apart), which is its position in 1/32 counts (0 to 32736). Every 8 samples, about every 10 ms, it can report. A position more than 48 (1.5 counts) from the last report moves the report to within 48 of it, so a moving wheel is followed in steps of a fraction of a count, and noise at rest sends nothing. The cost is that a report sits up to 1.5 counts short of where the wheel stopped, which the margins absorb: the pitch wheel's full-bend margin is now 15 counts (was 10; a light push fell 2 to 3 counts short), so full bend is 102 counts from center on the Pro, and the mod wheel's 10-count margins cover the 1.5 too. Modulation is now 16-bit before it is scaled to 32 bits. With the MIDI 1.0 Protocol, a wheel move only sends when the 7-bit (mod) or 14-bit (pitch) value the host gets changes.

How many of the new steps are real depends on the ADC's noise, which hasn't been measured. If the readings never move between codes, the gain is small; with a count or so of noise it's about 2 more bits. The raw image's CC 110 and 111 now carry the 1/32-count readings and would show it. The hold of 1.5 counts is a guess too: if a wheel left still in mid-travel still sends now and then, raise `WHEEL_HOLD` in `smk37_scan.c`.

The UMP Product Instance Id was the fixed string `SMK37-PROTOTYPE`. It's now the unit ID, the same 16 hex digits as the USB serial number (the first 8 bytes of the flash chip's unique ID), formatted in one place (`midi2_unit_id` in `midi2_identity.c`). The USB serial's bytes are unchanged, which matters: Windows builds the device's instance ID from it, and so the MIDI endpoint ID. Moving the Pro to a hub on Dec 19 kept both.

The sixth rebuild on the Pro (Dec 19, on the hub): pitch bend came in fine steps 9.5 to 9.9 ms apart, which Pete called still a very coarse rate for a controller, even for MIDI 1.0. A push to the top stopped at 99.78% (`FF6EFFFF`), not 100%: the last report sat within the 1.5-count hold, short of the stop.

The seventh rebuild fixes both. A moving wheel can now report every 2 samples, about every 2.4 ms. And once a wheel that has moved stays within the hold for a whole window (16 checks, about 39 ms), it reports the exact position it stopped at, once. So a push to a stop now ends on the stop's reading, and the margins reach full scale from there. A wheel left alone after that sends nothing, because noise inside the hold isn't a move. What hasn't changed is the window: the 32-sample sum trails a move by about 19 ms, whatever the report rate. Shortening it needs the ADC noise measurement first.

Faster reports mean more events: up to about 410 a second from each wheel while it moves. The scan ring holds 256 and the USB queue takes them easily, but the BLE image hasn't been tried at this rate. It may need its own report interval.

What to check after flashing: the Product Instance Id Notification reads the unit ID, the same 16 hex digits as the USB serial number; the endpoint ID is unchanged; a slow pitch or mod wheel move sends values about 2.4 ms apart in small steps; a push to either stop ends on exactly `FFFFFFFF` or `00000000` (pitch) or 0 and 100% (mod), even a light one; both wheels rest at exactly zero or center, with nothing sent while they're left alone, including the mod wheel parked in mid-travel.

**Result, Dec 19 2026 (seventh rebuild, scan `033888D0…`):** Pete's capture (`captures\pro-scan\wheels-seventh-rebuild.txt`, 2,975 messages over 157 s) and his words: the rate "is better now for sure", it settles back to 50% correctly, but "it has a hard time hitting the extremes unless I really slam it", which he's OK with for now. The numbers:

- 83% of pitch reports and 90% of mod reports came 2 to 3 ms apart.
- Every settle report came 38 to 39 ms after the one before it, and nothing followed while the wheel was left alone (for example 1.46 minutes with nothing sent, and the mod wheel parked at 58.28% and 54.45%, though only for 0.25 and 0.7 s).
- Quick pushes up reached exactly `FFFFFFFF` three times. Pushes held against the top settled at 95.66% to 99.43%, 0.6 to 9 counts short of the 102-count reach. Because the settle report is the exact average, that's where the wheel really was: the top stop gives under light force.
- Down, 2 of 4 pushes reached exactly `00000000`, and the others stopped at 0.02% and 0.15%. The mod wheel reached both 0 and 100%.
- One CC 64 of 0, 0.2 s into the first mod wheel move. It's the once-per-power-on pedal message: the empty jack's first reading arrives before USB is up and is dropped, so the first one sent is the first time crosstalk from the shared multiplexer moves it.

The pitch margin isn't changed yet. The stop measurement below gives the numbers to set it from.

## Function blocks, octave and display (eighth rebuild, Dec 19 2026)

Pete asked for three function blocks (Keyboard: keys, mod and pitch bend; Pads; Controllers: buttons, encoders, faders), "MIDI 2.0" on the display, and the octave buttons. What changed:

- **Blocks.** Three static function blocks and three Group Terminal Blocks, as in the mapping table below, with the names served as USB strings 5, 6 and 7. The Group Terminal Blocks for Pads and Controllers are IN only (device to host); the function blocks are Output, UI hint Sender. Alternate setting 0 (USB MIDI 1.0) has one cable, so every group is sent on cable 0 there.
- **Octave.** Buttons 4 and 5 are the octave buttons. They're M-VAVE's OCT− and OCT+ in their open firmware's button map, and they light the octave LEDs there. Which physical buttons those are on the Pro hasn't been checked. The map tests cover the steps, both limits, both together, a key held across a change, and a lost button release.
- **Display.** `fw\src\display.c` drives the 240 × 240 ST7789 panel on SPI1, with M-VAVE's pins, set-up sequence and 5 × 7 font (GPL-3.0-only with the linking exception, credited in the file). It draws once at power-on, then only the octave line when the octave changes. It runs in its own task under every other task but idle, so it can't delay MIDI. It costs about 1.7 KB of code and 3 KB of RAM, counting its task stack. M-VAVE's code has no backlight pin, so the backlight is taken to be always on. The self-test image doesn't start the display.
- Host tests: 87,409 checks, no failures, with sanitizers.

What to check, with Pete's OK, on the scan image `BD3C5D5D…`:

1. Right after power-on: "MIDI 2.0" in white in the middle of the screen, and "OCTAVE 0" in cyan under it. If the screen stays dark or shows noise, the keyboard should still work. Say what it shows.
2. MIDI Settings, or `midi endpoint properties`: three function blocks, Keyboard (group 1, bidirectional), Pads (group 2, output) and Controllers (group 3, output), and three Group Terminal Blocks with the same names. If it still shows one block, unplug and replug once.
3. MIDI Monitor: keys, both wheels and the pedal on group 1. Pads and pad pressure on group 2. Faders, encoders and buttons on group 3.
4. The two buttons labeled for octave: no message, the display changes, and the next key is an octave lower or higher. Both together go back to 0. Hold a key, change the octave, let go: the Note Off is for the note that started. If other buttons move the octave instead, the CCs that the octave buttons send on group 3 tell me their numbers (CC 102 + id).

**Result, Dec 20 2026 ~00:25 (scan `BD3C5D5D…`):** Pete: "I see MIDI 2.0 and the current transpose octave on the display. Groups/function blocks enumerate and data from them comes through as expected." His MIDI Monitor screenshot (`captures\pro-scan\eighth-rebuild-groups.png`) shows, all MIDI 2.0 protocol:

- Pads on group 2 "Pads", channel 10: a Note On, polyphonic pressure about every 19 ms, then a Note Off.
- Keys on group 1 "Keyboard", channel 1.
- An encoder (CC 29) and a fader (CC 20) on group 3 "Controllers", channel 1. The encoder steps by 0.78% (1/128) per detent. The fader updates about every 48 ms, the same as before, which is coarse next to the wheels' 2.4 ms. It's a candidate for the same treatment once the noise is measured.

Not yet confirmed: whether buttons 4 and 5 are the ones labeled for octave on the Pro.

**Back and forward buttons, Dec 20 2026 ~00:31:** Pete pressed back, then forward. Back sent CC 104 and forward sent CC 105 on group 3, so back (<) is button 2 and forward (>) is button 3. These are M-VAVE's HOME and SAVE ids in their open firmware's button map. Each press was about 160 to 170 ms long.

## Noise stream and program browser (ninth rebuild, Dec 20 2026, overnight)

Built overnight from the two plans below. Nothing in it has run on the keyboard yet.

- **Noise stream.** The raw wheel sample stream from the plan below, off until asked for. The ADC interrupt copies each pair of raw samples to a 512-pair ring in RAM, and the control task packs them three samples to a MIDI 2.0 controller on channel 16. A request starts it, a "started" message confirms it, and a report at the end gives the pairs sent, the pairs lost, the messages the USB queue didn't take, and the time. It runs only for a USB host using the MIDI 2.0 Protocol, and refuses with a report otherwise.
- **Program browser.** `src\core\ci_browser.c`, the plan below, as a MIDI-CI 1.2 Initiator on the Keyboard block (group 1). The first press of < or > sends Discovery, takes the first device that answers with Property Exchange, and reads its `ProgramList` (`melodic`) 32 programs at a time, in the device's order, up to 256. Each reply chunk is checked for exact lengths, and a damaged page is asked for again after the rest of it goes by, up to three tries. Then < and > step through the list, wrapping at the ends. Holding a button steps by itself after 0.45 s, about 11 a second. The Program Change, with its bank, goes out 0.4 s after the last step, so stepping past ten programs doesn't make the synth load ten. The first program is sent as soon as the list is in, so what the display shows is what plays.
- It also answers MIDI-CI as a Responder that offers nothing: Discovery gets a reply, and any other inquiry addressed to it gets a NAK. Its own Discovery coming back through a routing loop is ignored.
- The browser runs only with a USB host that selected UMP (alternate setting 1). That's the only path messages from the host come in on. Pressed with any other host, the display says "NEEDS USB MIDI 2.0".
- Buttons 2 and 3 no longer send CC 104 and 105.
- The Keyboard function block now says MIDI-CI message version 2 (MIDI-CI 1.2), the same as the in-box synth and Patchbay's CI proxy.
- The USB receive ring went from 8 to 64 packets and the host message queue from 512 to 2,048 words, so a burst of reply chunks can't overrun them.
- Display: a status line in gray at y 182, and the title over two lines in white at y 200 and 218, 20 characters each, wrapped at a space. The font has no lowercase, so titles show in capitals.
- Memory: the browser keeps its list and one page in RAM, 28,264 bytes. The heap still has about 429 KB. Code is 228,544 bytes. The interrupt handlers still call only code in RAM, checked in the disassembly.
- Host tests: 87,731 checks, no failures, with sanitizers. They include a fake synth that chunks its replies the way the in-box General MIDI Synth does, and cover paging, damaged and missing chunks, retries, a 404, a NAK, an Invalidate MUID, stepping, holding, and the Program Change in both protocols.

The image:

| Image | File | Bytes |
| --- | --- | --- |
| Scan, `0FAE0B71` (flash this one) | `fw\build-scan\generated\SMK37_MIDI2_SCAN.fwsc` | 283,188 |

The raw, BLE and self-test images weren't rebuilt overnight. Their packages are from older commits. Rebuild them before using any of them.

### Test steps (ninth rebuild)

Flash the scan image. Then, one at a time:

1. **Quick look.** "MIDI 2.0" and "OCTAVE 0" on the display, keys play, three function blocks. < and > send nothing to MIDI Monitor now.
2. **Noise baseline.** In MIDI Monitor, watch the keyboard, then send `midi endpoint send-message 0x30037D4E 0x1E000000 --endpoint-id <id>`. That's 30 seconds. Leave both wheels alone. The stream is controllers on group 1, channel 16, ending with a report. Save it to a file. `0x30037D4E 0x00000000` stops it early. Runs 2 to 6 from the plan below can follow if the first one looks right.
3. **Program browser.** Start the General MIDI Synth. In Patchbay, connect SMK-37 Pro MIDI 2.0 group 1 to General MIDI Synth group 1, and General MIDI Synth group 1 back to SMK-37 Pro MIDI 2.0 group 1. Press > once. Expected: "FINDING A SYNTH", then "LOADING 32 OF …" counting up, then "1 OF …" with the first program's name, and the keys play that program. Then > and < step, and holding one scrolls.
4. If it shows "NO SYNTH ANSWERED", "PROGRAM LIST FAILED" or "SYNTH SAID …", or sits on "LOADING", save a MIDI Monitor file of the keyboard endpoint covering one press, and note what the display showed.

**Result, Dec 20 2026, about 13:40.** Pete: "Discovery, program list, and the resulting patch changes all works." The MIDI-CI program browser works on the Pro with the in-box General MIDI Synth, through the two Patchbay routes above, on scan image `0FAE0B71`.

## The program list browser (built in the ninth rebuild)

Pete asked whether the keyboard has the memory to ask the in-box General MIDI Synth for its program list with MIDI Capability Inquiry, step through the names with the < and > buttons on the display, and send the program change when done. Yes. The memory is not the limit:

- Code: the scan image uses 221,536 bytes of the 458,752-byte code area, so about 231 KB is free. A MIDI-CI initiator with Discovery, a Property Exchange Get with paging and chunk assembly, and a small purpose-built JSON reader for `title` and `bankPC` would be about 10 to 20 KB.
- RAM: about 470 KB free (`.ram0_data` 13,072 bytes and `.ram0_bss` 28,720 bytes used). 128 melodic names plus the drum kits, at 24 characters, a bank and a program each, is about 4 KB.
- A bigger image shrinks the VM area behind it, which is still about 245 KB for the scan image.
- Logo, for later: a 1-bit 200 × 100 bitmap is 2.5 KB, and a full-color 160 × 90 one is 28.8 KB. Either fits.

How it would work: the Keyboard block (group 1, already bidirectional) does Discovery, then gets `ProgramList` for `melodic` (and `drums`) a page at a time, using the synth's `offset` and `limit` paging, with replies chunked to our maximum System Exclusive size. < and > move through the names on the display. After a short pause, or a press of a third button, it sends one MIDI 2.0 Program Change with the bank on group 1, channel 1.

What it needs outside the keyboard: two Windows MIDI Patchbay routes, keyboard group 1 to the synth and the synth back to keyboard group 1, because MIDI-CI replies go out of the synth's own endpoint. Not checked yet: that the routes carry System Exclusive both ways, and that the synth answers on the group the inquiry came in on.

Effort: about one to two evenings of firmware and host tests, then one live test run. The < and > buttons are back (button 2, CC 104 today) and forward (button 3, CC 105), measured on the Pro on Dec 20.

## Measuring the wheels' noise (built in the ninth rebuild)

Why: each wheel reading averages its last 32 samples, which makes it trail a move by about 19 ms. A shorter window, or a smarter filter, could cut that, but only if the ADC is quiet enough. The noise also decides how big the hold must be for a parked wheel to send nothing, and how much of the fine resolution is real. None of it has been measured. The raw image can't measure it: it sends a wheel only after the 1.5-count hold, so a still wheel sends nothing.

What to build: a raw sample stream in the scan image, off until asked for. On request it sends every unfiltered 10-bit sample from both wheels for a set number of seconds (default 30), three samples to a MIDI 2.0 controller value on channel 16, so about 550 messages a second. The keyboard keeps working normally at the same time, so a capture shows the raw samples and what the mapping sent from them, side by side. The request is a short vendor System Exclusive message sent with `midi endpoint send-message`, as with the reset report. One flash covers the whole measurement, and it can be run again later, for example on a different laptop or hub, without reflashing.

What Pete captures, each 20 to 30 seconds, saved from MIDI Monitor as CSV:

1. Both wheels untouched: pitch at rest, mod at the bottom. This is the baseline noise.
2. The mod wheel parked in mid-travel, untouched.
3. Both wheels untouched while playing pads hard and moving the faders. This shows crosstalk: the wheels share a multiplexer with the faders and the pedal jack, and the pedal jack's reading is already known to move with them.
4. The pitch wheel pushed to the top and held about 3 seconds each: lightly, firmly, then slammed. The same at the bottom, then the mod wheel to each end. This sets the margins from measured stop positions instead of the factory calibration.
5. A few quick flicks of each wheel, to see how fast the wheel itself moves.
6. Optional: run 1 again on another USB power source, such as a laptop on battery.

What I do with it, offline:

- `tools\noise-analyze.py CAPTURE.txt [--timeline SECONDS] [--csv SAMPLES.csv]` reads a MIDI Monitor "Save to file" capture and does the first three items below. It checks for lost messages against the device's end report, and prints each wheel's raw spread, the noise and delay of a 1, 4, 8, 16 and 32-sample average, how often a parked wheel would get past the 1.5-count hold with each, and the strongest repeating frequencies. `--timeline` gives each wheel's minimum, mean and maximum per slice, for the end-stop runs. `--self-test` checks it against a made-up capture.
- For each capture: the spread of the raw codes, the standard deviation and the peak-to-peak, and a spectrum to find any repeating noise (mains hum, the 1 ms USB frame, the scan cycle).
- The noise of an average of 4, 8, 16 and 32 samples, computed from the same raw data, which gives the shortest window that keeps a parked wheel silent.
- Replay the recorded moves through the portable scan code in a host test, comparing the current filter with shorter windows and with an adaptive filter (a 1€ filter: heavy smoothing at rest, light while moving), for delay, stillness at rest, and step size. The recordings become test data, so later changes are checked against them.
- If the ADC is too noisy for a short window, the other lever is sampling the wheels more often. Today the ADC reads 16 pads, 2 wheels and 1 fader or pedal every 1.21 ms. Reading each wheel four times per cycle would make the cycle about 1.6 ms for the pads but give each wheel a sample about every 0.4 ms, which cuts the same 32-sample window's delay to about 6 ms.

What it costs: an evening of firmware work and host tests, one flash, and about 10 minutes of captures. The decision it feeds is the window length, the hold, the margins, and whether to sample the wheels more often. The same analysis could cover the faders next. They update about every 50 ms today.

**Run 1 result, Dec 20 2026 ~13:10 (scan `0FAE0B71…`, both wheels untouched, nothing else played).** The keyboard reported 24,784 cycles in 30,000 ms (1.210 ms each), none lost and none refused by USB. MIDI Monitor counted 16,526 messages, exactly the 8,261 pairs plus 4 System Exclusive packets, so nothing was lost on the way. It kept the last 10,000, the last 18.1 s. Kept as `captures\pro-scan\noise-run1-rest.txt`.

- Pitch at rest: mean 506.6, standard deviation 1.74 counts, 99% within 501 to 512. Mod at the bottom: mean 640.6, standard deviation 1.33, 99% within 637 to 644. Pitch is the noisier.
- The noise is random from one sample to the next (correlation +0.10 and +0.09), and averaging cuts it almost as much as truly random noise would. So taking more samples is worth as much as waiting longer for them.
- No hum: no frequency stands out, and none is above about 0.1 count, including 60, 120 and 180 Hz and USB's 1 ms frame (it would show at 174 Hz). No spikes either: a median of 3 before the average made things no better.
- The ADC's codes are uneven. Some almost never turn up (pitch 502 and 511, mod 638), and their neighbors turn up more often. The noise spreads readings across several codes, so the average still moves smoothly, but finer than about one count it isn't exactly linear.
- How often a parked wheel would send something, per second, for each window and hold. The worse of the two wheels is shown, which is always pitch:

| Window | Delay | Hold 1.5 | Hold 2.0 | Hold 2.5 | Hold 3.0 |
| --- | --- | --- | --- | --- | --- |
| 8 | 4.2 ms | 18.7 | 9.4 | 0.8 | 0 |
| 12 | 6.7 ms | 8.9 | 0.2 | 0 | 0 |
| 16 | 9.1 ms | 1.1 | 0 | 0 | 0 |
| 24 | 13.9 ms | 0.7 | 0 | 0 | 0 |
| 32 (today) | 18.8 ms | 0 | 0 | 0 | 0 |

What it means: the 32-sample window and 1.5-count hold are the only pair that's quiet today. A 16-sample window with a 2-count hold halves the delay to 9 ms and was quiet for these 18 s, but the report then trails a moving wheel by 2 counts instead of 1.5, until it stops and the settle report gives the exact value. Because the noise is random, reading each wheel four times per ADC cycle would keep today's quiet and step size with about 6 ms of delay. That's more work, and it has to be checked against pad velocity. Before choosing, run 3 (playing pads and faders, for crosstalk) and run 5 (flicks, for how fast the wheels move) are needed. A 15-second run, `0x30037D4E 0x0F000000`, is about 8,270 messages plus whatever is played, so it fits in MIDI Monitor's 10,000 unless the pads are played hard throughout.

**Run 3 result, Dec 20 2026 ~13:20 (pads, two faders and a button played during a 15 s run, wheels untouched; then, after the stream ended, both wheels moved).** Kept as `captures\pro-scan\noise-run3-pads-faders-wheels.txt`. 12,387 cycles in 15,000 ms, none lost or refused, all decoded.

- No crosstalk. Neither wheel's reading follows fader position (correlation within ±0.08 for faders 20 and 21 and button 108 over 0% to 100%) or pad playing (mod 639.66 with pads active against 639.62 idle). Pitch was the same as at rest: standard deviation 1.74.
- The mod wheel's reading crept 1.6 counts toward the modulation end during the run, steadily, unrelated to what was played. It looks like the wheel easing off its bottom stop. It stayed inside the 10-count stop margin, so the mapping sent one CC 1 of 0%, and one CC 64 of 0% came from the empty pedal jack. Nothing else came from the wheels or the pedal at rest.
- With pads and faders going, the quiet pairs for pitch are 24 samples with a 2-count hold, or 16 with 2.5. 16 with 2.0 sent twice in 15 s.
- "Batches": during the stream, the longest gap between stream messages was 13 ms, and the stream never ran more than 12.5 ms behind a steady clock. The stream goes out as about 6 messages every 10 ms, because the control task picks up the samples on its 10 ms tick, and nothing else wakes it for them. That's harmless to the measurement, since the samples are counted, not timed on arrival. Normal messages aren't held for the tick: pad, fader and wheel events wake the task. The long gaps in the capture, up to 4.5 s, are all after the stream ended, between bursts of playing.
- The wheel moves happened after the stream had ended, so they have only the mapped output: 239 pitch bends over 3.1 s and 1,548 mod CCs over 11 s. Run 5 still needs the stream running during the flicks.

**Run 5 result and replay, Dec 20 2026 ~13:30 (pitch flicks 0 to 2 s, mod flicks 2 to 3.7 s, mod parked mid-travel from about 3.7 s).** Kept as `captures\pro-scan\noise-run5-flicks-parked.txt`. 12,380 cycles in 15,000 ms, none lost. The last 2 cycles didn't fill a message, so 12,378 were decoded.

- Fastest moves: pitch 6.2 counts per ms, mod 5.1. A full pitch swing from rest to a stop takes about 15 to 20 ms.
- Parked mid-travel, the mod wheel is noisier than at its bottom stop: standard deviation 2.21 counts against 1.33. At the stop the wiper sits at the end of the track.
- `tools\wheel-replay.py` replays the samples through a line-for-line port of `smk37_scan_wheel_sample`. Checked against what the firmware really sent in the same capture: correlation 0.994 (pitch) and 0.9997 (mod) at zero lag during the moves, and with the looks on the same samples as the firmware's, exactly the same 14 mod reports at the same times while parked (14.16 to 14.83 s, against 14.15 to 14.81 s in the capture). On the other phase there were 9, so a parked wheel's report rate is chance to within about ±50%, and the tool averages both phases.
- The hold doesn't make steps. While a wheel moves, the report trails it by the hold, in steps as fine as 1/32 count. After it stops, the exact position is reported once.
- Pitch parked at center sends nothing that matters whatever the filter, because the mapping's 11-count dead zone around center absorbs it. The case that matters is a wheel parked away from rest: the mod mid-travel here, or a held pitch bend.

The variants, on all three captures. Delay is how long after the wheel the report passes the same point on fast parts of moves (median, then 90th percentile). Parked is reports per second, averaged over both phases. Runs 1 and 3 are from 1 s in, to skip the filters' start.

| Variant | Pitch delay ms | Mod delay ms | Run 1 parked | Run 3 parked (pitch, mod) | Run 5 mod mid-travel |
| --- | --- | --- | --- | --- | --- |
| 32, hold 1.5 (today) | 19.4, 27.9 | 20.0, 24.2 | 0, 0 | 0.21, 0.32 | 1.10 |
| 24, hold 2.0 | 15.8, 20.6 | 15.8, 17.3 | 0, 0 | 0, 0.14 | 0.38 |
| 16, hold 2.5 | 10.9, 13.3 | 10.9, 12.1 | 0, 0 | 0, 0 | 0.19 |
| 16, hold 2.0 | 10.9, 13.3 | 10.9, 12.1 | 0, 0 | 0.46, 0.07 | 1.86 |
| 12, hold 2.5 | 8.5, 9.7 | 8.5, 9.7 | 0, 0 | 0.18, 0 | 0.95 |
| 8, hold 3.0 | 6.1, 7.3 | 6.1, 7.3 | 0, 0 | 0.46, 0 | 2.19 |
| 1€ 1 Hz, β 0.02, hold 1.5 | 6.1, 10.9 | 4.9, 6.4 | 0, 0 | 0, 0.21 | 0.29 |
| 1€ 2 Hz, β 0.02, hold 1.5 | 6.1, 10.9 | 4.9, 6.4 | 0, 0 | 0, 0.29 | 0.19 |
| 1€ 1 Hz, β 0.05, hold 2.0 | 4.9, 8.5 | 3.6, 4.9 | 0, 0 | 0, 0.18 | 0.57 |

What it means:

- **16 samples with a 2.5-count hold** halves the delay (19 to 11 ms) and was as quiet as today or quieter in every capture. It's two constants. The cost: a moving wheel's report trails it by 2.5 counts instead of 1.5 until it stops.
- **A 1€ filter** (Casiez, Roussel and Vogel, CHI 2012: heavy smoothing while still, light while moving) in front of the hold gets to about 4 to 6 ms, and is also as quiet as today or quieter. It's new code in the ADC interrupt, so it has to be integer-only and RAM-only, and it needs host tests that replay these captures through it.
- Reading each wheel four times per ADC cycle was the other idea. Whether samples taken that close together are as independent as these, 1.2 ms apart, can only be measured on the keyboard. The 1€ filter gets most of the gain without that question.

**M-VAVE's own wheel filter, for comparison.** `gl_prc` in smk37_open's `app/board/scan.c` changes the position only after 32 samples in a row land on the same side of it, and reports whole counts. Replayed the same way (`replay_mvave`): 33 to 37 ms median delay (52 to 55 ms at the 90th percentile), 17 to 24 reports for all of run 5's flicks against 178 to 363, and no reports at rest in any capture. It's quiet because it's slow and coarse.

**What was built, Dec 20 2026.**

1. 16 samples, hold 2.5 counts, settle after 8 still looks: scan image `B9251F41`. Pete sent a screenshot from the 32-sample image first, with the mod wheel parked at about 40%: bunches of 2 to 6 reports 2.4 to 9.8 ms apart, each ending 38.7 to 39.0 ms later with the settle report (16 looks of 2.42 ms), less than one count apart in all, about 0.85 a second. That's the noise getting past the 1.5-count hold, as the replay predicted (1.1 a second).
2. The 1€ filter, in integer math in the ADC interrupt. Position and speed in 1/65536 counts, alpha = c / (c + 16 × 825 / 2π) in 1/16 Hz with one hardware divide, 64-bit multiplies inline (a probe compile showed `r1_r0 = r1 * r0`, no library call). Settings from a sweep of 96 combinations over the three captures: 1 Hz minimum cutoff, β 0.05, 1 Hz speed cutoff, hold 2.5, settle after 16 still looks. `tools\wheel-filter-host.c` builds the same code for the PC, and `wheel-replay.py` runs it as "firmware (C)": it matches the floating-point filter on all three captures (same delays and rest rates, report counts within 1). Scan image `BD8B725C`, not yet on hardware.

| Filter | Pitch delay ms | Mod delay ms | Run 1 parked | Run 3 parked (pitch, mod) | Run 5 mod mid-travel |
| --- | --- | --- | --- | --- | --- |
| M-VAVE open | 32.7, 54.5 | 37.0, 52.1 | 0, 0 | 0, 0 | 0 |
| 32, hold 1.5 (until Dec 20) | 19.4, 27.9 | 20.0, 24.2 | 0, 0 | 0.21, 0.32 | 1.10 |
| 16, hold 2.5 (`B9251F41`) | 10.9, 13.3 | 10.9, 12.1 | 0, 0 | 0, 0 | 0.19 |
| 1€ in firmware (`BD8B725C`) | 4.85, 8.48 | 3.63, 5.21 | 0.09, 0 | 0.11, 0.14 | 0 |

The 1€ filter's few reports at rest are at the pitch wheel's center and the mod wheel's bottom stop, where the mapping's dead zone and clamp turn them into the same MIDI value, so nothing is sent.

## What other SMK-37 firmware does (survey, Dec 20 2026)

A research pass over the community firmware (about 35 projects plus 18 ports, nearly all GPL-3.0 synths and grooveboxes). Ideas only: none of their code is copied here. Nobody has published a noise or delay measurement across units, and nobody sends MIDI 2.0. Their wheel and fader filters are simple: an EMA of 1/4 to 1/8, a dead band or hysteresis of 1 to 2 counts or one 7-bit step, sometimes a median of 3, and 7-bit or 14-bit MIDI 1.0 output. What's worth taking:

- **Wheel calibration (SLOOP Pro, `isod89/sloop-pro`).** Measures rest noise for 300 ms and sets the pitch dead zone to 2 × the noise range + 6, between 8 and 24 counts. Lets the pitch rest drift 1 count every 250 ms inside the dead zone. Pulls learned stops in by 3 counts. Ours uses a fixed 11-count dead zone and the factory record at 0xC2000, so an adaptive dead zone and slow center tracking are the candidates.
- **Reaching the ends (B3 ORGAN, `R-Jeb/setBfree-fm1`, issue 70 and PR 71).** A Pro owner's mod wheel stopped at 3 to 9 and 117 to 123 instead of 0 and 127. The fix clamps 6 counts in from each learned end. Pete saw the same thing (hard to reach the top without slamming it). Our mod margin is 10 counts and pitch full-bend margin 15; check them against the stops in a capture before changing.
- **M-VAVE's current open code** has a guided wheel calibration that also finds swapped or reversed wiring. An older open build treated the mod wheel's power-on position as zero on the Elite (smk37_open issue 5): check the Elite for this.
- **Pads double-trigger.** On one Pro, 12 of 271 pad hits were echoes, and a hard hit on one pad triggered the matching pad on the other multiplexer (`zvenson/dinghy` PR 7). Fixes in other firmware: a peak window of 3 to 8 readings, 4 quiet readings before release, about 40 ms before a retrigger, and ignoring a simultaneous hit under a third of another's strength. Our pad detector hasn't been checked for this. Test it: play each pad hard 20 times and count notes.
- **Factory curves.** `USRTRIM` at 0xC1000 holds 16 five-point pad curves at +0x008, 37 key curves at +0x0A8 and a pedal curve at +0x21A, with `trimdat` at +0x224 (`FartyPants/smk37-calibration-inspector`). Reports differ on whether stock V016 uses the pad curves. Ours doesn't read this record at all: keys, pads and pedal use `smk37_calibration_defaults`, and only the wheels read the factory record at 0xC2000. Loading the unit's own key curves, checked with `smk37_calibration_curves_valid`, is the most direct gain here. **Checked Dec 20, and it isn't:** the flash backups of the Pro and the Elite hold the same generic numbers in every row: each pad (220, 550, 720, 850, 950), each key (5, 640, 800, 920, 980), the pedal (20, 850, 920, 980, 1010). The key and pedal rows match our defaults exactly. The pads differ only in the first number (220 against our 50), and our pad code uses that number only as the ceiling of the idle floor; pad velocity comes from a fixed table (see run 9). There is no per-unit calibration to load.
- **Key timing.** The common community scanner reads each key every 1.6 ms, which makes fast strikes coarse. Check ours.

**Run 6, Dec 20 2026 ~14:00: the 1€ image (`BD8B725C`) on the Pro.** Kept as `captures\pro-scan\run6-1euro-pads-wheels.txt`. A 15 s stream with pads and wheels, then 30.5 s untouched, then one key. Pete: "No pitch/mod wheel noise."

- The stream: 12,380 cycles in 15,000 ms, none lost.
- Nothing from either wheel in the 30.5 s after the stream, until the key.
- The mod wheel reached 100% (`FFFFFFFF`) twice and 0% several times. One quick flick stopped 2 counts short. Pitch reached 0 exactly on the way down and came back to center exactly. Its one up bend peaked at 86%, with the raw reading at most 81 counts above rest, so that one may just not have gone all the way.
- Every wheel message the keyboard sent during the stream (81 pitch, 587 mod) has a report from the PC build of the filter on the same samples within 12 ms, on both look phases. The stream's own timing is only good to about 10 ms, so this shows the keyboard sent nothing the filter wouldn't have, not an exact match. The PC filter made more reports (119 to 135 pitch, 693 to 706 mod) because the mapping drops repeats in the dead zone and at the clamps.
- Pads (group 2, channel 10): 7 hits, and 4 of them came with a second note on another pad within 16 ms: 38 with 47 (twice), 38 with 46, and 39 with 47. In 3 of the 4, the second note was weaker, sent no pressure and ended within 47 ms. That's how the cross-multiplexer echoes in the survey look, but it can't be told from two pads hit together without asking. Next: hit single pads hard, one at a time, and count notes.

**Run 7, Dec 20 2026 ~14:10: pads 38 and 39 hit hard, one at a time.** Kept as `captures\pro-scan\run7-pads-38-39.txt`. 20 hits, alternating, 10 each, about 1.5 s apart: every hit sent one Note On, 3 to 10 pressure messages and one Note Off, and no other pad sent anything. No echoes on this unit for these two pads, so run 6's pairs were most likely two pads struck together. 9 of the 20 hits were at 100% velocity, so the default pad curve tops out early on hard hits; the unit's own factory pad curves may spread them out (they can't: see the factory curves note above and run 9).

The mod wheel, parked at 61.56%, sent two pairs of messages, each a move report and the settle report about 40 ms later. The first was 60 ms after a 100% hit on pad 38 (61.56% to 62.53%). The second was 17 s after the last hit, with nothing touched (62.53% to 63.43%). Each is about 2 counts, about 1% of travel. No raw stream ran, so the cause can't be pinned down: the hit may have jolted the wheel, and two shifts the same way (+4 counts in all) look like creep like run 3's 1.6 counts, but the filter's own wander can do it too. Measured on run 5's parked mod samples, where the raw mean moved only 0.4 counts in 9 s, the filtered position has a standard deviation of 0.39 counts but a range of 3.7 counts; simulated white noise of the same spread gives 2.8 counts over 19 s. Noise makes the filter think the wheel is moving a little, which raises its cutoff. So with a 2.5-count hold, noise alone can send a report now and then (about one every 2 minutes in a 2-minute simulation).

Two fixes were scored, with small helper scripts, on the three captures, a 2-minute noise simulation, and a move starting slowly from rest:

- **Ignore speeds below a floor when setting the cutoff.** A floor of 200 to 300 counts per second silences everything, but a medium mod sweep (full travel in about a second, about 200 counts per second) then runs at the 1 Hz cutoff and trails by about 30 counts. Rejected.
- **A wider hold for the first move after a wheel has settled** ("breakaway"), 2.5 counts while moving. Fast-move delay doesn't change (4.8 ms pitch, 3.6 ms mod median). Time from the start of a move to its first report, at 50, 200 and 1,000 counts per second:

| Breakaway | Reports at rest, all captures | Noise simulation | First report ms |
| --- | --- | --- | --- |
| 2.5 (today) | up to 0.14 a second | 0.5 a minute | 62, 23, 11 |
| 3.0 | up to 0.07 a second | 0.5 a minute | 79, 23, 11 |
| 3.5 | none | 0.5 a minute | 84, 28, 11 |
| 4.0 | none | none | 96, 28, 11 |

The cost of a wider breakaway: a nudge smaller than it (4 counts is about 1.9% of mod travel) never registers.

Pete chose 4.0. The move threshold is now 4 counts until the first move after a settle, then 2.5 until the next settle. `wheel-replay.py` has a matching `breakaway` setting, and the "firmware (C)" build matches it on all four captures: no reports at rest on runs 1, 3 and 5, fast-move delay unchanged (4.85 ms pitch, 3.63 ms mod median), and 8 to 9% fewer reports during run 6's wheel moves. Host tests 87,728 checks. The ISR call tree is still all in RAM. Scan image `95404E15`, flashed on the Pro Dec 20 2026 ~14:23.

**Run 8, Dec 20 2026 ~14:25: the breakaway image (`95404E15`) on the Pro.** Kept as `captures\pro-scan\run8-4count-parked.txt`. Pete moved the mod wheel to about 54%, hit pads 39, 38, 37 and 36 hard, 10 times each, left everything alone for 154 s, then played one key.

- Nothing from either wheel in the 154 s of quiet. Run 7, without the breakaway, sent a report 17 s into its quiet time.
- During the 40 hard hits, the mod wheel sent two move-and-settle pairs. The first was 47 ms after a 100% hit on pad 38 (53.95% to 55.63%). The second was 307 ms after the last pad 37 hit and 99 ms before the first pad 36 hit (55.63% to 57.37%). Each was about 3.7 counts, both went the same way, and the wheel then stayed within 4 counts of 57.37% for the whole quiet time. Each settle report was further along than its move report, so the reading was still shifted 39 ms later. That looks like the wheel itself moving when the keyboard is hit, not noise. Run 7's two shifts also went the same way. A wider breakaway would hide this, but it would also hide small real moves, so it stays at 4.
- Pads: 40 hits, no notes from any other pad, so no echoes on pads 36 to 39. 23 of the 40 were at 100% velocity, and the softest was 83.86%. The velocity table tops out on hard playing (see run 9).
- The one Sustain (CC 64) Off in the capture is the pedal's first reading after start-up, sent once, as in every earlier capture. No pedal is plugged in.

**Run 9, Dec 20 2026 ~14:47: pad 36 from soft to hard, then the Elite's stock firmware.** Kept as `captures\pro-scan\run9-pad-ramp.txt`. Pete: the Pro's pads are "unresponsive to light taps"; the Elite is "even less responsive, and at least by default, reports no velocity at all."

- The Pro sent 5 hits: 16.31%, 25.59%, 91.88%, 97.85%, 88.16%. Their highest pressure readings were 373, 541, 843, 855 and 938 (of 1023).
- How our pad code (the stock algorithm) works: each pad is read once per ADC cycle, 825 times a second. A hit starts only when the reading is above 300 and has risen on 3 samples in a row; anything that stays under 300 is ignored. The velocity is the highest reading during the rise, looked up in a fixed 1,024-entry table taken from the stock firmware, not the 5-point pad curves. The table: 300 gives 9.8%, 400 12.8%, 500 17.4%, 600 24.5%, 700 35.5%, 800 52.5%, 900 78.8%, and 958 or more 100%. Working back, run 9's hits peaked at about 480, 612, 937, 952 and 927 during their rise. The fifth hit's pressure later reached 938, above that: the velocity is fixed when the rise first stops, and that press kept building after it.
- So light taps fail on the firmware's 300 threshold, which is almost a third of the sensor's range, and the 3-rising-samples rule also drops quick taps that peak in 1 or 2 samples. Hard hits fill the top of the table early: across runs 7 and 8, the pressure readings of hard hits peaked at 780 to 949 and never reached 1000, yet 32 of 60 hits came out at 100%. Pressure is an average of 16 readings, so it usually understates the peak the velocity uses; how high the peaks really go, and whether they clip at 1023, needs a raw stream.
- The Elite, on M-VAVE's stock firmware, sent 11 MIDI 1.0 Note On messages, all note 16 on channel 2 with velocity 0, each on both of its ports, and no Note Off. In MIDI 1.0 a Note On with velocity 0 is a Note Off, so a synth would play nothing for those taps.

**Pad measurement (scan image `E23AA3EE`).** Pete chose to measure before changing the pad code. The raw stream now takes two pads as well as the wheels: `F0 7D 4E seconds pad pad F7`, pads 0 to 15 (pad n plays note 36 + n), same controllers as the wheel stream (112 for the first pad, 113 for the second), 825 samples a second each. Pads 0 to 7 are on one multiplexer and 8 to 15 on the other, at the same inputs, so pad 0 (note 36) and pad 8 (note 44) are the pair where other firmware saw echoes. `tools\pad-analyze.py` reports each pad's rest noise and every press: peak, time to 90% of the peak, how much of the rise was above 300, samples at 1020 or more, what the firmware's pad code makes of the samples on the PC (`build\pad-filter-host.exe`) and what the keyboard sent, and how far one pad moves while only the other is hit.

The run: watch the keyboard in MIDI Monitor, send `midi endpoint send-message 0x30057D4E 0x0F000800 --endpoint-id <id>` (15 s of pads 36 and 44, about 8,250 stream messages), leave everything alone for 2 s, tap pad 36 about 10 times from the lightest touch possible up to hard, about half a second apart, press and hold it slowly twice, hit pad 44 hard 3 times, wait for the end report, save.

Then, from the data: a start level and rise rule that catch light taps without false notes or echoes, and a velocity table that spreads the measured range from the lightest tap to the hardest hit.

**Run 10, Dec 20 2026 ~15:20: the raw pad stream (`E23AA3EE`).** Kept as `captures\pro-scan\run10-pad-stream.txt`. 15 s of pads 36 and 44, 12,378 cycles, none lost. Pete couldn't fit the whole sequence into 15 s: 7 taps from light to hard and 2 slow presses on pad 36, then 3 taps on pad 44.

- The PC replay of the stock pad code matched the keyboard exactly (9 notes on pad 36, 2 on pad 44, same velocities), so the stream and the replay can be trusted.
- At rest both pads read 0 to 2 (standard deviation 0.03 and 0.08). While one was hit, the other, its partner on the other multiplexer, rose at most 2. No echoes on this unit.
- A tap is a spike, then often a gap at 0, then the finger resting on the pad. The spike's first reading is already 193 to 965. It peaks 1 to 3 samples later and lasts 4 to 6 samples. The gap is 2 to 16 samples, longest after the lightest taps, and always shorter than the 24 quiet samples that release a pad. The finger then reads about 180 to 980 for the rest of the press (50 to 125 ms in all), set by how hard it presses, not by the tap. When the finger lifts, the reading drops to 0 and stays there: nothing bounces back.
- The stock rule needs 3 rising samples above 300. The hardest taps peak 1 sample after they start, so they never rise 3 times, and the note came from the finger's pressure 10 to 16 samples (12 to 19 ms) later, at the finger's velocity. A 943 tap played at 52.5%, below a 914 tap at 83.5%. Pad 44's 484 tap played nothing.
- The two slow presses rose over 160 and 300 ms to about 980, and played at 10.9% and 16.6%, 36 and 47 ms after they started.
- The hardest tap read 986, and a hard press held at 982. No reading reached 1020.

**New pad detection (scan image `6F7A8598`).** From run 10:

- A hit starts when the reading is more than 40 above the pad's idle floor, which sits at its resting level.
- Its velocity is its highest reading in its first 6 samples (about 6 ms). It plays as soon as the reading falls by more than 1/16 of that peak, or at the 6th sample.
- Release, the retrigger guard and pressure work as before: 24 quiet samples (about 29 ms) release a pad, and for up to 310 ms after a release a new hit must beat a level that starts at 256 and falls by 1 each idle sample. One change: a hit the guard holds back no longer sends a release or restarts the guard, so in a fast, light roll one held-back tap can't hold back the next.
- The velocity table is the stock one up to 800. Above that it's stretched so 100% takes 990, not 958: 914 plays at 76.8%, 943 at 84.8%, 966 at 92.3% and 986 at 98.6%. Below 800 nothing changes. Anything from the start level to about 130 plays at 5.4 to 6.5%.

Replayed on run 10 (`tools\pad-analyze.py`): every tap plays once, from its spike, 2.4 to 4.8 ms after its first reading (stock: 3.6 to 19.4 ms). Pad 44's 484 tap plays at 16.5%. Velocity rises with each tap's peak. The slow presses play at 6.9% and 7.5%, 6 ms after they start (stock: 10.9% and 16.6%, 36 and 47 ms). Host tests 87,768 checks, with run 10's taps in them. The pad code is still all in RAM; `ring_push` still makes its two known calls into flash.

Risks:

- A start level of 40 works because this unit's pads are quiet. A unit with the echoes from the survey would play them: nothing suppresses echoes yet.
- The retrigger guard is unchanged, so a light tap soon after a release still doesn't play: up to 310 ms after it for the lightest taps, less for stronger ones, and never for taps reading 256 or more. Run 10 had no fast taps to check it against.
- The lightest touches and the hardest slams haven't been captured. They decide whether the start level, the flat bottom of the table and 990 for 100% are right.

Next run (scan image `6F7A8598`): two 15 s pad streams (`0x30057D4E 0x0F000800`), saved separately, or raise MIDI Monitor's message limit for one 30 s stream (`0x30057D4E 0x1E000800`). First stream, on pad 36: 5 of the lightest touches possible, then a fast, light roll of about 8 taps. Second stream: 5 taps on pad 36 from medium to as hard as possible, 2 slow presses, then 3 hard hits on pad 44. Then play the pads by feel, with no stream.

**Run 11, Dec 20 2026 ~15:35: the spike image (`6F7A8598`) on the Pro.** Both streams in one capture, kept as `captures\pro-scan\run11-pad-velocity.txt` and split into `run11a-light-roll.txt` and `run11b-medium-hard.txt` (the analysis reads one stream a file). Each ran 15 s with no cycles lost.

- In both streams the keyboard sent exactly the notes and velocities the PC replay makes from the same samples (20 and 17 notes), so the image on the keyboard is the code that was tested.
- Stream 1, pad 36: 22 light taps, about 6 a second, with a double stroke 84 ms apart in the middle. These taps are flicks: 1 to 6 samples long, reading 63 to 610, with no finger resting afterward. 20 played, from 7.5% to 25.4%. The 2 that didn't were held back by the retrigger guard kept from M-VAVE's code: a 179 tap 41 samples after the release before it, and a 63 tap, one sample long, 111 samples after a release.
- Stream 2: 8 taps on pad 36 and 9 on pad 44, all played once, from 9.9% to 97.4%, following each hit's strength. The hardest read 979, 982 and 972 on pad 36 and 971 on pad 44: with run 10's 986, and held presses at 978 to 982, that's where the sensor tops out. So 100% at 990 couldn't be reached.
- Pad 44's 8th press, a soft landing (256, 304), a 1-sample drop to 0, then a firm push to 633, played at 9.9% from the landing. That's by design: the strike sets the velocity, and the push that follows goes out as pressure.
- Across the 51 hits in runs 10 and 11, the longest gap at 0 inside a hit is 16 samples (then 10, 9, 9). The 24-sample release covers that by itself.

**Mask and full velocity (scan image `A336AE06`).**

- The retrigger guard is now a mask: a contact that starts 12 samples (about 15 ms) or less after a release is the end of the hit before it, after a gap at 0 longer than the release. It's held down silently and sends no release, and the mask is used up. With the release, gaps of up to 35 samples are covered, twice the longest seen. A new tap plays if it starts 13 samples or more after a release, however light. Stream 1's fastest tap started 41 samples after one.
- Full velocity takes a reading of 980 instead of 990. The hardest hits now play at 99.9 to 100% (127 in MIDI 1.0), and 943 to 972 still spread from 87.4% to 97.0%.
- Replayed: stream 1 plays all 22 taps (63 at 5.7%, 179 at 7.3%), and stream 2's hardest hits play at 99.9% (979), 100% (982) and 97.0% (971, 972). Run 10 plays as before, with its hard taps higher: 914 at 78.8%, 943 at 87.4%, 966 at 95.0% and 986 at 100%. Host tests 87,773 checks.

Still open: nothing suppresses cross-multiplexer echoes, and none have been seen on this unit.

**Played by feel, Dec 20 2026 ~16:05, image `A336AE06`.** Pete: "It seems to be working about as well as you can within the hardware limitations." The small pads are hard to finger-drum on whatever the firmware does. Pads are done unless another unit shows echoes.

## Pad lights and the load report (scan image `60B97797`, Dec 20 2026)

Pete asked for each pad's LED to light when it's hit, colored by velocity and/or pressure, and how much load that adds.

**The lights** (`src\core\pad_lights.c`, host-tested; driver in `fw\src\display.c`):

- A hit flashes the pad's light in a color for its velocity: blue for the softest, then cyan, green, yellow and orange, up to red for the hardest. The flash is 40% of full brightness for the softest hit and full for the hardest.
- While the pad is held, the light settles in about 60 ms to a glow that follows its pressure: a quarter of full brightness with no pressure, full at a firm squeeze (768 of 1023).
- Once it's let go, the light fades out in about 0.6 s. A hit during the fade starts over in the new hit's color. A tap that's over before the lights look still flashes.
- Full brightness is 128 of 255 in a channel (M-VAVE's own pad colors go up to 48). All 48 channels together are capped at 8 × 128, so up to 8 pads light at full brightness; beyond that every light dims evenly. That keeps the LEDs under about 80 mA. The USB descriptor declares 100 mA for the whole keyboard, and nobody has measured what it really draws.
- The lights work with no host connected.

**How they're driven.** The 16 LEDs are a WS2812-style chain on PC10, which SPI1 drives on its second pin route (`JL_IOMAP->CON1` bit 4), shared with the display, as in M-VAVE's `panel.c`. Each LED bit is one SPI byte: `0xC0` for 0, `0xF0` for 1, at about 175 ns a bit. The DMA sends each 624-byte frame; the processor only fills it.

- Our clocks may not be M-VAVE's, so their divider (8) can't be trusted. At start-up the firmware sends a frame of zero bytes (the line stays low) at divider 8 four times, times it against the crystal on TIMER5, works out SPI1's clock, and uses the SDK's `lsb`, `hsb` or `sys` clock instead if the measurement is within 15% under or 2% over it (gaps between bytes can only make it look slow). Then it picks the divider closest to 175 ns a bit. If no divider gives 150 to 190 ns, the lights stay off. The load report shows all of it.
- Every frame starts with 240 zero bytes, over 280 µs of low line at the fastest bit, so the chain resets before every frame even for newer WS2812B parts. M-VAVE's frames start with 36 (about 50 µs).
- The display task (priority 3) looks at the lights every tick while any light is moving or a pad is held, and sends a frame only when a color changes: at most about 100 frames a second. Before drawing on the panel it waits for the frame going out, then puts SPI1 back on the panel's route.

**The load report** (`src\core\load_report.c`, `fw\src\perf.c`, `tools\load-report.py`):

- Ask with `midi endpoint send-message 0x30027D4C 0x00000000 --endpoint-id <id>`. The reply is a SysEx (`7D 4C 01` and 22 values) on group 1, covering the time since the previous report, or since power-on. Decode a saved capture with `python tools\load-report.py CAPTURE.txt`.
- TIMER5 runs free on the crystal (`CON` `0x4009`, as M-VAVE runs TIMER4; nothing in our image uses TIMER5). The scan, ADC and soft interrupts time themselves from entry to exit, inline, so they still run only RAM code (RAM code is now `0x33B0`, up 128 bytes; the ISR walk is unchanged). The control and display tasks time each wake to their next wait.
- It reports, for each: the share of one core, how often it ran, the average and the longest run. Also the clocks and the lights' SPI setup. Not measured: the USB task and the SDK's own interrupts.

Host tests 88,676 checks.

**Not known until it runs on the Pro:** whether SPI1's measured clock gives a usable bit, whether the LEDs are WS2812B-compatible with green, red, blue order, whether M-VAVE's chain order matches the physical pads, how bright and what color they look, and the load numbers.

Test on the Pro, image `60B97797`:

1. Watch the keyboard in MIDI Monitor and send the load request once.
2. Hit each pad from 36 to 51 in turn: its own light should flash and fade. Then one pad several times from soft to hard: blue through to red.
3. Hold a pad and squeeze: it should get brighter with more pressure.
4. Play hard for about 30 seconds: keys, pads, wheels and encoders. Send the load request again, and save the capture.

## Bring-up steps

1. **Look first.** Plug in the board with its stock firmware. Save a USBView capture of its descriptors, and `midi endpoint list`. This is the reference for what a working unit looks like, and it costs nothing.
2. **Back up the whole flash.** Use M-Flasher (`m-flasher backup`, or the Back up button). With the stock firmware, its DOWNLOAD MODE button, or the SysEx `F0 22 24 35 7D F7` on the first MIDI port, puts the unit in the chip's download mode. In download mode Windows sees an empty disk called "WL82 UBOOT1.00". M-Flasher asks for administrator rights for its own helper, is not signed, and Defender sometimes flags new releases, so Pete decides how to get it (a release, or built from `third_party\m-flasher`). Copy the backup to the repository's `backup\` folder, which git ignores. The backup holds this unit's factory calibration and Bluetooth address, so it is also the way back.
3. **Install m-bootloader once.** `m-flasher bootloader --file smk37-uboot.boot` (from the m-bootloader releases). After this, holding SEQ REC while switching on always gives download mode, so a bad image never needs more than the keys to recover. Test it before going further.
4. **Self-test image.** `m-flasher firmware SMK37_MIDI2_SELFTEST.fwsc`, read the plan, type `yes`, then `m-flasher restart`. Expect:
   - a USB MIDI device named "SMK-37 Pro MIDI 2.0", VID `1209`, PID `0001`;
   - a UMP endpoint with one bidirectional function block called "Keyboard", group 1;
   - descriptors matching `tools\dump-descriptors.ps1` (141 bytes of configuration, alternate setting 1 is USB MIDI 2.0);
   - a repeating note (C4, E4, G4, C5) with a CC 74 sweep, in MIDI 2.0 values when Windows picks the MIDI 2.0 protocol.

   If it does not enumerate: look at USBView for the failing request, hold SEQ REC at power-on, and install the stock backup or the self-test again.

   **Result, Dec 19 2026, on the Pro (first self-test image, `D56D76F5…`):** m-bootloader 2.4-395e6cc booted it. Windows bound `usbmidi2` and Windows MIDI Services showed "SMK-37 Pro MIDI 2.0": VID `1209`, PID `0001`, a serial number made from the flash chip's unique ID (the same as M-Flasher's unit ID), manufacturer "MIDI2 prototype", native UMP, MIDI 2.0 protocol negotiated, one static function block "Keyboard" on group 1, bidirectional, UI hint Sender. The configuration descriptor validated at 141 bytes with alternate settings 0 and 1, and 64-byte bulk endpoints `0x01` and `0x81`. One defect: USBView reported no string descriptor for index 4 (the MIDI Streaming interface name). The SDK library answers string requests 0 to 3 and `0xEE` only and never calls `usb_get_string_desc`, so strings 4 and 5 (the interface and Group Terminal Block names) were never sent. Fixed in `usb_core.c` by serving them from the setup hook, as JieLi's `user_setup.c` does for its audio strings. Capture in `captures\pro-selftest\`.
5. **Scan image.** Same install steps. Check each control and compare with the table below. Note anything that misbehaves.

   **Result, Dec 19 2026, on the Pro (scan image `B67F7A3B…`):** the MIDI Streaming interface name now reads back, and USBView shows no errors. A 134-second capture with `midi endpoint monitor` (`captures\pro-scan\keys-capture.csv`, 1,748 messages) while Pete played a checklist:
   - Keys: all 37 (notes 48 to 84) as MIDI 2.0 Note On with 16-bit velocity. Softest hits were 0x3400 to 0x4C40, hardest 0xFABD and 0xFFFF. Release velocity 0x8000 as designed. The soft end may want a velocity curve later.
   - Pads: all 16 (notes 36 to 51, channel 10) with velocity, then polyphonic pressure that rises to about 0xC2000000 and falls to 0 before the Note Off. The hold-and-squeeze step isn't in the capture.
   - Faders: CC 20 to 23, full 0 to 0xFFFFFFFF. They update about every 50 ms (M-VAVE's 8-sample average), so a fast move sends 10 to 30 values.
   - Encoders: CC 24 to 31, steps of 0x02000000 from the middle. Buttons: all 18 (CC 102 to 119) on and off.
   - Pitch wheel: reached only 0x3AEC0000 to 0xC513FFFF and repeated 0x80000000 at rest. The firmware assumed 200 counts each side of rest, and the wheel travels about 113.
   - Mod wheel: reached only 0x2E000000 and sent dozens of repeated zeros. The firmware takes the first reading as the bottom, and the wheel was near the top at power-on.
   - Pedal: no pedal was plugged in, but CC 64 sent 27 values from 0x08400000 to 0x10800000, only while the pads or mod wheel moved: the empty jack picks up the other analog inputs.

   Fixes in the next build: the stock firmware's factory wheel calibration is read from `0xC2000` (the sector M-VAVE's open firmware reads the same way, and that no image built here writes). On the Pro: pitch center 507, full bend 107 counts each side, mod wheel bottom 645 and top 413, in 10-bit counts. The mod wheel no longer depends on its power-on position. Wheels send nothing when the value doesn't change, and pedal readings under 128 of 1023 count as no pedal.

   Also seen on Dec 19: only the pads send polyphonic pressure. The keybed has two contacts per key and no pressure sensor, so key aftertouch isn't possible on this hardware. MIDI Monitor showed the Function Block Info Notification (`F0118023`) as "Function block 128": the firmware is right (block 0, with the active bit set), and the monitor printed the whole byte.

   **Checklist result, Dec 19 2026, about 21:50 (fourth rebuild, scan `4F6F8CC2…`, MIDI Monitor screenshots):**
   - Pad hold-and-squeeze (note 51): velocity 0x2080, then 66 pressure values from 38.67% up to 95.99% and back to 0, then the Note Off. Updates every 19 ms or more.
   - Pedal (jack empty): no CC 64 at all in about 35 seconds of wheel and pad movement. Fixed.
   - Mod wheel: two sweeps reached 0, but the top was 98.63% (`FC7E3F1F`, about raw 419) and 98.14%, never full scale. After being let go at the bottom it sent 0.88% 0.8 seconds later and 0.39% 4.8 seconds later (raw about 640 to 641). The calibration says 645 to 413 (232 counts) and the margin was 3 counts, so the wheel's real stops sit just inside it. Values arrive every 38.6 ms or more (each is a 32-sample average). Fixed in the fifth rebuild by a margin of 10 counts at each end: 419 now reads as full scale and 640 as zero, with 212 steps between.
   - Pitch wheel: not in this capture, so the calibrated range is still unverified.

   **Result, Dec 19 2026, about 22:00 (fifth rebuild, scan `A16E5E08…`, MIDI Monitor CSV):** the reset report after boot said power on, 1 second up, 1 USB start, 0 stops.
   - Mod wheel: two sweeps, 0 to exactly 100% (`FFFFFFFF`) and back to exactly 0. No stray values at rest. Fixed.
   - Pitch wheel: the first push each way reached exactly `FFFFFFFF` and `00000000`. The second push each way stopped at 99.08% and 1.71% (about 2 and 3 counts short of the calibrated reach), and those readings held, so the wheel really stopped there. Every return to rest sent exactly `80000000` once, with no repeats.
   - Pedal (jack empty): one CC 64 of 0 at the first pedal reading, as designed, then nothing.
   - Both wheels update every 38.6 ms or more and have only about 96 (pitch, each way) and 212 (mod) distinct steps: the 10-bit ADC, a short mechanical travel, and a 32-sample average shifted back to 10 bits. More steps (keep the average's extra bits) and faster updates (a running average) are the next tuning job.
   - The Product Instance Id is the fixed string `SMK37-PROTOTYPE`, so two units would report the same one. It should come from the flash chip's unique ID, like the USB serial number.
6. **Raw wheel image.** Move each wheel to its rest and to both ends and write down controllers 110 and 111. The mapping assumes a reach of about 200 counts each side and a rest learned at power-on, and those numbers are guesses until this is done.

## Default mapping (scan image)

Three function blocks, each on its own group, with a Group Terminal Block to match. Groups are numbered from 1 here, as MIDI Settings and MIDI Monitor show them.

| Control | Block (group) | Sends |
| --- | --- | --- |
| 37 keys | Keyboard (1) | Notes 48 to 84 at octave 0, channel 1. Velocity is 10-bit from the two contacts, scaled to 16 bits in MIDI 2.0. Release velocity is fixed at mid-scale. |
| Wheel 0 | Keyboard (1) | Pitch bend, channel 1, from readings in 1/32 counts, up to every 2.4 ms while moving, then the exact resting position once. |
| Wheel 1 | Keyboard (1) | Modulation (CC 1), channel 1, 16-bit, from readings in 1/32 counts, up to every 2.4 ms while moving, then the exact resting position once. |
| Pedal | Keyboard (1) | CC 64, channel 1, 10-bit. It's in the keyboard's block because sustain only holds notes on its own group and channel. |
| 16 pads | Pads (2) | Notes 36 to 51, channel 10, with polyphonic pressure while down. |
| 4 faders | Controllers (3) | CC 20 to 23, channel 1, 10-bit. |
| 8 encoders | Controllers (3) | CC 24 to 31, channel 1, 32-bit, 128 steps end to end. |
| 16 buttons | Controllers (3) | CC 102 to 119 less 106 and 107, channel 1, off or on. |
| Buttons 4 and 5 | none | Octave down and up, from −4 to +3, which keeps every key a MIDI note. Both together go back to 0. They send nothing. A key held across a change ends on the note it started. |

The Keyboard block is bidirectional, so MIDI Capability Inquiry replies can reach it later. Pads and Controllers only send. On USB MIDI 1.0 (alternate setting 0, one cable), and on BLE MIDI 1.0, all three groups arrive together. Nothing collides: the pads keep channel 10, and the controls' CC numbers aren't ones the keyboard sends.

**Playing the in-box General MIDI Synth (Pete's Patchbay setup, Dec 20 2026).** The synth listens on group 1 only, so in Windows MIDI Patchbay:

- SMK-37 Pro MIDI 2.0 "1 - Keyboard" out to General MIDI Synth "1 - General MIDI Synth" in (1 to 1): keys, wheels and pedal on channel 1.
- SMK-37 Pro MIDI 2.0 "2 - Pads" out to General MIDI Synth "1 - General MIDI Synth" in (2 to 1): the pads stay on channel 10, which General MIDI plays as drums. Notes 36 to 51 are the kit from Bass Drum 1 to Ride Cymbal 1.
- General MIDI Synth "All groups" out to SMK-37 Pro MIDI 2.0 "Any group" in: the MIDI-CI replies for the program browser.

The Controllers block (group 3) isn't routed, so the faders, encoders and buttons don't reach the synth.

The display shows "MIDI 2.0" in white, centered, and "OCTAVE 0" (or `+n`, `-n`) in cyan under it, redrawn when the octave changes. From the Dec 20 2026 evening builds, the line above "MIDI 2.0" shows how the keyboard is connected: "USB" in purple while a USB host has its MIDI interface selected, or "BLUETOOTH" in light blue (BLE image) while a Bluetooth central is subscribed and has found the endpoint. It's the same choice the MIDI messages follow, so USB wins when both are there. The line clears when the host or central goes away. The font has capitals only.

## Bluetooth LE MIDI (after USB works)

The BLE image is the scan image plus a GATT server with a MIDI service that has two characteristics, one for UMP and one for MIDI 1.0. The firmware lets a central use only one of them at a time. Like all the Bluetooth LE MIDI 2.0 work here, it's based on a draft of the specification that will change. It is `tools\build-fw.ps1 -Ble` and `tools\package-fw.ps1 -Ble`. It builds and links (text 327 KB of the 448 KB code space at the eighth rebuild, about 460 KB of heap left). Nothing has run on hardware. Raise these with Pete first, because they affect the unit's own data:

1. **The radio's trim values.** The Bluetooth libraries read crystal trim and amplifier values from the VM (the flash area after the image). If the VM has none, the SDK writes the defaults in `fw\src\board.c` (JieLi's demo values). **Settled Dec 20 2026:** M-VAVE's own Pro and Elite firmware uses the same values. Their open SDK's `libfm1_engine.a` (`engine_startup.S.o`) has `wifi_calibration_param` = `0b 0b`, then `01 07 04 07 0b 01 07`, then 20 zeros, and its `wifi_get_xosc` and `wifi_get_pa_trim_data` read VM items 106 and 107 and write those defaults when they're missing, as the SDK's do. The M-Flasher backup in step 2 is still the way back.
2. **The VM moves.** The VM starts right after the image, so a bigger image moves it: 253,952 bytes of image leaves 249,856 bytes of VM for the scan image, and 368,640 bytes of image leaves 135,168 for the BLE image (eighth rebuild). Our packages (M-VAVE's open layout) put the Bluetooth info block (BTIF) at `0x7B000`, where the stock 016 layout has it at `0xC0000`. So the BLE image starts with an empty BTIF, and the stock block stays untouched at `0xC0000`. The factory key and address sector at `0xFF000` is outside every package. Check what M-Flasher and m-bootloader do with the VM on a firmware install before the first flash.
3. **Pairing.** The keyboard does not ask to pair (`TCFG_BLE_SECURITY_EN 0`) but accepts Just Works. Windows may want the device paired first. Not verified.
4. **Local name.** The GAP name and the scan response use the USB product name: "SMK-37 Pro MIDI 2.0", or "SMK-37 Elite MIDI 2.0" in an `-Elite` build. The stack may also read a name from its own settings. Check what a scanner shows.

Test order, each with Pete's OK:

1. Flash the BLE image and power the unit from a battery or a wall supply, with no USB host attached.
2. Scan with a phone or `nRF Connect`: expect the MIDI Service UUID in the advertisement and the name in the scan response.
3. Connect, read the GATT table: expect handles 1 to 10 as in `src\core\ble_gatt.c`. Subscribe to the UMP characteristic, then to the MIDI 1.0 characteristic: expect the second to fail with ATT error 0x80.
4. Subscribe to the UMP characteristic and write an Endpoint Discovery (four words `F0000101 0000001F 0 0`, UMP 1.1, ask for everything): expect Endpoint Info, Device Identity, Endpoint Name, Product Instance Id and a Stream Configuration Notification back as notifications.
5. Write a Stream Configuration Request for MIDI 2.0, then play keys. Expect 10-bit velocity in 16 bits.
6. Windows: pair, then `midi enumerate endpoints` and `midi endpoint monitor`. Windows MIDI Services' Bluetooth transport knows both the MIDI 1.0 and the UMP characteristic.
7. Look at the connection interval the central accepts. The firmware asks for exactly 7.5 ms, then 7.5 to 15 ms, then 15 ms.
8. Look at the timestamps (third Elite build on). Windows should say the device sends JR Timestamps rather than "Estimated", and in a capture, messages shouldn't line up on the connection interval's grid. If it says the device never agreed to send JR, the host didn't ask for it.

## The two units (Dec 19 2026)

Pete has an SMK-37 Elite (plugged in, stock firmware) and an SMK-37 Pro. M-VAVE's open SDK builds them as separate models with the same scanner code: the differences are front-panel button labels in the screen and wheel-calibration text, and the update family number (Pro 8, Elite 9). The bootloader author says the two boards are the same but that Elite hardware is not verified. Nothing here has been run on the Pro yet.

Stock Elite, from `captures\elite-stock\usbview-elite-only.txt`: VID `4353`, PID `B74B`, bcdDevice 0100, bcdUSB 2.00, Full Speed, bus powered 100 mA, 357-byte configuration, five interfaces (audio control, two stereo 24-bit 44.1 kHz USB audio streams, a MIDI audio-control interface, and one MIDI Streaming interface with 64-byte bulk IN and OUT). Windows binds it with the in-box USB audio driver, and Windows MIDI Services lists it as "SMK-37 Elite" on the legacy KSA transport. Our images use 64-byte bulk too, so the speed matches. They have no audio interface.

Stock Pro, from `captures\pro-stock\usbview-smk-37-pro.txt`: the same 357-byte descriptor as the Elite, field for field, except PID `B64B` (Elite `B74B`), the names ("SMK-37 Pro", "SMK-37 Pro Audio", "SMK-37 Pro Midi") and the serial number. Windows MIDI Services lists it as "SMK-37 Pro" on KSA.

To build for the Elite, use `tools\build-fw.ps1 -Elite` and `tools\package-fw.ps1 -Elite` (with `-Ble` for the BLE image). `-Elite` names the device "SMK-37 Elite MIDI 2.0" (USB, UMP Endpoint and BLE names) and packages it as `SMK-37 Elite_8999001`; nothing else changes, and the Pro image built after the change is byte-identical (`60B97797`). By hand, `-Product 'SMK-37 Elite_8999001'` sets just the package name (the packer accepts `SMK-37 (Pro|Elite)_8dddddd`). A package named Pro on an Elite unit makes it report itself as a Pro afterward. The backup restores it.

Elite backup, Dec 19 2026, M-Flasher 0.12.1 (loader 1.3). It matched the hash M-Flasher saved with it. It reports firmware SMK-37 Elite 016 (stock), firmware check OK, stock M-VAVE bootloader, chip key `0x980F`. The flash chip is `0x856014` (Puya P25Q80H), which M-Flasher has only seen in the FM-1, so it marks the model "probably" SMK-37 and writes nothing until a model is chosen. The SMK-37 factory calibration marker `trimdat` is at `0xC1224`, so the unit is an SMK-37. The `backup\` folder is git-ignored: it holds this unit's calibration and address.

Pro backup, Dec 19 2026, M-Flasher 0.12.1. It also matched its saved hash. Firmware SMK-37 Pro 016 (stock), check OK, stock bootloader, chip key `0x980F`, the same `0x856014` flash chip, model "probably", `trimdat` at `0xC1224`. The two units' IDs are nearly consecutive, so the two are from one batch.

Comparing the two backups: the boot area (`0x0000`–`0x3FFF`), the calibration sector `0xC1000` and the `0xFF000` sector are byte-identical, and `0xFF000` is blank on both. So the calibration is not per unit, and neither unit has a factory key or address there to lose. The firmware differs throughout (Pro ends at `0x9D419`, Elite at `0x9D0AC`), BTIF at `0xC0000` differs in 7 bytes, and the VM sectors from `0xC2000` differ in a few bytes each.

m-bootloader on this chip: M-Flasher counts `0x856014` as a chip m-bootloader runs on (it is the FM-1's chip, where it is tested), so it offers m-bootloader once the model is chosen. Nobody has reported m-bootloader on an SMK-37 with this chip. If it doesn't start, the way back is ROM download mode, which a damaged unit often enters by itself, or M-Flasher's Raspberry Pi Pico USB_KEY dongle.

## What really differs between the Pro and the Elite (Dec 20 2026)

Product pages and reviews disagree with each other and with these two units. What the units and M-VAVE's own source show:

- **M-VAVE's open firmware is one program for both.** Its README (`third_party\smk37_open\README.md:9`) covers "SMK-37 Pro and SMK-37 Elite, with 37 keys, 16 pads, eight encoders and four faders", and both have Bluetooth MIDI (`README.md:53`). Every `SMK37_MODEL_ELITE` block in its source only changes text on the screen, because the Elite's buttons are labeled differently: `app\screen.c:1416-1420` and `1674-1678`, `app\board\wheel.inc:69-95`. On the Elite, SHIFT is KNOB BANK, MIX is GLOBE, SAVE is the right arrow and HOME is the left arrow (`README.md:33`). The packages differ in the product name, and M-VAVE's update page says the two models' firmware must not be mixed (`sdk\Update.html.in:400`).
- **The USB descriptors** are the same field for field, apart from the PID, the names and the serial (above).
- **The flash** is the same chip, with byte-identical boot areas and generic calibration curves.
- **The wheels are wired the same way.** Run through the firmware's own parser (`smk37_wheel_calibration_from_stock`) with a small helper program, the factory wheel calibration of both units says: not swapped, pitch counts rise, mod counts fall. The Pro: pitch center 507, reach 102, mod 645 to 413. The Elite: pitch center 512, reach 111, mod 618 to 374. Both are accepted, so our firmware uses each unit's own numbers.
- **Stock behavior** differs: the Elite's stock firmware sent its pad hits with velocity 0 (run 9).

## The Elite BLE image (Dec 20 2026)

Pete asked for a BLE image for the Elite, next to the Pro's scan image. `fw\build-scan\generated\SMK37_MIDI2_SCAN_BLE_ELITE.fwsc`, image `7E746263`, 401,972 bytes. Built with `tools\build-fw.ps1 -Ble -Elite` and `tools\package-fw.ps1 -Ble -Elite`.

- It's today's scan image (pad lights, load report, the wheel filters, pad detection and the program browser) plus BLE MIDI. USB works as before and wins whenever a USB host has the interface open, so test Bluetooth with the keyboard on a charger or power bank, not the PC. The program browser, the load report and the noise stream still need USB.
- Checked: names in the ELF ("SMK-37 Elite MIDI 2.0" twice, the Pro name not at all); the package's hidden product name decodes as `SMK-37 Elite_8999001` (M-VAVE's open SDK, `sdk\Package.cs:128-134`: one character every 47 bytes, plus its index and 1); the ISR walk matches the scan image (RAM code `0x3A34`, the same 9 functions and the one known flash call); only our own code loads TIMER5's address, in both images (checked with a helper script; the SDK uses TIMER1); text 345,024 bytes; image 380,928 of 453,921 bytes; VM 122,880 bytes; heap 426,796 bytes (the scan image has 438,252).
- The previous BLE package (`66261ABA`, eighth rebuild) predates all of today's work.
- **First run, Dec 20 2026 about 7 PM** (image `7E746263`, after m-bootloader 2.4 was installed on the Elite): it booted, advertised and connected to Windows over Bluetooth LE MIDI 2.0 as "SMK-37 Elite MIDI 2.0", interval 15.00 ms, 885 messages in and 4 out. Keys, and pads with poly pressure, arrived as MIDI 2.0, on a 15 ms grid. Pad 1 was lit green at boot; Pete said it isn't important. Still not known: whether the 256-word event queue (`ble_midi_server.c:36`, it drops whole messages when full) keeps up with fast wheel moves.
- **Timestamps show "Estimated" because the firmware has no JR.** Its Endpoint Info says it can't send or receive JR (`fw\src\midi2_identity.c:35-36`), so Windows doesn't ask it for JR. The firmware would refuse it anyway (`ump_endpoint.c:208-209`), and nothing sends JR Clock or JR Timestamp. For a device that never agreed to send JR, Windows shows the time each message arrived. The Windows MIDI Services build used for testing does ask for JR once the device says it can send it: with the third build (below), which added JR to the firmware, Windows shows timestamps "From the device".
- **15 ms is Windows' fastest preset.** In the Windows Bluetooth API, `BluetoothLEPreferredConnectionParameters.ThroughputOptimized` is min 12 and max 12, exactly 15 ms; Balanced is 30 to 60 ms and PowerOptimized 90 to 180 ms. Windows MIDI Services' Bluetooth transport asks for ThroughputOptimized. Offered 7.5 to 15 ms, Windows accepted and stayed at 15.
- **Second build, Dec 20 2026 7:14 PM** (`A14433BD`, 401,972 bytes): asks for exactly 7.5 ms first, then the old two (`g_conn_params`). Nothing else changed: ram0_data 14,900 with the same ISR walk, text 345,056, image 380,928, VM 122,880, and TIMER5 still only ours. The USB scan image doesn't build this file.
- **Third build, Dec 20 2026 about 8 PM** (`AA85463F`, 401,972 bytes): JR Timestamps and JR Clocks over Bluetooth, and the connection shown above "MIDI 2.0". **Ran Dec 20 2026 8:12 PM on the Elite:** Windows shows timestamps "From the device", interval 15.00 ms, 14 messages in and 4 out, 372 packets in and 4 out. At most 14 of those packets carried a counted message, so the rest are JR Clocks sent on their own, about 12 a second after the burst. Windows stayed at 15 ms, so asking for exactly 7.5 ms didn't change anything; whether Windows turned it down or never saw it isn't known. The connection label works: "BLUETOOTH" shows in light blue and "USB" in purple above "MIDI 2.0" (Pete, 8:17 and 8:21 PM; both look white in photos).
  - Its Endpoint Info now says it can send JR Timestamps (`midi2_ble_endpoint_config`; USB still says no, and it still can't receive them). Once the central asks for them in a Stream Configuration Request, every message, stream replies included, goes after a JR Timestamp of when the keyboard made it (`mu_ble_ump_queue_timed`), and every notification starts with one, because Windows doesn't carry a timestamp over from one notification to the next. Messages made at the same moment share one.
  - JR Clocks go out on a schedule of their own (`src\core\ble_jr.c`): when JR starts and whenever the interval changes, a burst of 12 clocks one interval and a twelfth apart, so they land at 12 different points in the interval, then one every whole number of intervals plus 0.618 of one, at least 75 ms (79.6 ms at 7.5 ms, 84.3 ms at 15 ms). A clock goes first in its notification and is stamped just before the notification goes to the stack, so no timestamp is ever later than a clock after it. The interval comes from the connection events, including updates.
  - The SDK's microsecond timer (`sys_usec_timer_add`, `system/timer.h`) wakes the sender when a clock is due, so clocks don't land on the 10 ms tick. If something else ever holds that timer, the clocks fall back to the tick.
  - JR time counts from TIMER5, the load meter's timer, with no drift from rounding. The event queue is now 384 words and the reply queue 160, because each message takes one more word.
  - Host tests: 108,007 checks, 0 failures, also under UBSan.
  - Checked: no warnings from our files; ram0_data 14,932 with the same ISR walk; text 347,520; image 380,928; VM 122,880. The helper script that finds timer references missed register addresses that objdump prints in hex, so the earlier "the SDK uses TIMER1" was incomplete. Fixed, it shows the SDK's low-power code on TIMER0 and its microsecond timer service on TIMER4 (`timer4_set`, `timer4_unset`, `timer4_isr`). Nothing called that service before this build; now only the sender does. TIMER5 is still only ours.

## What is not known yet

Some items here were answered in the sections above; the list wasn't kept fully up to date.

- Whether the stock boot checks accept an image built on the AC79 SDK. M-Flasher checks the package against the unit before it writes, which is the first test.
- Whether Windows enumerates the descriptors cleanly: `bcdUSB` is 2.00 here, as in every AC79 demo, while m-bootloader's own USB device reports 1.10. The stock firmware's value is unknown until step 1.
- Whether `usb_g_bulk_write` blocks and ends transfers the way `midi2_usb.c` assumes.
- The real scan rate and the interrupt load. The load report measures both from scan image `60B97797` on; no numbers yet. The ISRs run from RAM, and M-VAVE's priorities (5, 5 and 4) are reused. One exception, there since the first scan image: `ring_push` calls `__sync_synchronize` and the semaphore post, which are in flash. It's harmless unless something writes the flash while the keyboard is scanning.
- The pad pressure rise detector is my own version of a function M-VAVE keeps closed. It may need tuning.
- Wheel ranges, key calibration (defaults are used, the factory values are not read), and which button is which. The octave buttons are taken to be ids 4 and 5, from M-VAVE's button map.
- The button LEDs are not driven. USB1's pins run their LED matrix, so only USB0 is used. The pads' RGB lights are driven from scan image `60B97797` on, but haven't been seen working yet. The display is driven from the eighth rebuild on.
- BLE: works with Windows on the Elite (first run above), and JR works from the third build: Windows shows timestamps from the device. Windows stayed at 15 ms when the device asked for exactly 7.5 ms. M-VAVE's firmware uses the same radio trim values. Still unknown: whether ATT error 0x80 from the write callback reaches the central, whether the send buffer wakes the sender when it frees up (the sender also polls once per tick), whether connection update events reach the firmware's handler (the JR Clock burst after an interval change depends on it), and whether the 384-word event queue keeps up with fast wheel moves.
