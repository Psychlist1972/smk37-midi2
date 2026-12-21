/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Copyright (c) 2026 珠海笙科智能科技有限公司 (M-VAVE).
 * Modified for this firmware in 2026. See scan_hw.c and THIRD_PARTY_NOTICES.md.
 *
 * Hardware layer for the SMK-37 Pro scan: the key, button and encoder matrix, the pad, fader, wheel and pedal ADC
 * inputs, and the events they produce. */
#ifndef SMK37_SCAN_HW_H
#define SMK37_SCAN_HW_H

#include "typedef.h"

/* Starts the scan interrupts. Call once, after the operating system is running. */
void smk37_hw_start(void);

/* Slow work for the task that owns the events: encoder steps, button debounce, pedal changes. About every 10 ms. */
void smk37_hw_poll(void);

/* Takes the oldest event, if there is one. Returns 1 when message was written. Task context only. */
int smk37_hw_pop(u32 *message);

/* Returns 1 once after the event queue overflowed, and clears it. The caller should release every held note. */
int smk37_hw_take_overflow(void);

/* Blocks until an event is queued, or until timeout_ticks of 10 ms have passed. */
void smk37_hw_wait(int timeout_ticks);

/* Ends smk37_hw_wait early, for other work for the same task. Task context only. */
void smk37_hw_wake(void);

/* Raw samples, for measuring noise (core/wheel_noise.h). While on, every ADC cycle adds one pair: the pitch wheel's
 * 10-bit sample in bits 9..0 and the modulation wheel's in bits 25..16, or with pads set, the first pad's and the
 * second pad's (pad ids 0 to 15, as the scan engine numbers them). Start empties the buffer and clears the lost
 * count. Task context only; one task at a time. */
void smk37_hw_noise_start(int pads, unsigned first_pad, unsigned second_pad);
void smk37_hw_noise_stop(void);
int smk37_hw_noise_pop(u32 *pair);
/* Pairs sampled since the start, and the ones that were lost because the buffer was full. */
u32 smk37_hw_noise_pairs(void);
u32 smk37_hw_noise_lost(void);

#endif
