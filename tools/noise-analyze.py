#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Reads a MIDI Monitor capture of the wheels' raw sample stream (src/core/wheel_noise.h) and reports their noise.

The capture is MIDI Monitor's "Save to file" output: tab-separated, with "Message Time" and "Message data" columns.
Other traffic in the capture, such as the keyboard's normal messages, is ignored.

Usage:
  python tools\\noise-analyze.py CAPTURE.txt [--timeline SECONDS] [--csv SAMPLES.csv]
  python tools\\noise-analyze.py --self-test

For each wheel it prints the raw samples' spread and how often each code turns up, whether the noise is random from
one sample to the next, what an average of 4 to 32 samples would leave of that noise and how much delay each adds,
how often a parked wheel would get past a hold of 1.5 to 3 counts with each window, and the strongest repeating
frequencies. --timeline adds the minimum, mean and maximum of each wheel over
each slice of the run, for the captures where a wheel is pushed against its stops. --csv writes every sample.
"""

import argparse
import math
import random
import sys

import numpy as np

NOISE_CHANNEL = 15          # channel 16
PITCH_CC = 112
MOD_CC = 113
TAG = (0x7D, 0x4E)
WINDOWS = (1, 4, 8, 12, 16, 24, 32)
HOLDS = (1.5, 2.0, 2.5, 3.0)
HOLD_COUNTS = 2.5           # smk37_scan.c WHEEL_HOLD, in ADC counts
REPORT_EVERY = 2            # smk37_scan.c WHEEL_REPORT_EVERY: a wheel's sum is looked at every second sample
REASONS = {1: "finished", 2: "stopped by the host", 3: "host went away", 4: "refused (MIDI 1.0 Protocol)"}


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


class Stream:
    def __init__(self):
        self.pitch = []
        self.mod = []
        self.times = []         # one per message pair, in seconds
        self.gaps = 0           # message pairs missing, at least
        self.gap_places = 0     # places where the count jumped
        self.unpaired = 0       # a pitch message with no mod message after it, or the reverse
        self.started = []       # seconds asked for, one per "started" reply
        self.pads = []          # (first, second) for each "started" reply that asked for pads, None for the wheels
        self.reports = []       # (reason, pairs, lost, unsent, ms)
        self.groups = set()


def sysex_bytes(w0, w1):
    count = (w0 >> 16) & 0xF
    data = [(w0 >> 8) & 0xFF, w0 & 0xFF, (w1 >> 24) & 0xFF, (w1 >> 16) & 0xFF, (w1 >> 8) & 0xFF, w1 & 0xFF]
    return data[:min(count, 6)]


def read21(b):
    return (b[0] << 14) | (b[1] << 7) | b[2]


def decode(rows):
    s = Stream()
    pending = None          # (sequence, three pitch samples, seconds)
    expected = None
    sysex = {}              # group -> bytes so far
    for seconds, words in rows:
        w0 = words[0]
        mt = w0 >> 28
        group = (w0 >> 24) & 0xF
        if mt == 0x3 and len(words) >= 2:
            status = (w0 >> 20) & 0xF
            data = sysex_bytes(w0, words[1])
            if status in (0, 1):
                sysex[group] = list(data)
            elif group in sysex:
                sysex[group].extend(data)
            if status in (0, 3) and group in sysex:
                message = sysex.pop(group)
                if tuple(message[:2]) == TAG and len(message) >= 4:
                    if message[2] == 0x00:
                        s.started.append(message[3])
                        s.pads.append((message[4], message[5]) if len(message) >= 6 else None)
                    elif message[2] == 0x01 and len(message) >= 16:
                        s.reports.append((message[3], read21(message[4:7]), read21(message[7:10]),
                                          read21(message[10:13]), read21(message[13:16])))
            continue
        if mt != 0x4 or len(words) < 2 or (w0 >> 20) & 0xF != 0xB or (w0 >> 16) & 0xF != NOISE_CHANNEL:
            continue
        index = (w0 >> 8) & 0x7F
        if index not in (PITCH_CC, MOD_CC):
            continue
        value = words[1]
        sequence = value & 3
        samples = [(value >> 22) & 0x3FF, (value >> 12) & 0x3FF, (value >> 2) & 0x3FF]
        s.groups.add(group)
        if index == PITCH_CC:
            if pending is not None:
                s.unpaired += 1
            pending = (sequence, samples, seconds)
            continue
        if pending is None or pending[0] != sequence:
            s.unpaired += 1
            pending = None
            continue
        if expected is not None and sequence != expected:
            s.gap_places += 1
            s.gaps += (sequence - expected) & 3
        expected = (sequence + 1) & 3
        s.pitch.extend(pending[1])
        s.mod.extend(samples)
        s.times.append(pending[2])
        pending = None
    return s


# ---- the analysis -------------------------------------------------------------------------------------------------

def sliding_means(x, n):
    if n == 1:
        return x.astype(float)
    c = np.cumsum(np.concatenate(([0.0], x.astype(float))))
    return (c[n:] - c[:-n]) / n


def hold_breaks(means, hold=HOLD_COUNTS):
    """How many times the firmware's hold would let a new value out, looking every REPORT_EVERY samples."""
    looked = means[::REPORT_EVERY]
    if len(looked) == 0:
        return 0
    reported = looked[0]
    breaks = 0
    for m in looked[1:]:
        if abs(m - reported) > hold:
            reported = m
            breaks += 1
    return breaks


def spectrum_peaks(x, period_s, count=6):
    if len(x) < 64 or period_s <= 0:
        return [], 0.0
    y = x.astype(float) - x.mean()
    window = np.hanning(len(y))
    amplitude = np.abs(np.fft.rfft(y * window)) * 2.0 / window.sum()
    freqs = np.fft.rfftfreq(len(y), period_s)
    usable = freqs >= 1.0
    amplitude, freqs = amplitude[usable], freqs[usable]
    if len(amplitude) < 3:
        return [], 0.0
    floor = float(np.median(amplitude))
    peaks = [i for i in range(1, len(amplitude) - 1)
             if amplitude[i] >= amplitude[i - 1] and amplitude[i] >= amplitude[i + 1]]
    peaks.sort(key=lambda i: amplitude[i], reverse=True)
    return [(float(freqs[i]), float(amplitude[i])) for i in peaks[:count]], floor


def describe_wheel(name, x, period_s, seconds, out):
    x = np.asarray(x)
    out.append(f"{name}: {len(x)} samples")
    if len(x) == 0:
        return
    values, counts = np.unique(x, return_counts=True)
    order = np.argsort(counts)[::-1][:5]
    common = ", ".join(f"{int(values[i])} ({100.0 * counts[i] / len(x):.1f}%)" for i in order)
    out.append(f"  raw codes: min {int(x.min())}, max {int(x.max())}, mean {x.mean():.2f}, "
               f"standard deviation {x.std():.3f}, peak to peak {int(x.max() - x.min())}, "
               f"{len(values)} different codes")
    out.append(f"  most common: {common}")
    low, high = int(np.percentile(x, 0.5)), int(np.percentile(x, 99.5))
    out.append("  codes, middle 99%: " + " ".join(f"{v}:{int((x == v).sum())}" for v in range(low, high + 1)))
    if len(x) > 2 and x.std() > 0:
        y = x - x.mean()
        out.append(f"  sample-to-sample correlation: {float(np.dot(y[:-1], y[1:]) / np.dot(y, y)):+.3f} "
                   "(near 0 means the noise is random from one sample to the next, so averaging works fully)")
    out.append("  window  delay ms  std dev  if random  peak-to-peak  sends per second at rest, hold "
               + " ".join(f"{h:.1f}" for h in HOLDS))
    for n in WINDOWS:
        if len(x) < n + REPORT_EVERY:
            continue
        m = sliding_means(x, n)
        delay_ms = (n - 1) / 2.0 * period_s * 1000.0
        rates = " ".join(f"{hold_breaks(m, h) / seconds if seconds > 0 else 0.0:6.2f}" for h in HOLDS)
        out.append(f"  {n:6d}  {delay_ms:8.2f}  {m.std():7.3f}  {x.std() / math.sqrt(n):9.3f}  "
                   f"{m.max() - m.min():12.3f}  {rates}")
    peaks, floor = spectrum_peaks(x, period_s)
    if peaks:
        listed = ", ".join(f"{f:.1f} Hz {a:.3f}" for f, a in peaks)
        out.append(f"  strongest frequencies (amplitude in counts; median {floor:.4f}): {listed}")


def analyze(s, timeline=None):
    out = []
    pairs = len(s.pitch)
    out.append(f"Groups seen: {', '.join(str(g + 1) for g in sorted(s.groups)) or 'none'}")
    for seconds, pads in zip(s.started, s.pads):
        out.append(f"Started: {seconds} s asked for" + (f", pads {pads[0]} and {pads[1]}" if pads else ""))
    if any(s.pads):
        out.append("This run streamed pads, not the wheels. Use tools\\pad-analyze.py for it.")
        return "\n".join(out)
    for reason, dev_pairs, lost, unsent, ms in s.reports:
        out.append(f"Device report: {REASONS.get(reason, reason)}; {dev_pairs} cycles sampled, {lost} lost in the "
                   f"keyboard, {unsent} messages the USB queue refused, {ms} ms")
    out.append(f"Decoded: {pairs} cycles in {len(s.times)} message pairs; at least {s.gaps} pairs missing in "
               f"{s.gap_places} places; {s.unpaired} unpaired messages")
    if not pairs:
        out.append("No samples found. Was the stream asked for, and is the capture of the keyboard's endpoint?")
        return "\n".join(out)

    # The ADC cycle, from the device's own clock when it reported, otherwise from the capture's timestamps.
    period_s = 0.0
    source = ""
    if s.reports and s.reports[-1][1] and s.reports[-1][4]:
        period_s = s.reports[-1][4] / 1000.0 / s.reports[-1][1]
        source = "the device's report"
        if s.reports[-1][1] != pairs:
            out.append(f"Note: the device sampled {s.reports[-1][1]} cycles and the capture holds {pairs}.")
    elif len(s.times) > 1 and s.times[-1] > s.times[0]:
        period_s = (s.times[-1] - s.times[0]) / ((len(s.times) - 1) * 3)
        source = "the capture's timestamps"
    seconds = pairs * period_s
    if period_s:
        out.append(f"ADC cycle: {period_s * 1000.0:.3f} ms ({1.0 / period_s:.1f} Hz), from {source}; "
                   f"{seconds:.1f} s of samples")

    describe_wheel("Pitch wheel", s.pitch, period_s, seconds, out)
    describe_wheel("Mod wheel", s.mod, period_s, seconds, out)

    if timeline and period_s:
        per = max(1, int(round(timeline / period_s)))
        p, m = np.asarray(s.pitch), np.asarray(s.mod)
        out.append(f"Timeline, {timeline} s slices: start s, pitch min/mean/max, mod min/mean/max")
        for start in range(0, pairs, per):
            ps, ms = p[start:start + per], m[start:start + per]
            out.append(f"  {start * period_s:7.2f}  {int(ps.min()):4d} {ps.mean():7.2f} {int(ps.max()):4d}   "
                       f"{int(ms.min()):4d} {ms.mean():7.2f} {int(ms.max()):4d}")
    return "\n".join(out)


def write_csv(s, path, period_s):
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write("cycle,ms,pitch,mod\n")
        for i, (p, m) in enumerate(zip(s.pitch, s.mod)):
            f.write(f"{i},{i * period_s * 1000.0:.3f},{p},{m}\n")


# ---- self-test ----------------------------------------------------------------------------------------------------

def capture_lines(pitch, mod, drop, group=0, period_s=0.00121, report=True, pads=None, extra=None):
    """Builds a MIDI Monitor capture of a stream, leaving out the message pairs whose numbers are in drop. pads, when
    given as (first, second), makes it a pad stream's capture. extra maps a message pair's number to more rows (lists
    of words) sent just after it."""
    lines = ["Number\tMessage Time\tSince last\tFrom\tChannel\tMessage data\tMessage type\tDetails\t"]
    number = 0

    def row(seconds, words):
        nonlocal number
        number += 1
        data = " ".join(f"{w:08X}" for w in words)
        lines.append(f"{number}\t{seconds:.3f} s\t0 µs\tSMK-37 Pro MIDI 2.0, group 1 · Keyboard\t16\t{data}\tx\tx\t")

    def sysex(seconds, data):
        chunks = [data[i:i + 6] for i in range(0, len(data), 6)]
        for k, chunk in enumerate(chunks):
            status = 0 if len(chunks) == 1 else 1 if k == 0 else 3 if k == len(chunks) - 1 else 2
            b = list(chunk) + [0] * (6 - len(chunk))
            w0 = 0x30000000 | (group << 24) | (status << 20) | (len(chunk) << 16) | (b[0] << 8) | b[1]
            w1 = (b[2] << 24) | (b[3] << 16) | (b[4] << 8) | b[5]
            row(seconds, [w0, w1])

    def put21(v):
        return [(v >> 14) & 0x7F, (v >> 7) & 0x7F, v & 0x7F]

    t0 = 1000.0
    sysex(t0, [0x7D, 0x4E, 0x00, 30] + (list(pads) if pads else []))
    sequence = 0
    for k in range(len(pitch) // 3):
        seconds = t0 + 0.001 + 3 * k * period_s
        pv = (pitch[3 * k] << 22) | (pitch[3 * k + 1] << 12) | (pitch[3 * k + 2] << 2) | sequence
        mv = (mod[3 * k] << 22) | (mod[3 * k + 1] << 12) | (mod[3 * k + 2] << 2) | sequence
        if k not in drop:
            row(seconds, [0x40BF0000 | (group << 24) | (PITCH_CC << 8), pv])
            if k % 50 == 7:
                row(seconds, [0x40900000 | (group << 24) | (60 << 8) | 0x40, 0x80000000])   # a key, ignored
            row(seconds, [0x40BF0000 | (group << 24) | (MOD_CC << 8), mv])
        for words in (extra or {}).get(k, ()):
            row(seconds, words)
        sequence = (sequence + 1) & 3
    if report:
        cycles = len(pitch) // 3 * 3
        data = [0x7D, 0x4E, 0x01, 1] + put21(cycles) + put21(0) + put21(0) + put21(int(round(cycles * period_s * 1000)))
        sysex(t0 + 0.002 + cycles * period_s, data)
    return lines


def self_test():
    failures = []

    def check(condition, what):
        if not condition:
            failures.append(what)

    rng = random.Random(1234)
    period_s = 0.00121
    cycles = 3 * 8000
    pitch, mod = [], []
    for i in range(cycles):
        t = i * period_s
        pitch.append(max(0, min(1023, int(round(512 + rng.gauss(0, 0.8) + 3.0 * math.sin(2 * math.pi * 50.0 * t))))))
        mod.append(max(0, min(1023, int(round(20 + rng.gauss(0, 0.5))))))

    # A clean capture decodes to exactly the samples, with the cycle from the report.
    s = decode(read_rows(capture_lines(pitch, mod, drop=set())))
    check(s.pitch == pitch and s.mod == mod, "clean capture decodes exactly")
    check(s.gaps == 0 and s.unpaired == 0, "clean capture has no gaps")
    check(s.started == [30], "started reply read")
    check(s.pads == [None], "a wheel run has no pads")
    check(len(s.reports) == 1 and s.reports[0][1] == cycles and s.reports[0][0] == 1, "end report read")
    text = analyze(s, timeline=5.0)
    check("ADC cycle: 1.210 ms" in text, "cycle from the report")
    peaks, _ = spectrum_peaks(np.asarray(pitch), period_s)
    check(peaks and abs(peaks[0][0] - 50.0) < 0.5 and abs(peaks[0][1] - 3.0) < 0.3, "50 Hz, 3-count tone found")
    check(hold_breaks(sliding_means(np.asarray(mod), 32)) == 0, "a quiet wheel stays inside the hold")
    check(hold_breaks(sliding_means(np.asarray(pitch), 1)) > 0, "a noisy raw wheel breaks the hold")

    # Missing pairs are counted, including one at a place where the count wraps.
    drop = {10, 11, 12, 503, 7000}
    s = decode(read_rows(capture_lines(pitch, mod, drop=drop)))
    check(s.gaps == 5 and s.gap_places == 3, f"gaps counted ({s.gaps} in {s.gap_places})")
    kept = [k for k in range(cycles // 3) if k not in drop]
    check(s.pitch == [pitch[3 * k + j] for k in kept for j in range(3)], "samples around gaps kept in order")

    # Without a report, the cycle comes from the timestamps.
    s = decode(read_rows(capture_lines(pitch, mod, drop=set(), report=False)))
    check("from the capture's timestamps" in analyze(s), "cycle from timestamps")
    check(abs(((s.times[-1] - s.times[0]) / ((len(s.times) - 1) * 3)) - period_s) < 0.00002, "timestamp cycle close")

    # A capture with no stream says so.
    s = decode(read_rows(["Number\tMessage Time\tSince last\tFrom\tChannel\tMessage data\tMessage type\tDetails\t",
                          "1\t5.000 s\t0 µs\tx\t1\t40903C40 80000000\tx\tx\t"]))
    check("No samples found" in analyze(s), "empty capture explained")

    # A pad run is read as one, and not described as wheels.
    s = decode(read_rows(capture_lines(pitch, mod, drop=set(), pads=(0, 8))))
    check(s.pads == [(0, 8)], "pads read from the started reply")
    text = analyze(s)
    check("pad-analyze" in text and "Pitch wheel" not in text, "a pad run is sent to pad-analyze")

    for f in failures:
        print("FAIL:", f)
    print(f"self-test: {len(failures)} failure(s)")
    return 1 if failures else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("capture", nargs="?")
    parser.add_argument("--timeline", type=float)
    parser.add_argument("--csv")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    if not args.capture:
        parser.error("give a capture file, or --self-test")
    with open(args.capture, encoding="utf-8-sig", errors="replace") as f:
        s = decode(read_rows(f))
    print(analyze(s, args.timeline))
    if args.csv:
        period_s = s.reports[-1][4] / 1000.0 / s.reports[-1][1] if s.reports and s.reports[-1][1] else 0.0
        write_csv(s, args.csv, period_s)
    return 0


if __name__ == "__main__":
    sys.exit(main())
