// SPDX-License-Identifier: MIT
#include "app_config.h"
#include "system/includes.h"

#include "perf.h"

#define TIMER_RUN  (BIT(14) | BIT(3) | BIT(0))   // clear the pending flag, count the crystal with no prescaler, run
#define TIMER_MODE 0x3FFFu                       // the bits that say how the timer is set up, less the pending flags

perf_counter g_perf_scan, g_perf_adc, g_perf_soft, g_perf_control, g_perf_display;
volatile u32 g_perf_nested, g_perf_in_soft, g_perf_light_frames;

typedef struct {
    u32 last_ticks;
    u32 last_count;
    u64 ticks;
    u64 count;
} perf_sum;

// The report's window. Control task only.
static struct {
    u32 last_now;
    u64 ticks;
    perf_sum scan, adc, soft, control, display;
    u32 last_nested, last_frames;
    u64 nested, frames;
} g_window;

static u32 g_hz;
static u32 g_light_measured_hz, g_light_spi_hz, g_light_baud, g_light_bit_ns;

int perf_start(void)
{
    const int hz = clk_get("osc");
    const u32 mode = JL_TIMER5->CON & TIMER_MODE;

    // A timer that's running another way belongs to someone else. One running our way may be ours, from before a
    // reset that left the timers alone.
    if (((mode & BIT(0)) && mode != (TIMER_RUN & TIMER_MODE)) || hz < 1000000 || hz > 100000000) {
        return 0;
    }
    JL_TIMER5->CON = 0;
    JL_TIMER5->PRD = 0xFFFFFFFFu;
    JL_TIMER5->CNT = 0;
    JL_TIMER5->CON = TIMER_RUN;
    g_hz = (u32)hz;
    g_window.last_now = perf_now();
    return 1;
}

u32 perf_hz(void)
{
    return g_hz;
}

void perf_set_light_clock(u32 measured_hz, u32 spi_hz, u32 baud, u32 bit_ns)
{
    g_light_measured_hz = measured_hz;
    g_light_spi_hz = spi_hz;
    g_light_baud = baud;
    g_light_bit_ns = bit_ns;
}

static void fold(perf_sum *sum, const perf_counter *c)
{
    const u32 ticks = c->ticks;
    const u32 count = c->count;
    sum->ticks += (u32)(ticks - sum->last_ticks);
    sum->count += (u32)(count - sum->last_count);
    sum->last_ticks = ticks;
    sum->last_count = count;
}

void perf_fold(void)
{
    if (!g_hz) {
        return;
    }
    const u32 now = perf_now();
    g_window.ticks += (u32)(now - g_window.last_now);
    g_window.last_now = now;
    fold(&g_window.scan, &g_perf_scan);
    fold(&g_window.adc, &g_perf_adc);
    fold(&g_window.soft, &g_perf_soft);
    fold(&g_window.control, &g_perf_control);
    fold(&g_window.display, &g_perf_display);

    const u32 nested = g_perf_nested;
    g_window.nested += (u32)(nested - g_window.last_nested);
    g_window.last_nested = nested;
    const u32 frames = g_perf_light_frames;
    g_window.frames += (u32)(frames - g_window.last_frames);
    g_window.last_frames = frames;
}

static u32 clamp32(u64 value)
{
    return value > 0xFFFFFFFFu ? 0xFFFFFFFFu : (u32)value;
}

static u32 to_us(u64 ticks)
{
    return clamp32(ticks * 1000000u / g_hz);
}

// The peak since it was last taken. An interrupt that sets a new peak between the read and the reset is lost, which
// is rare and only costs one sample.
static u32 take_peak_ns(perf_counter *c)
{
    const u32 peak = c->peak;
    c->peak = 0;
    return clamp32((u64)peak * 1000000000u / g_hz);
}

static void restart(perf_sum *sum)
{
    sum->ticks = 0;
    sum->count = 0;
}

void perf_report(u32 values[SMK37_LOAD_FIELDS])
{
    memset(values, 0, SMK37_LOAD_FIELDS * sizeof values[0]);
    if (g_hz) {
        perf_fold();
        values[SMK37_LOAD_WINDOW_MS] = clamp32(g_window.ticks * 1000u / g_hz);
        values[SMK37_LOAD_SCAN_US] = to_us(g_window.scan.ticks);
        values[SMK37_LOAD_SCAN_PEAK_NS] = take_peak_ns(&g_perf_scan);
        values[SMK37_LOAD_SCAN_COUNT] = clamp32(g_window.scan.count);
        values[SMK37_LOAD_ADC_US] = to_us(g_window.adc.ticks);
        values[SMK37_LOAD_ADC_PEAK_NS] = take_peak_ns(&g_perf_adc);
        values[SMK37_LOAD_ADC_COUNT] = clamp32(g_window.adc.count);
        values[SMK37_LOAD_SOFT_US] = to_us(g_window.soft.ticks);
        values[SMK37_LOAD_SOFT_PEAK_NS] = take_peak_ns(&g_perf_soft);
        values[SMK37_LOAD_SOFT_COUNT] = clamp32(g_window.soft.count);
        values[SMK37_LOAD_NESTED_US] = to_us(g_window.nested);
        values[SMK37_LOAD_CONTROL_US] = to_us(g_window.control.ticks);
        values[SMK37_LOAD_CONTROL_PEAK_NS] = take_peak_ns(&g_perf_control);
        values[SMK37_LOAD_DISPLAY_US] = to_us(g_window.display.ticks);
        values[SMK37_LOAD_DISPLAY_PEAK_NS] = take_peak_ns(&g_perf_display);
        values[SMK37_LOAD_LIGHT_FRAMES] = clamp32(g_window.frames);

        g_window.ticks = 0;
        restart(&g_window.scan);
        restart(&g_window.adc);
        restart(&g_window.soft);
        restart(&g_window.control);
        restart(&g_window.display);
        g_window.nested = 0;
        g_window.frames = 0;
    }
    values[SMK37_LOAD_SYS_KHZ] = (u32)clk_get("sys") / 1000u;
    values[SMK37_LOAD_TIMER_KHZ] = g_hz / 1000u;
    values[SMK37_LOAD_SPI_MEASURED_KHZ] = g_light_measured_hz / 1000u;
    values[SMK37_LOAD_SPI_KHZ] = g_light_spi_hz / 1000u;
    values[SMK37_LOAD_LIGHT_BAUD] = g_light_baud;
    values[SMK37_LOAD_LIGHT_BIT_NS] = g_light_bit_ns;
}
