/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Copyright (c) 2026 珠海笙科智能科技有限公司 (M-VAVE).
 * Modified for this firmware in 2026. See THIRD_PARTY_NOTICES.md.
 *
 * Derived from app/board/scan.c in M-VAVE's SMK-37 Open (GPL-3.0-only with the GPL-3.0 linking exception). The
 * pin, register and interrupt wiring is M-VAVE's, ported from their firmware's own driver layer to JieLi's AC79
 * SDK. The decisions about what the inputs mean are in the portable scan engine (src/core/smk37_scan.c).
 *
 * How it works: four chained 74HC595 shift registers drive the 16 scan lines, the LED commons and the select lines
 * of the analog multiplexers. SPI2 sends one 32-bit word per scan line by DMA, and its end-of-transfer interrupt
 * reads the 8 sense inputs for the line that was just driven, then sends the next word. After the 16th line the
 * whole matrix is processed in a lower-priority soft interrupt. The same interrupt paces the ADC: a few ticks
 * after a multiplexer input is selected, one conversion starts, and its interrupt feeds the engine.
 *
 * Not ported: the LED matrix, the battery and reference readings, and the TIMER4 timing statistics. The interrupts
 * time themselves on TIMER5 instead, for the load report (perf.h).
 */
#include "app_config.h"
#include "system/includes.h"
#include "os/os_api.h"
#include "device/includes.h"
#include "asm/includes.h"
#include "irq.h"
#include "gpio.h"

#include "perf.h"
#include "scan_hw.h"
#include "core/smk37_scan.h"

#define SCAN_LINES        16
#define FAST_ADC_COUNT    18   /* 16 pads, then the two wheels */
#define SLOW_ADC_COUNT    5    /* 4 faders, then the pedal */
#define RING_SIZE         256

#define SCAN_SOFT_BIT     BIT(2)
#define CORE_ILAT_SET     (*(volatile u32 *)0x1eef1a0U)
#define CORE_ILAT_CLR     (*(volatile u32 *)0x1eef1a4U)

static const u32 io_in_tab[8] = {
    IO_PORTH_06, IO_PORTH_08, IO_PORTH_09,                              /* buttons and encoders */
    IO_PORTA_02, IO_PORTA_05, IO_PORTA_06, IO_PORTA_07, IO_PORTA_09,    /* keys */
};

/* Which scan line is low on each of the 16 transfers. The upper bits drive the LED commons and the multiplexers. */
static const u32 scan_line_word[SCAN_LINES] = {
    ~BIT(24), ~BIT(25), ~BIT(26), ~BIT(27), ~BIT(28), ~BIT(29), ~BIT(30), ~BIT(31),
    ~BIT(16), ~BIT(17), ~BIT(18), ~BIT(19), ~BIT(20), ~BIT(21), ~BIT(22), ~BIT(23)
};

/* The analog multiplexers' common outputs, one ADC channel each. Pads 0 to 7, pads 8 to 15, then faders, wheels
 * and the pedal. */
static const u32 mux_adc_channel[3] = {AD_CH_PA08, AD_CH_PC09, AD_CH_PA10};

/* Pad and fader multiplexer inputs, in the order the engine's ids are numbered. */
static const u8 pad_map[SMK37_PAD_COUNT] = {1, 2, 3, 0, 4, 7, 5, 6, 9, 10, 11, 8, 12, 15, 13, 14};
static const u8 fader_map[SMK37_FADER_COUNT] = {1, 2, 3, 0};

static smk37_scan g_scan;

/* ---- the event queue between the interrupts and the control task ---- */

static u32 ring[RING_SIZE];
static volatile unsigned ring_wr, ring_rd, ring_overflow;
static OS_SEM g_wake;

static SMK37_HOT_CODE void ring_push(void *context, u32 message)
{
    (void)context;
    unsigned flags;
    int wake = 0;
    local_irq_save(flags);
    const unsigned next = (ring_wr + 1) & (RING_SIZE - 1);
    if (next == ring_rd) {
        ring_overflow = 1;
    } else {
        wake = ring_wr == ring_rd;
        ring[ring_wr] = message;
        __atomic_signal_fence(__ATOMIC_SEQ_CST);
        ring_wr = next;
    }
    local_irq_restore(flags);
    if (wake) {
        os_sem_post(&g_wake);
    }
}

int smk37_hw_pop(u32 *message)
{
    unsigned flags;
    int have = 0;
    local_irq_save(flags);
    if (ring_rd != ring_wr) {
        *message = ring[ring_rd];
        ring_rd = (ring_rd + 1) & (RING_SIZE - 1);
        have = 1;
    }
    local_irq_restore(flags);
    return have;
}

int smk37_hw_take_overflow(void)
{
    unsigned flags;
    int overflowed;
    local_irq_save(flags);
    overflowed = ring_overflow;
    if (overflowed) {
        ring_rd = ring_wr;
        ring_overflow = 0;
    }
    local_irq_restore(flags);
    return overflowed;
}

void smk37_hw_wait(int timeout_ticks)
{
    os_sem_pend(&g_wake, timeout_ticks);
}

void smk37_hw_wake(void)
{
    os_sem_post(&g_wake);
}

void smk37_hw_poll(void)
{
    /* The poll reads counters the interrupts are changing, so it runs with them off. It is short. */
    unsigned flags;
    local_irq_save(flags);
    smk37_scan_poll(&g_scan);
    local_irq_restore(flags);
}

/* ---- the scan interrupts ---- */

static u8 scan_inbuf[2][SCAN_LINES];
static u8 ioscan, io_inid;
static u8 *volatile io_inbuf_cur = scan_inbuf[0];
static u32 scandat;
static u32 mux_select = 0xffffffffU;

static volatile u8 adc_sta;
static volatile u32 adc_channel;
static u8 fast_index, slow_index;

/* ---- raw samples, for the noise measurement: the two wheels, or two pads ----
 * One writer (the ADC interrupt) and one reader (the control task), which may be on different cores, so each index
 * has one owner and csync orders the data before the index that publishes it. csync is an instruction, so the
 * interrupt still runs only RAM code. */

#define NOISE_RING_SIZE   512

static u32 noise_ring[NOISE_RING_SIZE];
static volatile unsigned noise_wr, noise_rd;
static volatile u8 noise_on, noise_pads, noise_first_pad, noise_second_pad;
static volatile u32 noise_pairs, noise_lost;
static u16 noise_pitch;
/* Every pad's latest sample, kept every cycle so the first pair of a run is never stale. The pads come before the
 * wheels in each cycle, so a pair always holds the two pads' samples from the same cycle. */
static u16 noise_pad_value[SMK37_PAD_COUNT];

static SMK37_HOT_CODE void noise_pad(unsigned pad, u16 value)
{
    if (pad < SMK37_PAD_COUNT) {
        noise_pad_value[pad] = value;
    }
}

static SMK37_HOT_CODE void noise_sample(unsigned wheel, u16 value)
{
    if (wheel == 0) {
        noise_pitch = value;   // every cycle, so the first pair of a run is never stale
        return;
    }
    if (!noise_on) {
        return;
    }
    noise_pairs++;
    const unsigned wr = noise_wr;
    const unsigned next = (wr + 1) & (NOISE_RING_SIZE - 1);
    if (next == noise_rd) {
        noise_lost++;
        return;
    }
    noise_ring[wr] = noise_pads
        ? (u32)noise_pad_value[noise_first_pad] | ((u32)noise_pad_value[noise_second_pad] << 16)
        : (u32)noise_pitch | ((u32)value << 16);
    __asm__ volatile("csync" ::: "memory");
    noise_wr = next;
}

void smk37_hw_noise_start(int pads, unsigned first_pad, unsigned second_pad)
{
    noise_on = 0;
    __asm__ volatile("csync" ::: "memory");
    noise_rd = noise_wr;
    noise_pairs = 0;
    noise_lost = 0;
    noise_pads = (u8)(pads != 0);
    noise_first_pad = (u8)(first_pad < SMK37_PAD_COUNT ? first_pad : 0);
    noise_second_pad = (u8)(second_pad < SMK37_PAD_COUNT ? second_pad : 0);
    __asm__ volatile("csync" ::: "memory");
    noise_on = 1;
}

void smk37_hw_noise_stop(void)
{
    noise_on = 0;
    __asm__ volatile("csync" ::: "memory");
}

int smk37_hw_noise_pop(u32 *pair)
{
    const unsigned rd = noise_rd;
    if (rd == noise_wr) {
        return 0;
    }
    __asm__ volatile("csync" ::: "memory");
    *pair = noise_ring[rd];
    __asm__ volatile("csync" ::: "memory");
    noise_rd = (rd + 1) & (NOISE_RING_SIZE - 1);
    return 1;
}

u32 smk37_hw_noise_pairs(void)
{
    return noise_pairs;
}

u32 smk37_hw_noise_lost(void)
{
    return noise_lost;
}

static SMK37_HOT_CODE void smk_adc_start(u32 channel)
{
    JL_ADC->CON = 5U | (4U << 12) | BIT(3) | BIT(5) | BIT(6) | ((channel & 15) << 8);
    JL_ADC->CON |= BIT(4);
    JL_ADC->CON |= BIT(6);
}

/* Selects a multiplexer input and arms the conversion. The scan interrupt starts it two ticks later. */
static SMK37_HOT_CODE void adc_prepare(u8 input, u32 channel)
{
    mux_select = 0xffffffc7U | ((u32)(input & 7) << 3);
    adc_channel = channel;
    adc_sta = 1;
}

static SMK37_HOT_CODE void adc_complete(u16 result)
{
    if (fast_index < FAST_ADC_COUNT) {
        if (fast_index < 16) {
            smk37_scan_pad_sample(&g_scan, pad_map[fast_index], result);
            noise_pad(pad_map[fast_index], result);
        } else {
            smk37_scan_wheel_sample(&g_scan, fast_index - 16, result);
            noise_sample(fast_index - 16u, result);
        }
        fast_index++;
    } else {
        if (slow_index < SMK37_FADER_COUNT) {
            smk37_scan_fader_sample(&g_scan, fader_map[slow_index], result);
        } else {
            smk37_scan_pedal_sample(&g_scan, result);
        }
        if (++slow_index == SLOW_ADC_COUNT) {
            slow_index = 0;
        }
        fast_index = 0;
    }

    if (fast_index < FAST_ADC_COUNT) {
        if (fast_index < 16) {
            adc_prepare(fast_index, mux_adc_channel[fast_index >> 3]);
        } else {
            adc_prepare(fast_index - 12, mux_adc_channel[2]);
        }
    } else if (slow_index < SMK37_FADER_COUNT) {
        adc_prepare(slow_index, mux_adc_channel[2]);
    } else {
        adc_prepare(slow_index + 2, mux_adc_channel[2]);
    }
}

___interrupt static SMK37_HOT_CODE void adc_isr(void)
{
    const u32 start = perf_now();
    const u32 con = JL_ADC->CON;
    if (con & BIT(7)) {
        const u16 result = (u16)JL_ADC->RES;
        JL_ADC->CON = BIT(6);
        JL_ADC->CON = 0;
        adc_complete(result);
    }
    perf_count_nesting(&g_perf_adc, start);
}

___interrupt static SMK37_HOT_CODE void scan_isr(void)
{
    const u32 start = perf_now();
    if (adc_sta < 4 && adc_sta) {
        if (adc_sta == 3) {
            smk_adc_start(adc_channel);
        }
        adc_sta++;
    }

    JL_SPI2->CON |= BIT(14);
    const u32 port_h = JL_PORTH->IN, port_a = JL_PORTA->IN;
    scan_inbuf[io_inid][ioscan] = (u8)(((port_h & 0x300) >> 2) | ((port_h & 0x40) >> 1) |
                                       ((port_a & 0x200) >> 5) | ((port_a & 0xe0) >> 4) | ((port_a & 0x4) >> 2));
    JL_PORTA->OUT |= BIT(1);   /* latch the shift registers: the word sent last time takes effect */
    if (++ioscan >= SCAN_LINES) {
        ioscan = 0;
    }
    scandat = scan_line_word[ioscan] & mux_select;
    JL_SPI2->ADR = (u32)&scandat;
    JL_SPI2->CNT = 4;
    JL_PORTA->OUT &= ~BIT(1);
    if (ioscan == 0) {
        /* All 16 lines are in. Hand this set to the soft interrupt and fill the other one next. */
        io_inbuf_cur = scan_inbuf[io_inid];
        io_inid = !io_inid;
        CORE_ILAT_SET = SCAN_SOFT_BIT;
    }
    perf_count_nesting(&g_perf_scan, start);
}

___interrupt static SMK37_HOT_CODE void scan_soft_isr(void)
{
    const u32 start = perf_now();
    g_perf_in_soft = 1;
    CORE_ILAT_CLR = SCAN_SOFT_BIT;
    smk37_scan_pass(&g_scan, io_inbuf_cur);
    g_perf_in_soft = 0;
    perf_count(&g_perf_soft, start);
}

/* ---- start-up ---- */

static void spi_io_init(u32 io)
{
    gpio_set_direction(io, 0);
    gpio_set_die(io, 1);
    gpio_set_pull_up(io, 0);
    gpio_set_pull_down(io, 0);
}

static void in_io_init(u32 io)
{
    gpio_set_die(io, 1);
    gpio_direction_input(io);
    gpio_set_pull_up(io, 1);
    gpio_set_pull_down(io, 0);
}

static void adc_io_init(u32 io)
{
    gpio_set_die(io, 0);
    gpio_set_direction(io, 1);
    gpio_set_pull_down(io, 0);
    gpio_set_pull_up(io, 0);
}

void smk37_hw_start(void)
{
    os_sem_create(&g_wake, 0);
    smk37_scan_init(&g_scan, ring_push, NULL);
    memset(scan_inbuf, 0xFF, sizeof scan_inbuf);

    for (unsigned i = 0; i < sizeof io_in_tab / sizeof io_in_tab[0]; i++) {
        in_io_init(io_in_tab[i]);
    }
    adc_io_init(IO_PORTC_09);
    adc_io_init(IO_PORTA_08);
    adc_io_init(IO_PORTA_10);

    JL_ADC->CON = 0;
    request_irq(IRQ_SARADC_IDX, 5, adc_isr, 0);
    adc_prepare(0, mux_adc_channel[0]);

    JL_IOMAP->CON1 &= ~BIT(16);
    JL_IOMAP->CON1 |= BIT(17);   /* SPI2 on its alternate pins */
    gpio_direction_output(IO_PORTA_01, 0);   /* shift register latch */
    spi_io_init(IO_PORTA_03);                /* clock */
    spi_io_init(IO_PORTA_04);                /* data */

    request_irq(IRQ_SPI2_IDX, 5, scan_isr, 0);
    JL_SPI2->CON = BIT(5) | BIT(14) | BIT(13);   /* update on the rising edge | clear the flag | interrupt on */
    JL_SPI2->BAUD = 5;
    request_irq(IRQ_SOFT2_IDX, 4, scan_soft_isr, 0);

    scandat = scan_line_word[ioscan] | 0xffff;
    JL_SPI2->ADR = (u32)&scandat;
    JL_SPI2->CNT = 4;
    JL_SPI2->CON |= BIT(0);
    gpio_direction_output(IO_PORTA_00, 0);   /* output enable for the shift registers: data starts to flow */
}
