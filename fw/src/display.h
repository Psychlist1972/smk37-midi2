/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Copyright (c) 2026 珠海笙科智能科技有限公司 (M-VAVE).
 * Modified for this firmware in 2026. See display.c and THIRD_PARTY_NOTICES.md.
 *
 * The SMK-37 Pro's 240 x 240 color display: how the keyboard is connected, "MIDI 2.0" under it, the keyboard's octave
 * under that, and the program browser's text at the bottom. It also drives the pads' RGB lights, which share its SPI
 * port. */
#ifndef SMK37_DISPLAY_H
#define SMK37_DISPLAY_H

#include "typedef.h"

/* Sets up the display's pins and SPI port at once, measures the port's clock for the pads' lights and turns them
 * off, then starts a low-priority task that turns the panel on and draws. Call once, after perf_start (perf.h) and
 * before the scan starts: both this and the scan change the same pin-routing register. */
void display_start(void);

/* Shows the keyboard's octave shift. Any task may call it. Only the latest value is drawn. */
void display_set_octave(int octave);

/* How the keyboard is connected to a host. */
enum { DISPLAY_LINK_NONE = 0, DISPLAY_LINK_USB = 1, DISPLAY_LINK_BLUETOOTH = 2 };

/* Shows how the keyboard is connected, above "MIDI 2.0": "USB" in purple, "BLUETOOTH" in light blue, or nothing. Any
 * task may call it. Only the latest value is drawn. */
void display_set_link(int link);

/* Characters in one line of the program browser's text. */
#define DISPLAY_LINE_CHARS 20

/* Shows the program browser's status line, and a program's title over two lines, under the octave. Each is cut to
 * DISPLAY_LINE_CHARS characters; empty strings or NULL clear them. Any task may call it. Only the latest text is
 * drawn. */
void display_set_program(const char *status, const char *line1, const char *line2);

/* Passes a scan event (core/smk37_scan.h) to the pads' lights: a pad's hit lights it in a color for its velocity, its
 * pressure brightens it while it's held, and its release fades it out (core/pad_lights.h). Other events are ignored.
 * Control task only. */
void display_light_event(u32 event);

/* Lets every pad's light fade, for when scan events were lost and a release may be among them. Control task only. */
void display_lights_release_all(void);

#endif
