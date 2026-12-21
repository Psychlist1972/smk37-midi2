#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Reads a MIDI Monitor capture of two pads' raw sample stream (src/core/wheel_noise.h) and reports how they behave.

The capture is MIDI Monitor's "Save to file" output, as for tools\\noise-analyze.py. Ask for the stream with
F0 7D 4E seconds pad pad F7, for example 0x30057D4E 0x0F000800 for 15 seconds of pads 0 and 8 (notes 36 and 44).

Usage:
  python tools\\pad-analyze.py CAPTURE.txt [--profiles N] [--csv SAMPLES.csv]
  python tools\\pad-analyze.py --self-test

For each pad it prints the resting level and its noise, then every press: its peak, how long the reading took to reach
90% of it, and how many samples reached the top of the ADC's range. Next to each press is what the firmware's own pad
code makes of the same samples (build\\pad-filter-host.exe, made by tools\\run-host-tests.ps1): the velocity it
played, and how long after the press began it played it. Then what the keyboard actually sent, which is the same when
the capture was made with the same pad code. It also prints how far each pad's reading moved while only the other pad
was pressed. --profiles prints the samples of the first N presses on each pad, from just before the press to just
after its rise.
"""

import argparse
import bisect
import importlib.util
import os
import random
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location("noise_analyze", os.path.join(HERE, "noise-analyze.py"))
na = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(na)

PAD_TOOL = os.path.join(os.path.dirname(HERE), "build", "pad-filter-host.exe")
PAD_BASE_NOTE = 36          # smk37_map.c: pad n plays note 36 + n
PAD_CHANNEL = 9             # channel 10
FULL_LEVEL = 980            # smk37_scan.c PAD_FULL: the velocity table's first reading at 100%
STRIKE = 6                  # smk37_scan.c PAD_STRIKE: a hit plays at most this many samples after it starts
TOP_LEVEL = 1020            # a reading this high is at the top of the ADC's range
PRESS_MARGIN = 25           # a press: the reading more than this far above the pad's resting level
PRESS_GAP = 20              # cycles below the margin that still count as the same press: a tap's spike and the finger
                            # resting on the pad afterward can be 16 apart
MATCH_BEFORE = 12           # cycles a keyboard message may appear before the press it belongs to (USB timing)
MATCH_AFTER = 40


# ---- reading ------------------------------------------------------------------------------------------------------

def device_events(rows, pads):
    """The keyboard's own messages for the two pads: (seconds, kind, pad, value) with kind "on", "off" or "pressure",
    and the value in the engine's 10 bits."""
    notes = {PAD_BASE_NOTE + p: p for p in set(pads)}
    out = []
    for seconds, words in rows:
        w0 = words[0]
        if w0 >> 28 != 0x4 or len(words) < 2 or (w0 >> 16) & 0xF != PAD_CHANNEL:
            continue
        note = (w0 >> 8) & 0x7F
        if note not in notes:
            continue
        status = (w0 >> 20) & 0xF
        if status == 0x9:
            out.append((seconds, "on", notes[note], (words[1] >> 16) >> 6))
        elif status == 0x8:
            out.append((seconds, "off", notes[note], 0))
        elif status == 0xA:
            out.append((seconds, "pressure", notes[note], words[1] >> 22))
    return out


def replay(first, second, a, b, tool=PAD_TOOL):
    """Runs the samples through the firmware's pad code. Returns (cycle, kind, pad, value) with kind "note" (value 0
    is a release) or "pressure", or None when the tool hasn't been built."""
    if not os.path.exists(tool):
        return None
    text = "".join(f"{x} {y}\n" for x, y in zip(a, b))
    result = subprocess.run([tool, str(first), str(second)], input=text, capture_output=True, text=True, check=True)
    events = []
    for line in result.stdout.splitlines():
        cycle, kind, pad, value = line.split()
        events.append((int(cycle), kind, int(pad), int(value)))
    return events


# ---- presses ------------------------------------------------------------------------------------------------------

def find_presses(x, margin=PRESS_MARGIN, gap=PRESS_GAP):
    """Returns the resting level and the presses, as (first, last) cycles of each run above rest + margin, where a dip
    of up to gap cycles doesn't end a press."""
    x = np.asarray(x)
    rest = float(np.percentile(x, 20)) if len(x) else 0.0
    above = x > rest + margin
    presses = []
    i, n = 0, len(x)
    while i < n:
        if not above[i]:
            i += 1
            continue
        start = end = j = i
        while j < n:
            if above[j]:
                end = j
            elif j - end > gap:
                break
            j += 1
        presses.append((start, end))
        i = end + 1
    return rest, presses


def describe_press(x, start, end, period_ms):
    segment = np.asarray(x[start:end + 1])
    peak_at = start + int(np.argmax(segment))
    peak = int(x[peak_at])
    # The rise ends at 90% of the peak, so noise while the pad is held doesn't stretch it.
    risen_at = next(k for k in range(start, peak_at + 1) if x[k] >= 0.9 * peak)
    return {
        "start": start, "end": end, "peak": peak, "peak_at": peak_at, "risen_at": risen_at,
        "rise_ms": (risen_at - start) * period_ms,
        "top": int(np.sum(segment >= TOP_LEVEL)),
    }


def rest_noise(x, presses, pad_cycles=30):
    """Mean, standard deviation, lowest and highest reading, and count, of the samples away from any press."""
    keep = np.ones(len(x), dtype=bool)
    for start, end in presses:
        keep[max(0, start - pad_cycles):end + pad_cycles + 1] = False
    quiet = np.asarray(x)[keep]
    if not len(quiet):
        return None
    return float(quiet.mean()), float(quiet.std()), int(quiet.min()), int(quiet.max()), int(len(quiet))


def crosstalk(other, other_rest, presses, other_presses, before=5, after=30):
    """For each press on one pad, how far the other pad's reading rose above its rest, skipping presses that overlap
    one on the other pad. Returns a list of (press index, rise)."""
    out = []
    for i, (start, end) in enumerate(presses):
        lo, hi = max(0, start - before), min(len(other), end + after + 1)
        if any(s <= hi and e >= lo for s, e in other_presses):
            continue
        out.append((i, float(np.max(other[lo:hi])) - other_rest))
    return out


# ---- the report ---------------------------------------------------------------------------------------------------

def percent(value):
    return f"{value / 1023 * 100:.1f}%"


def analyze(s, events, replayed, profiles=0):
    out = []
    pads = next((p for p in s.pads if p), None)
    if pads is None:
        out.append("No pad stream found: the capture has no started reply that names two pads. Was it asked for with "
                   "F0 7D 4E seconds pad pad F7?")
        return "\n".join(out)
    first, second = pads
    a, b = np.asarray(s.pitch), np.asarray(s.mod)
    cycles = len(a)

    period_s, source = 0.0, ""
    if s.reports and s.reports[-1][1] and s.reports[-1][4]:
        period_s, source = s.reports[-1][4] / 1000.0 / s.reports[-1][1], "the device's report"
    elif len(s.times) > 1 and s.times[-1] > s.times[0]:
        period_s, source = (s.times[-1] - s.times[0]) / ((len(s.times) - 1) * 3), "the capture's timestamps"
    period_ms = period_s * 1000.0
    out.append(f"Pads {first} and {second} (notes {PAD_BASE_NOTE + first} and {PAD_BASE_NOTE + second}); {cycles} "
               f"cycles" + (f", {period_ms:.3f} ms each (from {source}), {cycles * period_s:.1f} s" if period_s else ""))
    for reason, dev_pairs, lost, unsent, ms in s.reports:
        out.append(f"Device report: {na.REASONS.get(reason, reason)}; {dev_pairs} cycles sampled, {lost} lost in the "
                   f"keyboard, {unsent} messages the USB queue refused, {ms} ms")
    out.append(f"Stream: at least {s.gaps} message pairs missing in {s.gap_places} places; {s.unpaired} unpaired")
    if not cycles:
        return "\n".join(out)
    if s.gaps:
        out.append("Samples are missing, so the replay below can't match the keyboard exactly.")

    # Keyboard messages during the stream, placed on the stream's cycles by their timestamps.
    t_lo, t_hi = s.times[0] - 0.05, s.times[-1] + 0.05
    sent = [(3 * bisect.bisect_left(s.times, t), kind, pad, value)
            for t, kind, pad, value in events if t_lo <= t <= t_hi]

    found = {}
    for pad, x in ((first, a), (second, b)):
        rest, presses = find_presses(x)
        found[pad] = (rest, presses, [describe_press(x, s0, e0, period_ms) for s0, e0 in presses])
        if first == second:
            break

    for index, (pad, x, other_pad, other) in enumerate(((first, a, second, b), (second, b, first, a))):
        # Both halves of the stream are the same pad when it was asked for twice. Show it once.
        if pad not in found or (index == 1 and first == second):
            continue
        rest, presses, details = found[pad]
        out.append("")
        out.append(f"Pad {pad} (note {PAD_BASE_NOTE + pad})")
        noise = rest_noise(x, presses)
        if noise:
            out.append(f"  At rest: mean {noise[0]:.1f}, standard deviation {noise[1]:.2f}, {noise[2]} to {noise[3]} "
                       f"({noise[4]} samples away from presses)")
        out.append(f"  Presses (reading more than {PRESS_MARGIN} above rest): {len(presses)}")
        if not presses:
            continue
        mine = [e for e in (replayed or []) if e[1] == "note" and e[2] == pad and e[3]]
        theirs = [e for e in sent if e[1] == "on" and e[2] == pad]
        out.append("     #   time s  peak  rise ms  note ms  samples 1020+   replay   keyboard")
        played, ignored = [], []
        for i, d in enumerate(details):
            lo, hi = d["start"] - MATCH_BEFORE, d["end"] + MATCH_AFTER
            # A tap shorter than the strike plays on the sample after it, when the reading has fallen.
            r = [e for e in mine if d["start"] <= e[0] <= max(d["end"] + 1, d["start"] + STRIKE)]
            k = [e[3] for e in theirs if lo <= e[0] <= hi]
            r_text = "-" if replayed is None else (", ".join(percent(e[3]) for e in r) if r else "ignored")
            k_text = ", ".join(percent(v) for v in k) if k else "-"
            note = f"{(r[0][0] - d['start']) * period_ms:.1f}" if r else "-"
            out.append(f"  {i + 1:4d} {d['start'] * period_s:8.3f} {d['peak']:5d} {d['rise_ms']:8.1f} {note:>8} "
                       f"{d['top']:14d}   {r_text:>7}   {k_text}")
            (played if (r if replayed is not None else k) else ignored).append(d["peak"])
        if played:
            out.append(f"  Lightest press played: peak {min(played)}.")
        if ignored:
            out.append(f"  Ignored: {len(ignored)}, peaks {', '.join(str(p) for p in sorted(ignored))}.")
        out.append(f"  Peaks of {FULL_LEVEL} or more (100% velocity): {sum(d['peak'] >= FULL_LEVEL for d in details)}; "
                   f"presses with samples at {TOP_LEVEL} or more: {sum(d['top'] > 0 for d in details)}.")
        if replayed is not None:
            same = [v for _, _, _, v in mine] == [v for _, _, _, v in theirs]
            out.append(f"  Replay check: the keyboard sent {len(theirs)} notes, the replay made {len(mine)}; "
                       f"velocities {'the same' if same else 'differ'}.")
        if first != second:
            other_rest, other_presses, _ = found[other_pad]
            talk = crosstalk(other, other_rest, presses, other_presses)
            if talk:
                worst = max(talk, key=lambda t: t[1])
                out.append(f"  While only pad {pad} was pressed, pad {other_pad} rose at most {worst[1]:.0f} above "
                           f"its rest (press {worst[0] + 1}, peak {details[worst[0]]['peak']}); median "
                           f"{float(np.median([t[1] for t in talk])):.0f} over {len(talk)} presses.")
        for d in details[:profiles]:
            lo, hi = max(0, d["start"] - 2), min(len(x), d["risen_at"] + 5)
            out.append(f"    press at {d['start'] * period_s:.3f} s: {' '.join(str(int(v)) for v in x[lo:hi])}")
    return "\n".join(out)


def write_csv(s, path, period_s):
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write("cycle,ms,first,second\n")
        for i, (p, m) in enumerate(zip(s.pitch, s.mod)):
            f.write(f"{i},{i * period_s * 1000.0:.3f},{p},{m}\n")


# ---- self-test ----------------------------------------------------------------------------------------------------

def press_shape(peak, rise, hold=10, fall=30):
    up = [peak * (k + 1) / rise for k in range(rise)]
    return up + [peak] * hold + [peak * (1 - (k + 1) / fall) for k in range(fall)]


def self_test():
    failures = []

    def check(condition, what):
        if not condition:
            failures.append(what)

    rng = random.Random(4321)
    cycles = 3 * 6000
    a = [4 + rng.gauss(0, 0.7) for _ in range(cycles)]
    b = [6 + rng.gauss(0, 0.7) for _ in range(cycles)]
    # Pad a: a light press, a quick one, a slow one, one past the ADC's top, and one too light to play; pad b leaks
    # 1% of pad a.
    for at, peak, rise in ((2000, 200, 4), (4000, 500, 5), (6000, 800, 12), (8000, 1100, 8), (10000, 35, 4)):
        for k, v in enumerate(press_shape(peak, rise)):
            a[at + k] += v
            b[at + k] += v / 100
    for k, v in enumerate(press_shape(700, 10)):   # pad b alone
        b[12000 + k] += v
    a = [max(0, min(1023, int(round(v)))) for v in a]
    b = [max(0, min(1023, int(round(v)))) for v in b]

    s = na.decode(na.read_rows(na.capture_lines(a, b, drop=set(), pads=(0, 8))))
    check(s.pads == [(0, 8)], "pads read from the started reply")
    check(s.pitch == a and s.mod == b, "samples decode exactly")

    rest, presses = find_presses(a)
    check(abs(rest - 4) <= 1, f"pad a's rest found ({rest})")
    peaks = [describe_press(a, s0, e0, 1.21)["peak"] for s0, e0 in presses]
    check(len(presses) == 5 and peaks[0] in range(195, 212) and peaks[3] == 1023, f"pad a's presses found ({peaks})")
    check(describe_press(a, *presses[3], 1.21)["top"] >= 10, "samples at the top counted")
    rest_b, presses_b = find_presses(b)
    check(len(presses_b) == 1, f"pad b's own press found, not the leak ({len(presses_b)})")
    talk = crosstalk(np.asarray(b), rest_b, presses, presses_b)
    check(len(talk) == 5 and 8 <= max(t[1] for t in talk) <= 15, f"leak into pad b measured ({talk})")

    rows = [(1.0, [0x41992400, 0x29C00000]), (1.1, [0x41A92400, 0x5D400000]), (1.2, [0x41892400, 0x80000000]),
            (1.3, [0x40903C00, 0x80000000]), (1.4, [0x41992C00, 0xFFFF0000])]
    check(device_events(rows, (0, 8)) == [(1.0, "on", 0, 167), (1.1, "pressure", 0, 373), (1.2, "off", 0, 0),
                                         (1.4, "on", 8, 1023)], "keyboard messages read")

    replayed = replay(0, 8, a, b)
    if replayed is None:
        print("note: build\\pad-filter-host.exe not found, so the replay isn't tested (run tools\\run-host-tests.ps1)")
    else:
        hits = [e for e in replayed if e[1] == "note" and e[3]]
        at = lambda e, s0, e0: s0 <= e[0] <= e0
        check(all(sum(at(e, *p) and e[2] == 0 for e in hits) == 1 for p in presses[:4]),
              "the light, quick, slow and hard presses are each played once")
        check(not any(at(e, *presses[4]) for e in hits), "the press too light to play is ignored")
        check(any(e[2] == 8 for e in hits), "pad b's press is played")
        text = analyze(s, [], replayed, profiles=1)
        check("Pad 0 (note 36)" in text and "Pad 8 (note 44)" in text, "both pads reported")
        check("ignored" in text and "rose at most" in text, "ignored presses and the leak reported")

    for f in failures:
        print("FAIL:", f)
    print(f"self-test: {len(failures)} failure(s)")
    return 1 if failures else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("capture", nargs="?")
    parser.add_argument("--profiles", type=int, default=0)
    parser.add_argument("--csv")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    if not args.capture:
        parser.error("give a capture file, or --self-test")
    with open(args.capture, encoding="utf-8-sig", errors="replace") as f:
        lines = f.readlines()
    s = na.decode(na.read_rows(lines))
    pads = next((p for p in s.pads if p), None)
    events = device_events(na.read_rows(lines), pads) if pads else []
    replayed = replay(pads[0], pads[1], s.pitch, s.mod) if pads and s.pitch else None
    if pads and replayed is None:
        print("note: build\\pad-filter-host.exe not found, so there's no replay (run tools\\run-host-tests.ps1)")
    print(analyze(s, events, replayed, args.profiles))
    if args.csv:
        period_s = s.reports[-1][4] / 1000.0 / s.reports[-1][1] if s.reports and s.reports[-1][1] else 0.0
        write_csv(s, args.csv, period_s)
    return 0


if __name__ == "__main__":
    sys.exit(main())
