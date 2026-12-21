// SPDX-License-Identifier: MIT
// Jitter Reduction (JR) for a BLE MIDI 2.0 sender: the JR Clock and JR Timestamp messages of the UMP specification
// (M2-104-UM v1.1.2, section 7.2.2), the sender's JR time, and when to send JR Clocks.
//
// JR time is a count of 1/31250 second ticks (32 microseconds). The messages carry its low 16 bits, which wrap every
// 2.09712 seconds. Here it is kept as a 32-bit count, which wraps every 38 hours; compare times by the signed
// difference.
//
// When to send JR Clocks, adapted from Windows MIDI Services (MIT License, Copyright (c) Microsoft Corporation; see
// THIRD_PARTY_NOTICES.md):
//   - a startup burst whenever JR starts and whenever the connection interval changes: with the interval known, 12
//     clocks one interval and a twelfth apart, so they land at 12 evenly spread points in the interval; with it
//     unknown, 16 clocks 8 ms apart,
//   - then one clock every whole number of intervals plus 0.618 of one, the smallest such period of at least 75 ms,
//     so each clock lands somewhere new in the interval; 97 ms when the interval is unknown,
//   - never more than 100 ms between clocks (the UMP specification allows 250 ms).
// The receiver estimates the offset between the two clocks from the clock that waited least for its connection event,
// so clocks spread across the interval give it a good estimate quickly.
// Portable C99, no allocation.
#ifndef MU_BLE_JR_H
#define MU_BLE_JR_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MU_JR_TICKS_PER_SECOND 31250u
#define MU_JR_MICROSECONDS_PER_TICK 32u

#define MU_JR_MAXIMUM_CLOCK_SPACING_US 100000u
#define MU_JR_STARTUP_BURST_CLOCKS 12u
#define MU_JR_UNKNOWN_INTERVAL_BURST_CLOCKS 16u
#define MU_JR_UNKNOWN_INTERVAL_BURST_SPACING_US 8000u
#define MU_JR_MINIMUM_CLOCK_PERIOD_US 75000u
#define MU_JR_UNKNOWN_INTERVAL_CLOCK_PERIOD_US 97000u

// Utility messages (message type 0x0, one word): status 0x1 is JR Clock, 0x2 is JR Timestamp. Group bits are 0.
static inline uint32_t mu_jr_clock(uint16_t jr_time) { return 0x00100000u | jr_time; }
static inline uint32_t mu_jr_timestamp(uint16_t jr_time) { return 0x00200000u | jr_time; }
static inline int mu_jr_is_clock(uint32_t word0) { return (word0 & 0xF0F00000u) == 0x00100000u; }
static inline int mu_jr_is_timestamp(uint32_t word0) { return (word0 & 0xF0F00000u) == 0x00200000u; }

// ---- JR time from a free-running counter ---------------------------------------------------------------------------

typedef struct
{
    uint32_t hz;          // counter ticks per second; 0 when there is no counter
    uint32_t last;        // the counter at the last reading
    uint64_t remainder;   // counter ticks, times 31250, not yet a whole JR tick
    uint32_t ticks;       // JR time
} mu_jr_time;

// Starts JR time at 0 from a 32-bit counter that runs at hz and wraps at 2^32. counter is its value now.
void mu_jr_time_start(mu_jr_time *t, uint32_t hz, uint32_t counter);

// JR time now, from the counter's value now. It never goes backward and loses nothing to rounding, as long as it is
// read at least once per wrap of the counter (179 seconds at 24 MHz). Time that passes unread for longer is lost.
// Always 0 when hz is 0.
uint32_t mu_jr_time_now(mu_jr_time *t, uint32_t counter);

// ---- When to send JR Clocks -----------------------------------------------------------------------------------------

// The period between JR Clocks after the startup burst, for a connection interval in microseconds (0 when unknown).
uint32_t mu_jr_clock_period_us(uint32_t interval_us);

typedef struct
{
    uint8_t running;
    uint32_t burst_start;       // JR time of the first clock of the burst
    uint32_t period_start;      // JR time of the first clock after it
    uint32_t index;             // clocks sent since the burst started, counting skipped ones
    uint32_t burst_count;
    uint32_t burst_numerator;   // the burst spacing in microseconds is burst_numerator / burst_denominator
    uint32_t burst_denominator;
    uint32_t period_us;
} mu_jr_schedule;

// Starts the burst at now (JR time), for a connection interval in microseconds (0 when unknown). The first clock is
// due at once.
void mu_jr_schedule_start(mu_jr_schedule *s, uint32_t now, uint32_t interval_us);

void mu_jr_schedule_stop(mu_jr_schedule *s);

// The JR time the next clock is due. Every due time is worked out from the start, so rounding never adds up.
uint32_t mu_jr_schedule_due(const mu_jr_schedule *s);

// Whether a clock is due at now. Never when the schedule is stopped.
int mu_jr_schedule_is_due(const mu_jr_schedule *s, uint32_t now);

// After the clock that was due has been sent, at now. A sender that has fallen more than a period behind after the
// burst carries on from the next time still ahead, on the same grid, rather than sending the ones it missed in a rush.
void mu_jr_schedule_advance(mu_jr_schedule *s, uint32_t now);

// The first JR Timestamp in a UMP notification (big-endian words, message by message), which is the oldest message's
// time. Returns 1 and sets *jr_time, or 0 when there is none or the payload ends inside a message.
int mu_jr_first_timestamp(const uint8_t *payload, size_t length, uint16_t *jr_time);
#ifdef __cplusplus
}
#endif

#endif
