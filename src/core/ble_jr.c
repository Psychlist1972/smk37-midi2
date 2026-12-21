// SPDX-License-Identifier: MIT
#include "ble_jr.h"
#include "ump_message.h"

void mu_jr_time_start(mu_jr_time *t, uint32_t hz, uint32_t counter)
{
    t->hz = hz;
    t->last = counter;
    t->remainder = 0;
    t->ticks = 0;
}

uint32_t mu_jr_time_now(mu_jr_time *t, uint32_t counter)
{
    if (t->hz == 0) return 0;

    const uint32_t elapsed = counter - t->last;
    t->last = counter;
    t->remainder += (uint64_t)elapsed * MU_JR_TICKS_PER_SECOND;
    const uint64_t whole = t->remainder / t->hz;
    t->remainder -= whole * t->hz;
    t->ticks += (uint32_t)whole;
    return t->ticks;
}

// (whole + 0.618) intervals, in microseconds, rounded to the nearest.
static uint64_t period_for(uint64_t whole, uint64_t interval_us)
{
    return ((whole * 1000u + 618u) * interval_us + 500u) / 1000u;
}

uint32_t mu_jr_clock_period_us(uint32_t interval_us)
{
    if (interval_us == 0) return MU_JR_UNKNOWN_INTERVAL_CLOCK_PERIOD_US;

    // The smallest whole number of intervals, at least 0, that with 0.618 of one more makes at least the minimum.
    const uint64_t interval = interval_us;
    const uint64_t minimum = (uint64_t)MU_JR_MINIMUM_CLOCK_PERIOD_US * 1000u;
    const uint64_t fraction = 618u * interval;
    uint64_t whole = minimum > fraction ? (minimum - fraction + 1000u * interval - 1u) / (1000u * interval) : 0;
    uint64_t period = period_for(whole, interval);

    // Only a connection interval far longer than BLE MIDI asks for gets here.
    while (period > MU_JR_MAXIMUM_CLOCK_SPACING_US && whole > 0)
    {
        whole--;
        period = period_for(whole, interval);
    }
    if (period > MU_JR_MAXIMUM_CLOCK_SPACING_US) return MU_JR_UNKNOWN_INTERVAL_CLOCK_PERIOD_US;
    return (uint32_t)period;
}

// Microseconds to JR ticks, rounded to the nearest.
static uint32_t ticks_for_us(uint64_t us)
{
    return (uint32_t)((us + MU_JR_MICROSECONDS_PER_TICK / 2) / MU_JR_MICROSECONDS_PER_TICK);
}

static uint32_t burst_time(const mu_jr_schedule *s, uint32_t index)
{
    const uint64_t scaled = (uint64_t)index * s->burst_numerator;
    const uint64_t divisor = (uint64_t)s->burst_denominator * MU_JR_MICROSECONDS_PER_TICK;
    return s->burst_start + (uint32_t)((scaled + divisor / 2) / divisor);
}

static uint32_t period_time(const mu_jr_schedule *s, uint32_t index)
{
    return s->period_start + ticks_for_us((uint64_t)index * s->period_us);
}

void mu_jr_schedule_start(mu_jr_schedule *s, uint32_t now, uint32_t interval_us)
{
    s->running = 1;
    s->burst_start = now;
    s->index = 0;
    s->period_us = mu_jr_clock_period_us(interval_us);

    // One interval and a twelfth apart, unless that is more than the most allowed between clocks.
    if (interval_us != 0 &&
        (uint64_t)interval_us * (MU_JR_STARTUP_BURST_CLOCKS + 1) <=
            (uint64_t)MU_JR_MAXIMUM_CLOCK_SPACING_US * MU_JR_STARTUP_BURST_CLOCKS)
    {
        s->burst_count = MU_JR_STARTUP_BURST_CLOCKS;
        s->burst_numerator = interval_us * (MU_JR_STARTUP_BURST_CLOCKS + 1);
        s->burst_denominator = MU_JR_STARTUP_BURST_CLOCKS;
    }
    else
    {
        s->burst_count = MU_JR_UNKNOWN_INTERVAL_BURST_CLOCKS;
        s->burst_numerator = MU_JR_UNKNOWN_INTERVAL_BURST_SPACING_US;
        s->burst_denominator = 1;
    }

    s->period_start = burst_time(s, s->burst_count - 1) + ticks_for_us(s->period_us);
}

void mu_jr_schedule_stop(mu_jr_schedule *s)
{
    s->running = 0;
}

uint32_t mu_jr_schedule_due(const mu_jr_schedule *s)
{
    return s->index < s->burst_count ? burst_time(s, s->index) : period_time(s, s->index - s->burst_count);
}

int mu_jr_schedule_is_due(const mu_jr_schedule *s, uint32_t now)
{
    return s->running && (int32_t)(now - mu_jr_schedule_due(s)) >= 0;
}

void mu_jr_schedule_advance(mu_jr_schedule *s, uint32_t now)
{
    s->index++;
    if (s->index < s->burst_count) return;

    // Behind by more than a period: the last clock time not still ahead goes at once, then the schedule carries on
    // from the grid. Times are worked out with period_time, from the exact period. Dividing by the period rounded to
    // whole ticks instead drifts off the grid as a connection runs, and after a stall it then either skips clocks
    // for longer than the most allowed between them or picks a time already past again and again.
    const uint32_t period_ticks = ticks_for_us(s->period_us);
    uint32_t slot = s->index - s->burst_count;
    if (period_ticks == 0 || (int32_t)(now - (period_time(s, slot) + period_ticks)) <= 0) return;

    // Whole periods since this slot give the answer to within one. The loops then find the last slot not ahead of now.
    const uint32_t last = UINT32_MAX - s->burst_count;
    const uint64_t late_us = (uint64_t)(now - period_time(s, slot)) * MU_JR_MICROSECONDS_PER_TICK;
    const uint64_t estimate = (uint64_t)slot + late_us / s->period_us;
    slot = estimate > last ? last : (uint32_t)estimate;
    while (slot < last && (int32_t)(now - period_time(s, slot + 1)) >= 0) slot++;
    while ((int32_t)(now - period_time(s, slot)) < 0) slot--;
    s->index = s->burst_count + slot;
}

int mu_jr_first_timestamp(const uint8_t *payload, size_t length, uint16_t *jr_time)
{
    size_t at = 0;
    while (at + 4 <= length)
    {
        const uint32_t word = ((uint32_t)payload[at] << 24) | ((uint32_t)payload[at + 1] << 16) |
                              ((uint32_t)payload[at + 2] << 8) | payload[at + 3];
        const size_t size = 4u * mu_ump_words_for_mt((uint8_t)(word >> 28));
        if (!size || at + size > length)
        {
            return 0;
        }
        if (mu_jr_is_timestamp(word))
        {
            *jr_time = (uint16_t)word;
            return 1;
        }
        at += size;
    }
    return 0;
}