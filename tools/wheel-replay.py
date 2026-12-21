#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
# Copyright (c) 2026 珠海笙科智能科技有限公司 (M-VAVE): replay_mvave() follows M-VAVE's wheel filter in SMK-37 Open.
# Modified for this project in 2026. See THIRD_PARTY_NOTICES.md.
"""Replays a capture of the wheels' raw sample stream through the firmware's wheel filter, and variants of it.

Usage:
  python tools\\wheel-replay.py CAPTURE.txt [--pitch-rest FROM_S] [--mod-rest FROM_S]
  python tools\\wheel-replay.py --self-test

replay() is a line-for-line port of the windowed filter the firmware used before the 1-euro filter replaced it: the
sum of the last N samples, a look every 2 samples, a hold that the report trails a moving wheel by, and the exact
position reported once the wheel has been still for N/2 looks. Each variant is scored on the same samples:

  delay       how long after the wheel itself (a centered 5-sample average) the report passes the same point, on
              fast parts of moves, in milliseconds: median and 90th percentile
  rest/s      reports per second while a wheel is parked: pitch from --pitch-rest seconds on, mod from --mod-rest.
              When they come depends on which samples the looks every 2 samples fall on, so it's given for both
              phases and averaged. One of the two matches what the firmware sent.
  sent        reports over the whole capture

Variants marked "1 euro" put a 1-euro filter (Casiez, Roussel and Vogel, CHI 2012) in front of the hold: heavy
smoothing while the wheel is still, light while it moves. The firmware now does that in integer math. The variant
"firmware (C)" runs the firmware's own code, built for this PC as build\\wheel-filter-host.exe by
tools\\run-host-tests.ps1; it's left out when that isn't there. replay() also takes several samples per ADC cycle,
for judging a firmware that reads each wheel more than once per cycle from a capture of one.
"""

import argparse
import importlib.util
import math
import os
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location("noise_analyze", os.path.join(HERE, "noise-analyze.py"))
na = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(na)

REPORT_EVERY = 2


def replay(samples, window=16, hold=2.5, prefilter=None, settle=None, breakaway=None):
    """Returns (cycle, position in counts) for each report, the way smk37_scan_wheel_sample makes them.

    samples are per ADC cycle. A list of lists means several samples per cycle; the window then counts samples, not
    cycles, while the looks stay every REPORT_EVERY cycles, so reports go out no more often than today. Each report is
    dated by its cycle. settle is the number of still looks before the exact position is reported; by default half
    the window. breakaway, in counts, is how far a settled wheel has to move to report again; by default the hold."""
    scale = window
    hold_units = int(round(hold * scale))
    breakaway_units = int(round((breakaway if breakaway is not None else hold) * scale))
    per_cycle_count = len(samples[0]) if samples and isinstance(samples[0], (list, tuple)) else 1
    every = REPORT_EVERY * per_cycle_count
    settle = settle if settle is not None else max(1, window // every)
    ring = [0] * window
    filled = nxt = since = still = 0
    total = out = 0
    reported = settling = False
    reports = []
    for cycle, per_cycle in enumerate(samples):
        for value in (per_cycle if isinstance(per_cycle, (list, tuple)) else (per_cycle,)):
            value = max(0, min(1023, int(value)))
            if prefilter is not None:
                level = int(round(prefilter(value) * scale))
                filled = window
            else:
                if filled < window:
                    filled += 1
                else:
                    total -= ring[nxt]
                ring[nxt] = value
                total += value
                nxt = (nxt + 1) % window
                if filled < window:
                    continue
                level = total
            if not reported:
                reported = True
                since = 0
                out = level
                reports.append((cycle, out / scale))
                continue
            since += 1
            if since < every:
                continue
            since = 0
            new = out
            threshold = hold_units if settling else breakaway_units
            if level > out + threshold:
                new = level - hold_units
            elif level + threshold < out:
                new = level + hold_units
            if new != out:
                out = new
                settling = True
                still = 0
                reports.append((cycle, out / scale))
                continue
            if not settling:
                continue
            still += 1
            if still < settle:
                continue
            settling = False
            if level == out:
                continue
            out = level
            reports.append((cycle, out / scale))
    return reports


def replay_firmware(samples, tool):
    """Returns (cycle, position in counts) for each report from the firmware's own filter, run on this PC by tool
    (build\\wheel-filter-host.exe, made by tools\\run-host-tests.ps1)."""
    text = "\n".join(str(int(v)) for v in samples) + "\n"
    out = subprocess.run([tool], input=text, capture_output=True, text=True, check=True).stdout
    reports = []
    for line in out.splitlines():
        sample, value = line.split()
        reports.append((int(sample), int(value) / 32.0))
    return reports


def replay_mvave(samples, run=32):
    """Returns (cycle, position in counts) for each report the way M-VAVE's gl_prc makes them (smk37_open,
    app/board/scan.c): the first 32 samples are averaged, then the position changes only after `run` samples in a row
    are all on the same side of it, to their average. A sample on the other side, or equal to it, starts over."""
    reports = []
    position = None
    total = count = turn = 0
    for cycle, value in enumerate(samples):
        value = max(0, min(1023, int(value)))
        if position is None:
            total += value
            count += 1
            if count == 32:
                position = total >> 5
                total = count = 0
                reports.append((cycle, float(position)))
            continue
        direction = 1 if value > position else -1 if value < position else 0
        if direction and direction == turn:
            total += value
            count += 1
            if count == run:
                new = total // run
                total = count = 0
                if new != position:
                    reports.append((cycle, float(new)))
                position = new
        else:
            total = count = 0
            turn = direction
    return reports


class OneEuro:
    """The 1-euro filter, one sample at a time. Cutoffs in Hz, rate in samples per second."""

    def __init__(self, rate, min_cutoff, beta, d_cutoff=1.0):
        self.te = 1.0 / rate
        self.min_cutoff, self.beta, self.d_cutoff = min_cutoff, beta, d_cutoff
        self.x = self.dx = None

    def _alpha(self, cutoff):
        tau = 1.0 / (2 * math.pi * cutoff)
        return 1.0 / (1.0 + tau / self.te)

    def __call__(self, value):
        if self.x is None:
            self.x, self.dx = float(value), 0.0
            return self.x
        dx = (value - self.x) / self.te
        a = self._alpha(self.d_cutoff)
        self.dx = a * dx + (1 - a) * self.dx
        a = self._alpha(self.min_cutoff + self.beta * abs(self.dx))
        self.x = a * value + (1 - a) * self.x
        return self.x


def held(reports, cycles):
    """The report in force at each cycle."""
    out = np.full(cycles, np.nan)
    for (cycle, value), nxt in zip(reports, reports[1:] + [(cycles, None)]):
        out[cycle:nxt[0]] = value
    return out


def centered(x, n=5):
    x = np.asarray(x, dtype=float)
    pad = n // 2
    c = np.cumsum(np.concatenate(([0.0], np.pad(x, pad, mode="edge"))))
    return (c[n:] - c[:-n]) / n


def delays(path, out, period_s, min_speed=1.0, step=4.0, limit_ms=200.0, span_ms=15.0, min_move=15.0):
    """Delays at level crossings on fast parts of real moves. Speed in counts per millisecond.

    A crossing counts only where the path is moving at least min_speed and has moved min_move counts the same way
    across span_ms either side of it, so noise around a parked wheel or a stop isn't taken for a move."""
    path_ms = period_s * 1000.0
    speed = np.abs(np.gradient(path)) / path_ms
    k = max(1, int(span_ms / path_ms))
    found = []
    lo, hi = math.floor(np.nanmin(path)), math.ceil(np.nanmax(path))
    limit = int(limit_ms / path_ms)
    for level in np.arange(lo + step / 2, hi, step):
        side = path > level
        for i in np.nonzero(side[1:] != side[:-1])[0] + 1:
            if speed[i] < min_speed or i < k or i + k >= len(path):
                continue
            up = side[i]
            move = path[i + k] - path[i - k]
            if (move if up else -move) < min_move:
                continue
            window = out[i:i + limit]
            ok = np.nonzero(window > level if up else window < level)[0]
            if len(ok):
                found.append(ok[0] * path_ms)
    return np.array(found)


def score(name, runs, path, cycles, period_s, rest_from_cycle):
    """runs: the reports from each look phase. Delay comes from the first; reports at rest are averaged over all,
    because when a parked wheel's rare reports come depends on which samples the looks fall on."""
    out = held(runs[0], cycles)
    d = delays(path, out, period_s)
    rest_s = (cycles - rest_from_cycle) * period_s
    rest = [len([c for c, _ in r if c >= rest_from_cycle]) / rest_s if rest_s > 0 else 0.0 for r in runs]
    med = f"{np.median(d):6.2f}" if len(d) else "   n/a"
    p90 = f"{np.percentile(d, 90):6.2f}" if len(d) else "   n/a"
    each = "/".join(f"{r:.2f}" for r in rest)
    return f"  {name:28s} {med} {p90}  {sum(rest) / len(rest):6.2f} ({each})  {len(runs[0]):6d}"


FIRMWARE_TOOL = os.path.join(os.path.dirname(HERE), "build", "wheel-filter-host.exe")


def variants(rate):
    found = [
        ("M-VAVE open (32 same side)", dict(mvave=32)),
        ("32, hold 1.5 (until Dec 20)", dict(window=32, hold=1.5)),
        ("24, hold 2.0", dict(window=24, hold=2.0)),
        ("16, hold 2.5 (a39219f)", dict(window=16, hold=2.5)),
        ("16, hold 2.0", dict(window=16, hold=2.0)),
        ("12, hold 2.5", dict(window=12, hold=2.5)),
        ("8, hold 3.0", dict(window=8, hold=3.0)),
        ("1 euro 1 Hz b0.02, hold 1.5", dict(window=32, hold=1.5, euro=(1.0, 0.02))),
        ("1 euro 2 Hz b0.02, hold 1.5", dict(window=32, hold=1.5, euro=(2.0, 0.02))),
        ("1 euro 1 Hz b0.05, hold 2.0", dict(window=32, hold=2.0, euro=(1.0, 0.05))),
        ("1 euro 1 Hz b0.05, hold 2.5", dict(window=32, hold=2.5, euro=(1.0, 0.05), settle=16)),
        ("1 euro, hold 2.5, breakaway 4", dict(window=32, hold=2.5, euro=(1.0, 0.05), settle=16, breakaway=4.0)),
    ]
    if os.path.exists(FIRMWARE_TOOL):
        found.append(("firmware (C)", dict(firmware=FIRMWARE_TOOL)))
    return found


def run_wheel(name, raw, period_s, rest_from_s):
    raw = np.asarray(raw)
    cycles = len(raw)
    path = centered(raw)
    rest_from = int(rest_from_s / period_s)
    lines = [f"{name}: {cycles} cycles; fastest move {np.max(np.abs(np.gradient(path))) / (period_s * 1000):.1f} "
             f"counts per ms; parked from {rest_from_s} s",
             "  variant                       delay ms (median, p90)  rest/s (each phase)  sent"]
    for label, v in variants(1.0 / period_s):
        runs = []
        for skip in range(REPORT_EVERY):
            if "mvave" in v:
                r = replay_mvave(raw[skip:].tolist(), v["mvave"])
            elif "firmware" in v:
                r = replay_firmware(raw[skip:].tolist(), v["firmware"])
            else:
                pre = OneEuro(1.0 / period_s, *v["euro"]) if "euro" in v else None
                r = replay(raw[skip:].tolist(), v["window"], v["hold"], pre, v.get("settle"), v.get("breakaway"))
            runs.append([(c + skip, value) for c, value in r])
        lines.append(score(label, runs, path, cycles, period_s, rest_from))
    if rest_from < cycles:
        parked = raw[rest_from:]
        lines.append(f"  parked: standard deviation {parked.std():.2f} counts, range {int(parked.min())} to "
                     f"{int(parked.max())}")
    return "\n".join(lines)


def self_test():
    failures = []

    def check(ok, what):
        if not ok:
            failures.append(what)

    # A still wheel reports once, at its position.
    r = replay([500] * 400)
    check(r == [(15, 500.0)], f"still wheel: {r[:3]}")
    # A step up: the report trails by the hold while moving, then settles on the exact position.
    r = replay([500] * 100 + [600] * 200)
    check(r[-1][1] == 600.0, f"step settles at 600: {r[-1]}")
    check(any(abs(v - (600 - 2.5)) < 1e-9 for _, v in r), "step trails by the hold")
    check(len([c for c, _ in r if c > 250]) == 0, "nothing after settling")
    # The window sets the delay: half the window, in cycles, to reach the middle of a step.
    path = np.array([500.0] * 100 + [600.0] * 200)
    ramp = np.concatenate((np.full(100, 500.0), np.linspace(500, 600, 50), np.full(150, 600.0)))
    for window in (8, 32):
        out = held(replay(ramp.tolist(), window, 1.5), len(ramp))
        d = delays(ramp, out, 0.001, min_speed=0.5)
        check(len(d) and abs(np.median(d) - (window / 2 + 2)) < 4, f"window {window} delay {np.median(d)}")
    # Four samples per cycle: a 32-sample window spans 8 cycles.
    four = [[500] * 4] * 100 + [[600] * 4] * 100
    r = replay(four, 32, 1.5)
    first_move = [c for c, v in r if v > 500][0]
    check(100 <= first_move <= 102, f"x4 reacts within a cycle or two: {first_move}")
    # The 1-euro filter follows a step and is still at rest.
    f = OneEuro(826.0, 1.0, 0.005)
    ys = [f(500.0) for _ in range(100)] + [f(600.0) for _ in range(2000)]
    check(abs(ys[99] - 500) < 1e-9 and abs(ys[-1] - 600) < 0.5, "1 euro step")
    # M-VAVE's filter: one report for a still wheel, none for noise that crosses its position, and a step lands 32
    # samples after it starts.
    r = replay_mvave([500] * 32 + [501, 499] * 200)
    check(r == [(31, 500.0)], f"M-VAVE noise: {r[:3]}")
    r = replay_mvave([500] * 100 + [600] * 100)
    check(r == [(31, 500.0), (132, 600.0)], f"M-VAVE step: {r}")
    for f_ in failures:
        print("FAIL:", f_)
    print(f"self-test: {len(failures)} failure(s)")
    return 1 if failures else 0


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("capture", nargs="?")
    p.add_argument("--pitch-rest", type=float, default=0.0)
    p.add_argument("--mod-rest", type=float, default=0.0)
    p.add_argument("--self-test", action="store_true")
    a = p.parse_args()
    if a.self_test:
        return self_test()
    if not a.capture:
        p.error("give a capture file, or --self-test")
    with open(a.capture, encoding="utf-8-sig", errors="replace") as f:
        s = na.decode(na.read_rows(f))
    if not s.pitch:
        print("No samples found.")
        return 1
    if any(s.pads):
        print("This run streamed pads, not the wheels. Use tools\\pad-analyze.py for it.")
        return 1
    if s.reports and s.reports[-1][1] and s.reports[-1][4]:
        period_s = s.reports[-1][4] / 1000.0 / s.reports[-1][1]
    else:
        period_s = 0.00121
    print(run_wheel("Pitch wheel", s.pitch, period_s, a.pitch_rest))
    print(run_wheel("Mod wheel", s.mod, period_s, a.mod_rest))
    return 0


if __name__ == "__main__":
    sys.exit(main())
