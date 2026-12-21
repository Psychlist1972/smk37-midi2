#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Reads the keyboard's load reports (src/core/load_report.h) from a MIDI Monitor capture and says how busy it was.

To get a report, watch the keyboard in MIDI Monitor and send:
  midi endpoint send-message 0x30027D4C 0x00000000 --endpoint-id <id>
Each report covers the time since the one before it, or since power-on for the first. Ask once, play for a while,
ask again, and save the capture ("Save to file"). The second report then covers exactly what was played.

Usage:
  python tools\\load-report.py CAPTURE.txt
  python tools\\load-report.py --self-test

For each report it prints the share of one processor core taken by each of the scan's interrupts, by the control
task (which turns the scan's events into MIDI) and by the display task (which also drives the pads' lights), with
how often each ran and its longest run. It also prints the clocks, and how the pads' lights were set up.
"""

import argparse
import sys

TAG = (0x7D, 0x4C)
FIELDS = ("window_ms", "scan_us", "scan_peak_ns", "scan_count", "adc_us", "adc_peak_ns", "adc_count",
          "soft_us", "soft_peak_ns", "soft_count", "nested_us", "control_us", "control_peak_ns",
          "display_us", "display_peak_ns", "light_frames", "sys_khz", "timer_khz", "spi_measured_khz", "spi_khz",
          "light_baud", "light_bit_ns", "ble_notifications", "ble_clocks", "ble_stamped", "ble_wait_us",
          "ble_wait_peak_us", "ble_blocked", "ble_backlog_peak", "ble_interval_us", "ble_held", "ble_payload", "ble_tx_level",
          "ble_tx_configured")
# Firmware from before the Bluetooth fields sends only the first 22. The fields it leaves out read as 0.
SHORTEST_REPORT_BYTES = 3 + 5 * 22


# ---- reading the capture ------------------------------------------------------------------------------------------

def read_rows(lines):
    """Yields (seconds, [words]) for each message row of a MIDI Monitor capture."""
    time_col = data_col = None
    for line in lines:
        cells = line.rstrip("\r\n").split("\t")
        if time_col is None:
            if "Message data" in cells and "Message Time" in cells:
                time_col = cells.index("Message Time")
                data_col = cells.index("Message data")
            continue
        if len(cells) <= max(time_col, data_col):
            continue
        try:
            seconds = float(cells[time_col].split()[0])
            words = [int(w, 16) for w in cells[data_col].split()]
        except (ValueError, IndexError):
            continue
        if words:
            yield seconds, words


def sysex_bytes(w0, w1):
    count = (w0 >> 16) & 0xF
    data = [(w0 >> 8) & 0xFF, w0 & 0xFF, (w1 >> 24) & 0xFF, (w1 >> 16) & 0xFF, (w1 >> 8) & 0xFF, w1 & 0xFF]
    return data[:min(count, 6)]


def decode(rows):
    """Returns [(seconds, {field: value})] for each load report in the rows, in order."""
    reports = []
    sysex = {}              # group -> bytes so far
    for seconds, words in rows:
        w0 = words[0]
        if w0 >> 28 != 0x3 or len(words) < 2:
            continue
        group = (w0 >> 24) & 0xF
        status = (w0 >> 20) & 0xF
        data = sysex_bytes(w0, words[1])
        if status in (0, 1):
            sysex[group] = list(data)
        elif group in sysex:
            sysex[group].extend(data)
        if status not in (0, 3) or group not in sysex:
            continue
        message = sysex.pop(group)
        if tuple(message[:2]) != TAG or len(message) < SHORTEST_REPORT_BYTES or message[2] != 0x01:
            continue
        values = {}
        for i, name in enumerate(FIELDS):
            b = message[3 + 5 * i:8 + 5 * i]
            values[name] = (b[0] << 28) | (b[1] << 21) | (b[2] << 14) | (b[3] << 7) | b[4] if len(b) == 5 else 0
        reports.append((seconds, values))
    return reports


# ---- the summary --------------------------------------------------------------------------------------------------

def describe(reports):
    if not reports:
        return ("No load reports found. Watch the keyboard in MIDI Monitor, send\n"
                "  midi endpoint send-message 0x30027D4C 0x00000000 --endpoint-id <id>\n"
                "and save the capture after the reply comes in.")
    out = []
    for n, (seconds, v) in enumerate(reports, 1):
        window_ms = v["window_ms"]
        since = "since power-on" if n == 1 else f"since report {n - 1}"
        out.append(f"Report {n}, at {seconds:.3f} s in the capture: {window_ms:,} ms {since}")
        if n > 1:
            host_ms = (seconds - reports[n - 2][0]) * 1000.0
            line = f"  The host saw {host_ms:,.0f} ms between the two replies."
            if window_ms >= 1000 and abs(host_ms - window_ms) > 0.02 * window_ms + 50:
                line += " That's more than 2% off, so the timer's clock may not be the one the keyboard reports."
            out.append(line)
        out.append(f"  Clocks: processor {v['sys_khz'] / 1000:g} MHz, timer {v['timer_khz'] / 1000:g} MHz")

        if v["light_bit_ns"]:
            out.append(f"  Pad lights: on. SPI bit {v['light_bit_ns']} ns: divider {v['light_baud'] + 1} of "
                       f"{v['spi_khz'] / 1000:.3f} MHz (measured {v['spi_measured_khz'] / 1000:.3f} MHz).")
        elif v["spi_measured_khz"]:
            out.append(f"  Pad lights: off. The SPI port measured {v['spi_measured_khz'] / 1000:.3f} MHz "
                       f"({v['spi_khz'] / 1000:.3f} MHz used), and no divider gives a bit of 150 to 190 ns.")
        else:
            out.append("  Pad lights: off. The SPI port's clock couldn't be measured.")

        if not v["timer_khz"] or not window_ms:
            out.append("  The keyboard couldn't have its timer, so it has no times to report.")
            out.append("")
            continue
        window_us = window_ms * 1000.0
        seconds_in = window_ms / 1000.0

        def share(us):
            return 100.0 * us / window_us

        def run(name, us, count, peak_ns, note=""):
            each = us / count if count else 0.0
            out.append(f"    {name:<8} {share(us):5.1f}%  {count / seconds_in:9,.0f} a second  {each:6.2f} us each, "
                       f"longest {peak_ns / 1000:.2f} us{note}")

        out.append("  Interrupts, on core 0, from entry to exit:")
        run("scan", v["scan_us"], v["scan_count"], v["scan_peak_ns"])
        run("ADC", v["adc_us"], v["adc_count"], v["adc_peak_ns"])
        soft_net = max(0, v["soft_us"] - v["nested_us"])
        run("pass", v["soft_us"], v["soft_count"], v["soft_peak_ns"],
            f" (of which {share(v['nested_us']):.1f}% was the two above)")
        total = v["scan_us"] + v["adc_us"] + soft_net
        out.append(f"    all three take {share(total):.1f}% of core 0.")

        out.append("  Tasks, on either core, from each wake to the next wait (interrupts that ran meanwhile included):")
        out.append(f"    control  {share(v['control_us']):5.1f}%  longest {v['control_peak_ns'] / 1000:,.1f} us")
        frames = v["light_frames"]
        out.append(f"    display  {share(v['display_us']):5.1f}%  longest {v['display_peak_ns'] / 1000:,.1f} us, "
                   f"{frames:,} light frames ({frames / seconds_in:,.1f} a second)")
        out.append("  Not measured: the USB task and the SDK's own interrupts.")
        sent = v["ble_notifications"]
        if sent:
            stamped = v["ble_stamped"]
            each = v["ble_wait_us"] / stamped if stamped else 0.0
            out.append(f"  Bluetooth: {sent:,} notifications ({sent / seconds_in:,.1f} a second), "
                       f"{v['ble_clocks']:,} with a JR Clock, {stamped:,} with timestamped messages.")
            out.append(f"    From a message's JR Timestamp to the hand-over to the stack: {each / 1000:.2f} ms on "
                       f"average, longest {v['ble_wait_peak_us'] / 1000:.2f} ms.")
            out.append(f"    The stack turned a notification away as full or busy {v['ble_blocked']:,} times. "
                       f"Most bytes already waiting in it: {v['ble_backlog_peak']:,}.")
            out.append(f"    Held back while the stack's buffer drained, so messages could go out together: "
                       f"{v['ble_held']:,} notifications.")
        if v["ble_interval_us"]:
            payload = f", up to {v['ble_payload']:,} bytes a notification" if v["ble_payload"] else ""
            out.append(f"  Bluetooth connection interval now: {v['ble_interval_us'] / 1000:g} ms{payload}.")
        if v["ble_tx_level"]:
            configured = v["ble_tx_configured"]
            source = ("none is configured, so it's the SDK's default" if configured == 0xFFFFFFFF
                      else f"the keyboard's configuration gives {configured}")
            out.append(f"  Bluetooth transmit power: level {v['ble_tx_level']} of 11 ({source}).")
        out.append("")
    return "\n".join(out).rstrip()


# ---- self-test ----------------------------------------------------------------------------------------------------

def capture_lines(reports, group=0, noise_group=1, fields=FIELDS):
    """Builds a MIDI Monitor capture with a load report for each (seconds, {field: value}), with a SysEx on another
    group interleaved with each report's packets, and a note in between."""
    lines = ["Number\tMessage Time\tSince last\tFrom\tChannel\tMessage data\tMessage type\tDetails\t"]
    number = 0

    def row(seconds, words):
        nonlocal number
        number += 1
        data = " ".join(f"{w:08X}" for w in words)
        lines.append(f"{number}\t{seconds:.3f} s\t0 µs\tSMK-37 Pro MIDI 2.0, group 1 · Keyboard\t-\t{data}\tx\tx\t")

    def packets(data, on_group):
        chunks = [data[i:i + 6] for i in range(0, len(data), 6)]
        result = []
        for k, chunk in enumerate(chunks):
            status = 0 if len(chunks) == 1 else 1 if k == 0 else 3 if k == len(chunks) - 1 else 2
            b = list(chunk) + [0] * (6 - len(chunk))
            w0 = 0x30000000 | (on_group << 24) | (status << 20) | (len(chunk) << 16) | (b[0] << 8) | b[1]
            w1 = (b[2] << 24) | (b[3] << 16) | (b[4] << 8) | b[5]
            result.append([w0, w1])
        return result

    for seconds, v in reports:
        data = [0x7D, 0x4C, 0x01]
        for name in fields:
            x = v[name]
            data += [(x >> 28) & 0x0F, (x >> 21) & 0x7F, (x >> 14) & 0x7F, (x >> 7) & 0x7F, x & 0x7F]
        other = packets([0x7E, 0x7F, 0x0D, 0x70, 1, 2, 3, 4, 5, 6, 7, 8], noise_group)
        for k, words in enumerate(packets(data, group)):
            row(seconds, words)
            if k < len(other):
                row(seconds, other[k])
            if k == 4:
                row(seconds, [0x40903C00 | (group << 24), 0x80000000])
    return lines


def sample(**changes):
    v = {name: 0 for name in FIELDS}
    v.update(window_ms=30000, scan_us=3_000_000, scan_peak_ns=4200, scan_count=1_800_000, adc_us=600_000,
             adc_peak_ns=3100, adc_count=450_000, soft_us=1_500_000, soft_peak_ns=31_000, soft_count=112_500,
             nested_us=300_000, control_us=240_000, control_peak_ns=120_000, display_us=90_000,
             display_peak_ns=2_100_000, light_frames=1830, sys_khz=320_000, timer_khz=24_000,
             spi_measured_khz=53_104, spi_khz=53_333, light_baud=8, light_bit_ns=168)
    v.update(changes)
    return v


def self_test():
    failures = []

    def check(condition, what):
        if not condition:
            failures.append(what)

    first = sample(window_ms=4321, scan_count=0xFFFFFFFF)
    second = sample()
    reports = decode(read_rows(capture_lines([(10.0, first), (40.01, second)])))
    check(len(reports) == 2, f"two reports read ({len(reports)})")
    check(reports and reports[0][1] == first, "every value of the first report, including one of 32 bits")
    check(len(reports) == 2 and reports[1][1] == second and reports[1][0] == 40.01, "the second report and its time")

    text = describe(reports)
    check("4,321 ms since power-on" in text and "30,000 ms since report 1" in text, "windows described")
    check("The host saw 30,010 ms" in text and "2% off" not in text, "the host's view of the window")
    check("processor 320 MHz, timer 24 MHz" in text, "clocks")
    check("SPI bit 168 ns: divider 9 of 53.333 MHz (measured 53.104 MHz)" in text, "the lights' clock")
    check("scan      10.0%     60,000 a second" in text, "scan share and rate")
    check("pass       5.0%      3,750 a second   13.33 us each, longest 31.00 us (of which 1.0% was" in text,
          "the pass and its nested time")
    check("all three take 16.0% of core 0." in text, "the three interrupts together, without counting nesting twice")
    check("display    0.3%  longest 2,100.0 us, 1,830 light frames (61.0 a second)" in text, "display and frames")

    check("Bluetooth" not in text, "no Bluetooth lines without Bluetooth")
    text = describe(decode(read_rows(capture_lines([(1.0, sample(ble_notifications=1500, ble_clocks=300,
                                                                 ble_stamped=1000, ble_wait_us=4_500_000,
                                                                 ble_wait_peak_us=31_250, ble_blocked=12,
                                                                 ble_backlog_peak=240, ble_interval_us=7500,
                                                                 ble_held=700, ble_payload=197))]))))
    check("Bluetooth: 1,500 notifications (50.0 a second), 300 with a JR Clock, 1,000 with timestamped" in text,
          "Bluetooth counts")
    check("4.50 ms on average, longest 31.25 ms" in text, "Bluetooth wait")
    check("full or busy 12 times. Most bytes already waiting in it: 240." in text, "Bluetooth stack buffer")
    check("connection interval now: 7.5 ms, up to 197 bytes a notification." in text, "connection interval")

    # A report from firmware that sends only the first 22 fields: the rest read as 0.
    older = decode(read_rows(capture_lines([(1.0, sample(ble_notifications=5))], fields=FIELDS[:22])))
    check(len(older) == 1 and older[0][1] == sample(), "an older, shorter report")
    check("go out together: 700 notifications." in text, "held notifications")
    check("transmit power" not in text, "no transmit power line without a level")
    text = describe(decode(read_rows(capture_lines([(1.0, sample(ble_tx_level=6, ble_tx_configured=0xFFFFFFFF)),
                                                    (31.0, sample(ble_tx_level=9, ble_tx_configured=9))]))))
    check("level 6 of 11 (none is configured, so it's the SDK's default)" in text, "default transmit power")
    check("level 9 of 11 (the keyboard's configuration gives 9)" in text, "configured transmit power")

    # A window the host disagrees with is called out.
    text = describe(decode(read_rows(capture_lines([(10.0, first), (45.0, second)]))))
    check("2% off" in text, "a timer that runs at the wrong rate is called out")

    # Lights off, with and without a measurement, and no timer.
    text = describe(decode(read_rows(capture_lines([(1.0, sample(light_bit_ns=0, spi_khz=4000,
                                                                 spi_measured_khz=4000))]))))
    check("Pad lights: off. The SPI port measured 4.000 MHz" in text, "lights off: no divider fits")
    text = describe(decode(read_rows(capture_lines([(1.0, sample(light_bit_ns=0, spi_khz=0, spi_measured_khz=0,
                                                                 timer_khz=0))]))))
    check("couldn't be measured" in text and "no times to report" in text, "no timer")

    # Other SysEx, a cut-off report and an empty capture.
    lines = capture_lines([(1.0, second)])
    check(decode(read_rows(lines[:-3])) == [], "a cut-off report is not read")
    check("No load reports found" in describe([]), "empty capture explained")

    for f in failures:
        print("FAIL:", f)
    print(f"self-test: {len(failures)} failure(s)")
    return 1 if failures else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("capture", nargs="?")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    if not args.capture:
        parser.error("give a capture file, or --self-test")
    with open(args.capture, encoding="utf-8-sig", errors="replace") as f:
        print(describe(decode(read_rows(f))))
    return 0


if __name__ == "__main__":
    sys.exit(main())
