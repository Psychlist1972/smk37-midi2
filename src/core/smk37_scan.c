/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Copyright (c) 2026 珠海笙科智能科技有限公司 (M-VAVE).
 * Modified for this firmware in 2026. See THIRD_PARTY_NOTICES.md.
 *
 * Derived from app/board/scan.c in M-VAVE's SMK-37 Open (GPL-3.0-only with the GPL-3.0 linking exception). See the
 * header for what changed.
 */
#include "smk37_scan.h"

#include <string.h>

#define KEY_JET            10
#define BTN_JET            2
#define PADKEY_DNJET       12
#define PADKEY_UPJET       24
#define PADKEY_INIT_DNGATE 100
/* A pad hit, as measured on a Pro with the raw pad stream (docs\development-log.md, runs 10 and 11): a resting pad
 * reads 0 to 4; a tap is a spike that peaks 1 to 3 samples after it starts and lasts 1 to 6, then often reads 0 for
 * up to 16 samples before the finger resting on the pad reads again. So a hit starts when the reading passes the start
 * level, and its velocity is the highest reading in its first few samples. */
#define PAD_START          40     /* above the pad's idle floor, which sits at its resting level */
#define PAD_STRIKE         6      /* samples a hit's peak is looked for in, from the first: about 6 ms */
#define PAD_FALL_SHIFT     4      /* a hit is over once the reading falls by more than 1/16 of its peak */
/* A contact that starts this many samples or fewer after a release (about 15 ms) is the end of the hit before it,
 * after a gap at 0 longer than the release. With the release, gaps of up to 35 samples are covered. */
#define PAD_MASK           12
/* M-VAVE's velocity table reaches full velocity at a reading of 958, where about half of the Pro's hard hits played
 * at 100%. The hardest hits read 972 to 986, and a hard press held on the pad reads 978 to 982, so that's where the
 * sensor tops out. Above 800 the table is stretched so that full velocity takes a reading of 980. */
#define PAD_STRETCH_FROM   800u
#define PAD_FULL_STOCK     958u
#define PAD_FULL           980u
#define PADADC_JUDGE       10
#define PADADC_JET_OFFSET  4
#define PADADC_JET         (1 << PADADC_JET_OFFSET)
#define MP_ADC_JET         5
#define MP_ADC_CNT_JET     8
#define PEDAL_ADC_JET      6
#define PEDAL_ADC_CNT_JET  8
#define FADER_UNSET        65535u
#define WHEEL_REPORT_EVERY 2      /* samples between a wheel's chances to report: about 2.4 ms */
#define WHEEL_HOLD         80     /* in 1/SMK37_WHEEL_SCALE counts: a moving wheel's report trails it by 2.5 counts */
/* A wheel that has settled must move 4 counts before it reports again, so the filter's own wander at rest (up to
 * about 3.7 counts from end to end, measured) sends nothing. */
#define WHEEL_BREAKAWAY    128
/* Chances to report without a move, after which a wheel reports where it stopped: about 39 ms. */
#define WHEEL_SETTLE       16
/* The 1-euro filter's settings. Cutoffs are in 1/16 Hz and speeds in counts per second. Chosen by replaying three
 * captures of the Pro's wheels through it (tools\wheel-replay.py). */
#define WHEEL_RATE_HZ      825u   /* wheel samples per second: one every ADC cycle, about 1.212 ms */
#define EURO_MIN_CUTOFF    16u    /* 1 Hz: how smooth a still wheel is */
#define EURO_BETA_MILLI    50u    /* 0.05 Hz more cutoff per count per second of speed */
#define EURO_SPEED_CUTOFF  16u    /* 1 Hz: how smooth the speed estimate is */
/* A cutoff c smooths with alpha = c / (c + EURO_TAU), where EURO_TAU = 16 * rate / (2 pi), in 1/16 Hz. */
#define EURO_TAU           ((16u * WHEEL_RATE_HZ * 1000u + 3141u) / 6283u)
#define EURO_ALPHA(c)      (((uint32_t)(c) << 16) / ((uint32_t)(c) + EURO_TAU))
#define EURO_SPEED_ALPHA   EURO_ALPHA(EURO_SPEED_CUTOFF)
/* Cutoff added per 1/65536 count per sample of speed, in 1/65536 of 1/16 Hz. */
#define EURO_BETA          (EURO_BETA_MILLI * 16u * WHEEL_RATE_HZ / 1000u)
#define EURO_MAX_CUTOFF    65535u

static const uint16_t keytrim_init[5] = {5, 640, 800, 920, 980};
static const uint16_t padtrim_init[5] = {50, 550, 720, 850, 950};
static const uint16_t pedaltrim_init[5] = {20, 850, 920, 980, 1010};

/* Left to right. Each entry is {first contact, second contact} as (scan line << 4) | sense bit. */
static const uint8_t keymap[SMK37_KEY_COUNT][2] = {
    {0x10, 0x52}, {0x20, 0x72}, {0x30, 0x92}, {0x40, 0xb2}, {0x50, 0xd2},
    {0x60, 0xf2}, {0x70, 0xe2}, {0x80, 0xc2}, {0x90, 0xa2}, {0xa0, 0x82},
    {0xc0, 0x62}, {0xd0, 0x42}, {0xe0, 0x22}, {0xf0, 0x12}, {0xb0, 0x32},
    {0x11, 0x33}, {0x21, 0x43}, {0x31, 0x53}, {0x41, 0x63}, {0x51, 0x73},
    {0x61, 0x83}, {0x71, 0x93}, {0x81, 0xa3}, {0x91, 0xb3}, {0xa1, 0xc3},
    {0xb1, 0xd3}, {0xc1, 0xe3}, {0xd1, 0x23}, {0xe1, 0x13}, {0xf1, 0x14},
    {0x64, 0x24}, {0x74, 0x34}, {0x84, 0x44}, {0x94, 0x54}, {0xa4, 0xd4},
    {0xb4, 0xf4}, {0xc4, 0xe4}
};

static const uint8_t encodermap[SMK37_ENCODER_COUNT][2] = {
    {0x97, 0xa7}, {0x37, 0x47}, {0x17, 0x27}, {0xb7, 0xc7},
    {0x57, 0x67}, {0x77, 0x87}, {0xd7, 0xe7}, {0xf7, 0x07}
};

/* Quadrature transitions, indexed by the last three two-bit states. */
static const int8_t encoder_delta[64] = {
    [0x07] = -1, [0x1e] = -1, [0x38] = -1, [0x21] = -1,
    [0x12] = 1, [0x0b] = 1, [0x2d] = 1, [0x34] = 1
};

static const uint8_t btnmap[SMK37_BUTTON_COUNT] = {
    0x26, 0x76,
    0x96, 0x56,
    0x66, 0x36,
    0x75, 0x65, 0x25, 0x45, 0x15, 0x86,
    0x95, 0x55, 0x85, 0x35, 0x16, 0x46,
};

static SMK37_HOT_CODE void emit(smk37_scan *s, uint32_t message)
{
    s->sink(s->context, message);
}

static SMK37_HOT_CODE int clamp10(int value)
{
    return value < 0 ? 0 : value > 1023 ? 1023 : value;
}

/* A pin reads as closed when its line is pulled low. */
static SMK37_HOT_CODE unsigned line_closed(const smk37_scan *s, unsigned place)
{
    const unsigned bit = place & 0xF;
    return bit < 8 ? !(s->lines[(place >> 4) & 0xF] & (1u << bit)) : 1u;
}

void smk37_calibration_defaults(smk37_calibration *cal)
{
    for (unsigned i = 0; i < SMK37_KEY_COUNT; ++i) memcpy(cal->key[i], keytrim_init, sizeof keytrim_init);
    for (unsigned i = 0; i < SMK37_PAD_COUNT; ++i) memcpy(cal->pad[i], padtrim_init, sizeof padtrim_init);
    memcpy(cal->pedal, pedaltrim_init, sizeof pedaltrim_init);
}

int smk37_calibration_curves_valid(const uint16_t *curves, size_t count)
{
    for (size_t row = 0; row < count; ++row)
    {
        const uint16_t *curve = curves + 5 * row;
        for (unsigned i = 1; i < 5; ++i)
            if (curve[i] <= curve[i - 1] || curve[i] > 1023) return 0;
    }
    return 1;
}

/* The 1024-entry monotone pad velocity table is stored as a 2047-bit stream: a 1 raises the level and a 0 records
 * one output sample. */
static void pad_velocity_init(smk37_scan *s)
{
    static const uint8_t deltas[256] = {
    0x00,0x00,0xe0,0xff,0xff,0xff,0xff,0xff,0xff,0x11,0x20,0x40,0x40,0x80,0x00,0x01,
    0x01,0x02,0x02,0x02,0x04,0x04,0x04,0x04,0x04,0x02,0x02,0x01,0x81,0x40,0x20,0x10,
    0x08,0x04,0x82,0x40,0x10,0x08,0x82,0x20,0x08,0x82,0x20,0x04,0x21,0x08,0x21,0x08,
    0x21,0x84,0x10,0x22,0x84,0x08,0x11,0x22,0x44,0x84,0x88,0x88,0x88,0x88,0x88,0x88,
    0x48,0x44,0x22,0x12,0x89,0x44,0x12,0x49,0x24,0x91,0x24,0x89,0x24,0x49,0x92,0x24,
    0x29,0x49,0x92,0x92,0x94,0x94,0xa4,0x94,0x94,0x92,0x52,0x4a,0x29,0x95,0x52,0x29,
    0x95,0x4a,0xa5,0x4a,0x95,0x2a,0x55,0xa9,0x2a,0x55,0x55,0xaa,0xaa,0xaa,0x4a,0x55,
    0x55,0x55,0xd5,0xaa,0xaa,0xaa,0x5a,0x55,0xb5,0xaa,0x56,0xb5,0xaa,0x55,0xab,0x56,
    0xad,0x56,0xab,0xd5,0x6a,0xad,0xd6,0x5a,0xad,0xb5,0xd6,0x5a,0x6b,0x6b,0xad,0xad,
    0xb5,0xb5,0xb5,0xb5,0xad,0xad,0x6d,0x6d,0x5b,0xdb,0xb6,0xb5,0x6d,0xdb,0xb6,0xb5,
    0x6d,0xdb,0x76,0xdb,0xb6,0x6d,0xdb,0x6d,0xdb,0x6e,0xdb,0x6d,0xbb,0x6d,0xb7,0xdd,
    0x6e,0xbb,0xdd,0x76,0xbb,0xdd,0x6e,0xb7,0xbb,0xdd,0xee,0x76,0xb7,0xbb,0xdd,0xdd,
    0xee,0xee,0x76,0x77,0x77,0xb7,0xbb,0xbb,0xbb,0xbb,0xbb,0xbb,0x77,0x77,0x77,0xf7,
    0xee,0xee,0xde,0xdd,0xbd,0xbb,0x77,0xef,0xee,0xdd,0xbb,0x77,0xef,0xde,0xbd,0x7b,
    0xef,0xde,0xbb,0xf7,0xde,0xbd,0xf7,0xde,0xbd,0xf7,0xde,0x7b,0xef,0xbd,0xf7,0xde,
    0x7b,0xef,0xbd,0xf7,0xbd,0xf7,0xbe,0x17,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    };
    unsigned sample = 0, level = 0;
    for (unsigned bit = 0; bit < 2047; ++bit)
    {
        if (deltas[bit >> 3] & (1u << (bit & 7))) ++level;
        else if (sample < 1024) s->pad_velocity[sample++] = (uint16_t)level;
    }
    /* Each reading above the stretch point takes the velocity of a lower one. Going down, the lower one hasn't been
     * changed yet. */
    for (unsigned reading = 1023; reading > PAD_STRETCH_FROM; --reading)
    {
        unsigned from = PAD_STRETCH_FROM + (reading - PAD_STRETCH_FROM) * (PAD_FULL_STOCK - PAD_STRETCH_FROM) /
                                               (PAD_FULL - PAD_STRETCH_FROM);
        if (from > 1023) from = 1023;
        s->pad_velocity[reading] = s->pad_velocity[from];
    }
}

SMK37_HOT_CODE uint16_t smk37_pad_velocity_for(const smk37_scan *s, unsigned reading)
{
    return s->pad_velocity[reading > 1023 ? 1023 : reading];
}

void smk37_scan_init(smk37_scan *s, smk37_event_sink sink, void *context)
{
    memset(s, 0, sizeof *s);
    s->sink = sink;
    s->context = context;
    smk37_calibration_defaults(&s->cal);
    pad_velocity_init(s);
    memset(s->lines, 0xFF, sizeof s->lines);
    for (unsigned i = 0; i < SMK37_ENCODER_COUNT; ++i) s->encoder[i].offset = 1;
    for (unsigned i = 0; i < SMK37_PAD_COUNT; ++i) s->padgate[i] = PADKEY_INIT_DNGATE;
    for (unsigned i = 0; i < SMK37_FADER_COUNT; ++i) s->mp[i].curval = (uint16_t)FADER_UNSET;
    s->pedal_value = -1;
    s->pedal_sent = -1;
    s->pedal_curval = -1;
}

/* ---- keys ---- */

/* Turns the time between the two contacts into a velocity of 1..1023. A shorter time is a harder hit. */
static SMK37_HOT_CODE uint16_t key_trim(const smk37_scan *s, uint32_t val, unsigned id)
{
    if (!val) return 0;
    const unsigned x = val > 1022 ? 1 : 1023 - (unsigned)val;
    const uint16_t *row = s->cal.key[id];
    if (x <= row[0]) return 1;
    if (x >= row[4]) return 1023;
    unsigned i = 1;
    while (x > row[i]) ++i;
    const unsigned ret = 256 * (i - 1) + (x - row[i - 1]) * 256 / (row[i] - row[i - 1]);
    return (uint16_t)(ret ? ret : 1);
}

static SMK37_HOT_CODE void key_scan(smk37_scan *s)
{
    for (unsigned i = 0; i < SMK37_KEY_COUNT; i++)
    {
        smk37_key_state *k = &s->key[i];
        const uint8_t tmp = (uint8_t)(line_closed(s, keymap[i][0]) | (line_closed(s, keymap[i][1]) << 1));

        /* Stable released or held contacts need no debounce and no velocity timing. State 1 keeps counting. */
        if (tmp == k->sta && tmp != 1 && k->last == k->cur)
        {
            k->tmp = tmp;
            k->jet = 0;
            continue;
        }
        if (tmp != k->tmp)
        {
            k->tmp = tmp;
            k->jet = 0;
        }
        else if (k->tmp != k->sta)
        {
            if (++k->jet >= KEY_JET)
            {
                if (tmp != 2)
                {
                    if (k->sta == 0)
                    {
                        if (k->tmp == 1) k->time = KEY_JET;
                        else k->cur = k->time = KEY_JET;
                    }
                    else if (k->sta == 1)
                    {
                        if (k->tmp == 0) k->cur = 0;
                        else if (k->time) k->cur = k->time;
                    }
                    else if (k->sta == 3)
                    {
                        if (k->tmp == 0) k->cur = k->time = 0;
                        else k->time = 0;
                    }
                }
                else
                {
                    /* The contacts closed in the reverse order, which also ends a held note. */
                    k->cur = k->time = k->tmp = 0;
                }
                k->jet = 0;
                k->sta = k->tmp;
            }
        }
        else
        {
            k->jet = 0;
        }
        if (k->sta == 1 && k->time > 0 && k->time < 4294967295u) k->time++;
        if (k->last != k->cur)
        {
            k->last = k->cur;
            emit(s, SMK37_EVENT(SMK37_EV_KEY, i, key_trim(s, k->last, i)));
        }
    }
}

/* ---- encoders ---- */

static SMK37_HOT_CODE void encoder_scan(smk37_scan *s)
{
    for (unsigned i = 0; i < SMK37_ENCODER_COUNT; i++)
    {
        smk37_encoder_state *e = &s->encoder[i];
        const uint8_t tmp = (uint8_t)(line_closed(s, encodermap[i][0]) | (line_closed(s, encodermap[i][1]) << 1));
        /* A transition counts only on its second identical sample. */
        if (e->bak != tmp)
        {
            e->bak = tmp;
        }
        else if ((e->val & 3) != tmp)
        {
            e->val = (uint8_t)(((e->val << 2) | tmp) & 0x3f);
            const int8_t delta = encoder_delta[e->val];
            if (delta < 0) e->dec++;
            else if (delta > 0) e->inc++;
        }
    }
}

void smk37_scan_set_encoder_shift(smk37_scan *s, unsigned id, unsigned shift)
{
    if (id >= SMK37_ENCODER_COUNT || shift >= 32) return;
    s->encoder[id].cur = s->encoder[id].inc - s->encoder[id].dec;
    s->encoder[id].offset = (uint8_t)shift;
}

/* Reports the signed distance between successive modulo-2^32 positions, divided toward zero. */
static void encoder_poll(smk37_scan *s)
{
    for (unsigned i = 0; i < SMK37_ENCODER_COUNT; i++)
    {
        smk37_encoder_state *e = &s->encoder[i];
        const uint32_t cur = e->inc - e->dec;
        const int32_t delta = (int32_t)(cur - e->cur);
        const unsigned shift = e->offset;
        const int32_t rounded = delta + (delta < 0 ? (int32_t)((1u << shift) - 1u) : 0);
        const int32_t cnt = rounded >> shift;
        e->cur += (uint32_t)cnt << e->offset;
        if (cnt) emit(s, SMK37_EVENT(SMK37_EV_ENCODER, i, (uint16_t)(int16_t)cnt));
    }
}

/* ---- buttons ---- */

static void buttons_poll(smk37_scan *s)
{
    for (unsigned i = 0; i < SMK37_BUTTON_COUNT; ++i)
    {
        const unsigned down = line_closed(s, btnmap[i]);
        smk37_button_state *b = &s->button[i];
        if (down == b->sta)
        {
            b->jet = 0;
        }
        else if (++b->jet > BTN_JET)
        {
            b->sta = (uint8_t)down;
            b->jet = 0;
            emit(s, SMK37_EVENT(SMK37_EV_BUTTON, i, down));
        }
    }
}

SMK37_HOT_CODE void smk37_scan_pass(smk37_scan *s, const uint8_t lines[SMK37_LINE_COUNT])
{
    memcpy(s->lines, lines, SMK37_LINE_COUNT);
    key_scan(s);
    encoder_scan(s);
}

/* ---- pads ---- */

SMK37_HOT_CODE void smk37_scan_pad_sample(smk37_scan *s, unsigned id, int val)
{
    if (id >= SMK37_PAD_COUNT) return;
    smk37_padkey_state *p = &s->padkey[id];
    smk37_padadc_state *a = &s->padadc[id];
    val = clamp10(val);

    /* Pressure: report a new average only after a run of samples that moved away from the last one. */
    const int tmp = val - a->val;
    if (tmp > PADADC_JUDGE || tmp < -PADADC_JUDGE)
    {
        a->buf += val;
        if (++a->cnt >= PADADC_JET)
        {
            a->val = (int16_t)(a->buf >> PADADC_JET_OFFSET);
            emit(s, SMK37_EVENT(SMK37_EV_PRESSURE, id, a->val));
            a->buf = 0;
            a->cnt = 0;
        }
    }
    else
    {
        a->buf = 0;
        a->cnt = 0;
    }

    /* The idle floor follows the pad down quickly and up slowly. */
    if (val < s->padgate[id]) s->padgate[id]--;
    else if (s->padgate[id] < (int16_t)s->cal.pad[id][0]) s->padgate[id] = (int16_t)(s->padgate[id] + 2);

    if (p->sta < PADKEY_DNJET)
    {
        /* Idle (sta 0) or in a hit's first samples (sta 1 to PAD_STRIKE). */
        if (p->sta == 0)
        {
            if (val <= s->padgate[id] + PAD_START)
            {
                if (p->mask) p->mask--;
                return;
            }
            if (p->mask)
            {
                /* The end of the last hit. It's held down silently until it's released, and doesn't send a release.
                 * The mask is used up, so it can't silence the next hit as well. */
                p->mask = 0;
                p->last = 0;
                p->sta = PADKEY_DNJET;
                return;
            }
            p->sta = 1;
            p->last = (int16_t)val;
        }
        else
        {
            if (val > p->last) p->last = (int16_t)val;
            ++p->sta;
        }
        if (p->sta >= PAD_STRIKE || val < p->last - (p->last >> PAD_FALL_SHIFT))
        {
            emit(s, SMK37_EVENT(SMK37_EV_PAD, id, smk37_pad_velocity_for(s, (unsigned)p->last)));
            p->sta = PADKEY_DNJET;
        }
    }
    else
    {
        if (val <= s->padgate[id] + 5)
        {
            if (++p->sta >= PADKEY_DNJET + PADKEY_UPJET)
            {
                p->sta = 0;
                if (p->last)
                {
                    p->last = 0;
                    p->mask = PAD_MASK;
                    emit(s, SMK37_EVENT(SMK37_EV_PAD, id, 0));
                }
            }
        }
        else
        {
            p->sta = PADKEY_DNJET;
        }
    }
}

/* ---- faders and wheels ---- */

SMK37_HOT_CODE void smk37_scan_fader_sample(smk37_scan *s, unsigned id, int value)
{
    if (id >= SMK37_FADER_COUNT) return;
    smk37_fader_state *m = &s->mp[id];
    value = clamp10(value);
    const int tmp = value - (int)m->adcval;
    /* The first average is reported even at the lower stop, so the app learns the starting position. */
    if (m->curval == FADER_UNSET || tmp > MP_ADC_JET || tmp < -MP_ADC_JET)
    {
        m->sum = (uint16_t)(m->sum + value);
        if (++m->count >= MP_ADC_CNT_JET)
        {
            m->adcval = (uint16_t)(m->sum / MP_ADC_CNT_JET);
            m->sum = 0;
            m->count = 0;
            if (m->curval != m->adcval)
            {
                m->curval = m->adcval;
                emit(s, SMK37_EVENT(SMK37_EV_FADER, id, m->curval));
            }
        }
    }
    else
    {
        m->sum = 0;
        m->count = 0;
    }
}

/* value * fraction / 65536, rounded, for a fraction below 1. A 64-bit product is one instruction on the pi32v2. */
static SMK37_HOT_CODE int32_t scale_q16(int32_t value, uint32_t fraction)
{
    return (int32_t)(((int64_t)value * (int64_t)fraction + 32768) >> 16);
}

/* A wheel's position is a 1-euro filter of its samples: heavy smoothing while it is still, light while it moves.
 * Every WHEEL_REPORT_EVERY samples it can report. While a wheel is moving, a position more than WHEEL_HOLD from the
 * last one reported moves the report to within WHEEL_HOLD of it, so the wheel is followed in steps of a fraction of a
 * count. That leaves the report up to WHEEL_HOLD short of where a wheel stopped, so once it has been still for
 * WHEEL_SETTLE chances, the position itself is reported, once. After that it takes a move of WHEEL_BREAKAWAY to
 * report again, so noise at rest sends nothing. Integer only, with one divide: this runs in the ADC interrupt. */
SMK37_HOT_CODE void smk37_scan_wheel_sample(smk37_scan *s, unsigned index, int value)
{
    if (index >= SMK37_WHEEL_COUNT) return;
    smk37_wheel_state *w = &s->wheel[index];
    const int32_t sample = (int32_t)clamp10(value) * 65536;
    const unsigned id = SMK37_FADER_COUNT + index;

    /* The first sample is the wheel's position, wherever it is. */
    if (!w->reported)
    {
        w->reported = 1;
        w->since = 0;
        w->position = sample;
        w->speed = 0;
        w->out = (uint16_t)((sample + 1024) >> 11);
        emit(s, SMK37_EVENT(SMK37_EV_FADER, id, w->out));
        return;
    }
    w->speed += scale_q16(sample - w->position - w->speed, EURO_SPEED_ALPHA);
    const uint32_t speed = (uint32_t)(w->speed < 0 ? -w->speed : w->speed);
    uint32_t cutoff = EURO_MIN_CUTOFF + (uint32_t)(((uint64_t)speed * EURO_BETA) >> 16);
    if (cutoff > EURO_MAX_CUTOFF) cutoff = EURO_MAX_CUTOFF;
    w->position += scale_q16(sample - w->position, EURO_ALPHA(cutoff));

    if (++w->since < WHEEL_REPORT_EVERY) return;
    w->since = 0;
    const uint16_t level = (uint16_t)((w->position + 1024) >> 11);
    const int threshold = w->settling ? WHEEL_HOLD : WHEEL_BREAKAWAY;
    uint16_t out = w->out;
    if (level > w->out + threshold) out = (uint16_t)(level - WHEEL_HOLD);
    else if (level + threshold < w->out) out = (uint16_t)(level + WHEEL_HOLD);
    if (out != w->out)
    {
        w->out = out;
        w->settling = 1;
        w->still = 0;
        emit(s, SMK37_EVENT(SMK37_EV_FADER, id, out));
        return;
    }
    if (!w->settling || ++w->still < WHEEL_SETTLE) return;
    w->settling = 0;
    if (level == w->out) return;
    w->out = level;
    emit(s, SMK37_EVENT(SMK37_EV_FADER, id, w->out));
}

/* ---- pedal ---- */

SMK37_HOT_CODE void smk37_scan_pedal_sample(smk37_scan *s, int val)
{
    val = clamp10(val);
    const int tmp = val - s->pedal_curval;
    if (s->pedal_curval < 0 || tmp > PEDAL_ADC_JET || tmp < -PEDAL_ADC_JET)
    {
        s->pedal_sum = (int16_t)(s->pedal_sum + val);
        if (++s->pedal_count >= PEDAL_ADC_CNT_JET)
        {
            s->pedal_curval = (int16_t)(s->pedal_sum >> 3);
            s->pedal_count = 0;
            s->pedal_sum = 0;
        }
    }
    else
    {
        s->pedal_count = 0;
        s->pedal_sum = 0;
    }
    s->pedal_value = s->pedal_curval;
}

static uint16_t pedal_trim(const smk37_scan *s, unsigned val)
{
    const uint16_t *c = s->cal.pedal;
    if (val <= c[0]) return 0;
    if (val >= c[4]) return 1023;
    unsigned i;
    for (i = 1; i < 4; i++)
        if (val <= c[i]) break;
    return (uint16_t)(256 * (i - 1) + (val - c[i - 1]) * 256 / (c[i] - c[i - 1]));
}

static void pedal_poll(smk37_scan *s)
{
    if (s->pedal_value < 0 || s->pedal_value == s->pedal_sent) return;
    s->pedal_sent = s->pedal_value;
    emit(s, SMK37_EVENT(SMK37_EV_PEDAL, 0, pedal_trim(s, (unsigned)(1023 - s->pedal_value))));
}

void smk37_scan_poll(smk37_scan *s)
{
    encoder_poll(s);
    buttons_poll(s);
    pedal_poll(s);
}
