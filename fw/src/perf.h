// SPDX-License-Identifier: MIT
// The load meter. TIMER5 counts the crystal, and the scan interrupts, the control task and the display task time
// themselves with it. The control task gathers the counts and answers the host's load report request
// (core/load_report.h).
//
// M-VAVE's firmware keeps its own timing statistics on TIMER4. In our image, the SDK's system timer is TIMER1, its
// low-power code touches TIMER0, and its microsecond timer service (system/timer.h) runs on TIMER4, which the Bluetooth
// image uses to time its JR Clocks. Nothing else uses TIMER5.
#ifndef SMK37_PERF_H
#define SMK37_PERF_H

#include "typedef.h"
#include "asm/includes.h"

#include "core/load_report.h"

// One thing being timed, in timer ticks. Only its own code writes it, and the control task reads it. The totals wrap,
// and the control task folds them into wider ones often enough that they can't wrap twice between looks.
typedef struct {
    volatile u32 ticks;
    volatile u32 count;
    volatile u32 peak;
} perf_counter;

extern perf_counter g_perf_scan, g_perf_adc, g_perf_soft, g_perf_control, g_perf_display;
extern volatile u32 g_perf_nested;        // scan and ADC interrupt ticks spent inside the soft interrupt
extern volatile u32 g_perf_in_soft;       // 1 while the soft interrupt runs
extern volatile u32 g_perf_light_frames;  // frames sent to the pad lights

// Starts TIMER5 counting the crystal. Call once, before the display starts, which times the SPI port with it. Returns
// 0 and leaves the timer alone when something else is already running it. Then every time this meter takes means
// nothing, and the pad lights stay off.
int perf_start(void);

// The timer's rate in Hz, or 0 when perf_start didn't get it.
u32 perf_hz(void);

// The timer's count. It wraps about every three minutes, so only differences of two counts, taken as u32, mean
// anything.
static inline __attribute__((always_inline)) u32 perf_now(void)
{
    return JL_TIMER5->CNT;
}

// Adds the time since start to c. Inline, so the interrupts that use it still run only RAM code.
static inline __attribute__((always_inline)) u32 perf_count(perf_counter *c, u32 start)
{
    const u32 ticks = JL_TIMER5->CNT - start;
    c->ticks += ticks;
    c->count++;
    if (ticks > c->peak) {
        c->peak = ticks;
    }
    return ticks;
}

// The same, for an interrupt that can interrupt the soft interrupt.
static inline __attribute__((always_inline)) void perf_count_nesting(perf_counter *c, u32 start)
{
    const u32 ticks = perf_count(c, start);
    if (g_perf_in_soft) {
        g_perf_nested += ticks;
    }
}

// The pad lights' SPI clock, found at start-up, for the report. See core/load_report.h.
void perf_set_light_clock(u32 measured_hz, u32 spi_hz, u32 baud, u32 bit_ns);

// Folds the counters into the report's window. The control task calls it about once per tick.
void perf_fold(void);

// Fills values for the window since the last report, or since power-on, then starts a new window. Control task only.
void perf_report(u32 values[SMK37_LOAD_FIELDS]);

#endif
