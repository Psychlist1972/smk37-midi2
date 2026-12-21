/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Copyright (c) 2026 珠海笙科智能科技有限公司 (M-VAVE).
 * Modified for this firmware in 2026. See THIRD_PARTY_NOTICES.md.
 *
 * Portable scan engine for the M-VAVE SMK-37 Pro: the key contact timing, encoder, button, pad, fader, wheel and
 * pedal logic, with no hardware access. The device layer feeds it the matrix lines and ADC samples, and it reports
 * events through a sink function.
 *
 * Derived from app/board/scan.c in M-VAVE's SMK-37 Open (https://github.com/m-vave/smk37_open), which is GPL-3.0-only
 * with the GPL-3.0 linking exception. The hardware access is not part of it, and three parts of the logic differ:
 * - Pad hits are found from the shape of a hit measured on a Pro. M-VAVE's code waits for a reading over 300 that
 *   rises across a window of samples, which misses fast hits.
 * - The pad velocity table is stretched at the top, so hard hits don't all play at full velocity.
 * - The wheels use a 1-euro filter (Casiez, Roussel and Vogel, CHI 2012) reported in fractions of a count. M-VAVE's
 *   code reports whole counts after 32 samples in a row move the same way.
 *
 * C99, no allocation, no globals.
 */
#ifndef MU_SMK37_SCAN_H
#define MU_SMK37_SCAN_H

#include <stddef.h>
#include <stdint.h>

/* A firmware build can put its interrupt-time code in RAM by providing smk37_hot.h, which defines SMK37_HOT_CODE.
 * Everywhere else it is empty. */
#if defined(__has_include)
#if __has_include("smk37_hot.h")
#include "smk37_hot.h"
#endif
#endif
#ifndef SMK37_HOT_CODE
#define SMK37_HOT_CODE
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define SMK37_KEY_COUNT      37
#define SMK37_ENCODER_COUNT  8
#define SMK37_BUTTON_COUNT   18
#define SMK37_PAD_COUNT      16
#define SMK37_FADER_COUNT    4
#define SMK37_WHEEL_COUNT    2
#define SMK37_LINE_COUNT     16

/* The kind byte of an event, in the same order M-VAVE uses. */
enum
{
    SMK37_EV_BUTTON,     /* id 0..17, value 1 = down, 0 = up */
    SMK37_EV_KEY,        /* id 0..36 left to right, value 1..1023 = velocity, 0 = released */
    SMK37_EV_PRESSURE,   /* id 0..15, value 0..1023 = averaged pad pressure */
    SMK37_EV_PAD,        /* id 0..15, value 1..1023 = velocity, 0 = released */
    SMK37_EV_ENCODER,    /* id 0..7, value = signed 16-bit step count */
    SMK37_EV_COMBINATION,
    SMK37_EV_PEDAL,      /* id 0, value 0..1023 */
    SMK37_EV_FADER       /* id 0..3, value 0..1023; id 4..5 = pitch and modulation wheel, averaged ADC counts in
                            1/SMK37_WHEEL_SCALE counts, 0..SMK37_WHEEL_MAX */
};

/* A wheel's reading is in 1/SMK37_WHEEL_SCALE ADC counts. */
#define SMK37_WHEEL_SCALE  32
#define SMK37_WHEEL_MAX    (1023 * SMK37_WHEEL_SCALE)

#define SMK37_EVENT(kind, id, value) \
    (((uint32_t)(kind) << 24) | ((uint32_t)(id) << 16) | (uint16_t)(value))
#define SMK37_EVENT_KIND(message)  ((uint8_t)((message) >> 24))
#define SMK37_EVENT_ID(message)    ((uint8_t)(((message) >> 16) & 0xFF))
#define SMK37_EVENT_VALUE(message) ((uint16_t)((message) & 0xFFFF))

typedef void (*smk37_event_sink)(void *context, uint32_t message);

/* Piecewise-linear calibration anchors: five rising points. */
typedef struct
{
    uint16_t key[SMK37_KEY_COUNT][5];
    uint16_t pad[SMK37_PAD_COUNT][5];
    uint16_t pedal[5];
} smk37_calibration;

typedef struct
{
    uint8_t tmp, sta, jet;
    uint32_t time, cur, last;
} smk37_key_state;

typedef struct
{
    uint8_t val, bak, offset;
    uint32_t inc, dec, cur;
} smk37_encoder_state;

typedef struct
{
    uint8_t jet, sta;
} smk37_button_state;

typedef struct
{
    int16_t last;                      /* the highest reading of the hit; 0 while a hit that wasn't played is down */
    uint8_t sta;                       /* 0 idle, 1 to PAD_STRIKE measuring a hit, then down; counts quiet samples */
    uint8_t mask;                      /* idle samples left after a release in which a contact is the hit's end */
} smk37_padkey_state;

typedef struct
{
    int16_t val;
    uint8_t cnt;
    int32_t buf;
} smk37_padadc_state;

typedef struct
{
    uint16_t sum, curval, adcval;
    uint8_t count;
} smk37_fader_state;

typedef struct
{
    int32_t position;                  /* the filtered position, in 1/65536 counts */
    int32_t speed;                     /* its filtered speed, in 1/65536 counts per sample */
    uint16_t out;                      /* the position reported last, in 1/SMK37_WHEEL_SCALE counts */
    uint8_t since;                     /* samples since the last chance to report */
    uint8_t reported;                  /* 1 once the first position has been reported */
    uint8_t settling;                  /* 1 after a move, until the position it stopped at has been reported */
    uint8_t still;                     /* chances to report without a move, while settling */
} smk37_wheel_state;

typedef struct
{
    smk37_event_sink sink;
    void *context;
    smk37_calibration cal;

    uint8_t lines[SMK37_LINE_COUNT];
    smk37_key_state key[SMK37_KEY_COUNT];
    smk37_encoder_state encoder[SMK37_ENCODER_COUNT];
    smk37_button_state button[SMK37_BUTTON_COUNT];
    smk37_padkey_state padkey[SMK37_PAD_COUNT];
    smk37_padadc_state padadc[SMK37_PAD_COUNT];
    int16_t padgate[SMK37_PAD_COUNT];
    smk37_fader_state mp[SMK37_FADER_COUNT];
    smk37_wheel_state wheel[SMK37_WHEEL_COUNT];
    int16_t pedal_value;          /* -1 until the first full averaging window */
    int16_t pedal_sent;
    int16_t pedal_curval, pedal_sum, pedal_count;
    uint16_t pad_velocity[1024];
} smk37_scan;

/* Default calibration, as on an uncalibrated unit. */
void smk37_calibration_defaults(smk37_calibration *cal);

/* A calibration is valid when every curve rises and stays within the 10-bit range, which is the rule M-VAVE's
 * firmware applies before it uses a stored curve. count is the number of curves, 5 values each. */
int smk37_calibration_curves_valid(const uint16_t *curves, size_t count);

void smk37_scan_init(smk37_scan *s, smk37_event_sink sink, void *context);

/* One complete pass over the 16 scan lines. lines[n] holds the sense inputs read while line n was driven, with a
 * 1 for a pin that is high (open) and a 0 for a pin pulled low (closed). Runs key timing and encoder decoding. */
void smk37_scan_pass(smk37_scan *s, const uint8_t lines[SMK37_LINE_COUNT]);

/* Slow work, about every 10 ms: encoder step counts, button debounce, pedal changes. */
void smk37_scan_poll(smk37_scan *s);

/* Number of raw encoder transitions that make one reported step, as a power of two shift. The default is 1. */
void smk37_scan_set_encoder_shift(smk37_scan *s, unsigned id, unsigned shift);

/* ADC samples. Pads and faders are 10-bit readings. */
void smk37_scan_pad_sample(smk37_scan *s, unsigned id, int value);
void smk37_scan_fader_sample(smk37_scan *s, unsigned id, int value);
void smk37_scan_wheel_sample(smk37_scan *s, unsigned id, int value);
void smk37_scan_pedal_sample(smk37_scan *s, int value);

/* The pad velocity table is exposed so tests can pin it. Index is a 10-bit reading. */
uint16_t smk37_pad_velocity_for(const smk37_scan *s, unsigned reading);

#ifdef __cplusplus
}
#endif

#endif
