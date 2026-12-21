// SPDX-License-Identifier: MIT
// The development reset report: what the chip said about its last reset, and how long it has run since.
#ifndef SMK37_DIAG_H
#define SMK37_DIAG_H

#include "typedef.h"

// Reads the reset reason and the raw reset source registers. Call once, first thing in app_main.
void diag_capture(void);

// Counted for the report: the cable check seeing a host, and deciding it has gone.
void diag_note_usb_start(void);
void diag_note_usb_stop(void);

// Writes the report (core/diag_report.h) to words. Returns the word count, or 0 when capacity is too small.
u32 diag_report(u32 *words, u32 capacity);

#endif
