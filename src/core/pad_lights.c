/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Copyright (c) 2026 珠海笙科智能科技有限公司 (M-VAVE).
 * Modified for this firmware in 2026. See THIRD_PARTY_NOTICES.md.
 *
 * The frame layout and the chain order are derived from app/board/panel.c in M-VAVE's SMK-37 Open (GPL-3.0-only with
 * the GPL-3.0 linking exception). See the header.
 */
#include "pad_lights.h"

#include <string.h>

#include "smk37_scan.h"

#define DOWN_BIT        (1u << 20)
#define PRESSURE_MASK   (0x3FFu << 10)

#define LEVEL_FULL      65535u
#define FLASH_SOFTEST   26214u    /* 40%: the flash of the softest hit. The hardest flashes at full brightness. */
#define GLOW_RESTING    16384u    /* 25%: a held pad with no pressure */
/* The pressure that brings a held pad to full brightness. A firm squeeze on a Pro reads about 700 to 780. */
#define PRESSURE_FULL   768u
#define SETTLE_US       60000u    /* how fast the flash settles to the glow, and the glow follows the pressure */
#define FADE_US         100000u   /* how fast a light fades once its pad is let go: dark in about half a second */
#define LONGEST_STEP_US 1000000u
/* A level this close to its target is set to it: closer than one step of the brightest channel. */
#define SNAP            256u

/* M-VAVE's rgb_map: the chain starts at pad 0, runs along pads 8 to 15, then comes back along pads 7 to 1. */
const uint8_t smk37_light_chain[SMK37_LIGHT_PADS] = {0, 15, 14, 13, 12, 11, 10, 9, 1, 2, 3, 4, 5, 6, 7, 8};

uint32_t smk37_light_input(uint32_t input, uint32_t event)
{
    const unsigned kind = SMK37_EVENT_KIND(event);
    const unsigned value = SMK37_EVENT_VALUE(event) > 1023u ? 1023u : SMK37_EVENT_VALUE(event);

    if (kind == SMK37_EV_PAD)
    {
        if (!value)
        {
            return smk37_light_input_release(input);
        }
        if (SMK37_LIGHT_DOWN(input))
        {
            return input;   // the same as smk37_map: a pad that is already down plays no new note
        }
        const uint32_t hits = (SMK37_LIGHT_HITS(input) + 1u) & 0xFFu;
        return (hits << 24) | DOWN_BIT | value;
    }
    if (kind == SMK37_EV_PRESSURE && SMK37_LIGHT_DOWN(input))
    {
        return (input & ~PRESSURE_MASK) | ((uint32_t)value << 10);
    }
    return input;
}

uint32_t smk37_light_input_release(uint32_t input)
{
    return input & ~(DOWN_BIT | PRESSURE_MASK);
}

void smk37_lights_init(smk37_lights *l)
{
    memset(l, 0, sizeof *l);
}

static unsigned hue_for(unsigned velocity)
{
    return 240u - (240u * velocity + 511u) / 1023u;
}

static uint32_t flash_for(unsigned velocity)
{
    return FLASH_SOFTEST + (LEVEL_FULL - FLASH_SOFTEST) * velocity / 1023u;
}

static uint32_t glow_for(unsigned pressure)
{
    if (pressure > PRESSURE_FULL)
    {
        pressure = PRESSURE_FULL;
    }
    return GLOW_RESTING + (LEVEL_FULL - GLOW_RESTING) * pressure / PRESSURE_FULL;
}

// Moves level toward target as a first-order filter with time constant tau_us would over elapsed_us.
static uint32_t approach(uint32_t level, uint32_t target, uint32_t elapsed_us, uint32_t tau_us)
{
    const uint32_t diff = level > target ? level - target : target - level;
    if (diff <= SNAP)
    {
        return target;
    }
    const uint32_t k = elapsed_us * 256u / (tau_us + elapsed_us);   // 256 * (1 - e^(-t / tau)), near enough
    const uint32_t move = diff * k >> 8;
    if (diff - move <= SNAP)
    {
        return target;
    }
    return level > target ? level - move : level + move;
}

// The color of a hue (0 red, 60 yellow, 120 green, 180 cyan, 240 blue) at full saturation, with its brightest
// channel at value.
static uint32_t color_for(unsigned hue, unsigned value)
{
    const unsigned rise = (value * (hue % 60u) + 30u) / 60u;
    const unsigned fall = value - rise;
    unsigned r = 0, g = 0, b = 0;

    switch (hue / 60u)
    {
    case 0: r = value; g = rise; break;
    case 1: r = fall; g = value; break;
    case 2: g = value; b = rise; break;
    case 3: g = fall; b = value; break;
    default: b = value; break;
    }
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

int smk37_lights_step(smk37_lights *l, const uint32_t input[SMK37_LIGHT_PADS], uint32_t elapsed_us, int *busy)
{
    uint32_t rgb[SMK37_LIGHT_PADS];
    uint32_t total = 0;
    int moving = 0;

    if (elapsed_us > LONGEST_STEP_US)
    {
        elapsed_us = LONGEST_STEP_US;
    }
    for (unsigned i = 0; i < SMK37_LIGHT_PADS; i++)
    {
        smk37_pad_light *p = &l->pad[i];
        const uint32_t in = input[i];

        // The time that has passed goes first, in the state the pad was in, so a new hit shows at its full flash.
        uint32_t target = p->down ? glow_for(SMK37_LIGHT_PRESSURE(in)) : 0;
        p->level = (uint16_t)approach(p->level, target, elapsed_us, p->down ? SETTLE_US : FADE_US);
        if (SMK37_LIGHT_HITS(in) != p->hits)
        {
            p->hits = (uint8_t)SMK37_LIGHT_HITS(in);
            p->hue = (uint8_t)hue_for(SMK37_LIGHT_VELOCITY(in));
            p->level = (uint16_t)flash_for(SMK37_LIGHT_VELOCITY(in));
        }
        p->down = (uint8_t)SMK37_LIGHT_DOWN(in);
        target = p->down ? glow_for(SMK37_LIGHT_PRESSURE(in)) : 0;
        if (p->down || p->level != target)
        {
            moving = 1;
        }

        const unsigned value = (p->level * SMK37_LIGHT_BRIGHTEST + LEVEL_FULL / 2u) / LEVEL_FULL;
        rgb[i] = value ? color_for(p->hue, value) : 0;
        total += ((rgb[i] >> 16) & 0xFFu) + ((rgb[i] >> 8) & 0xFFu) + (rgb[i] & 0xFFu);
    }

    int changed = 0;
    for (unsigned i = 0; i < SMK37_LIGHT_PADS; i++)
    {
        uint32_t c = rgb[i];
        if (total > SMK37_LIGHT_POWER)
        {
            const uint32_t r = ((c >> 16) & 0xFFu) * SMK37_LIGHT_POWER / total;
            const uint32_t g = ((c >> 8) & 0xFFu) * SMK37_LIGHT_POWER / total;
            const uint32_t b = (c & 0xFFu) * SMK37_LIGHT_POWER / total;
            c = (r << 16) | (g << 8) | b;
        }
        if (c != l->rgb[i])
        {
            l->rgb[i] = c;
            changed = 1;
        }
    }
    *busy = moving;
    return changed;
}

size_t smk37_lights_frame(const uint32_t rgb[SMK37_LIGHT_PADS], uint8_t frame[SMK37_LIGHT_FRAME_BYTES])
{
    memset(frame, 0, SMK37_LIGHT_LEAD_BYTES);
    for (unsigned pad = 0; pad < SMK37_LIGHT_PADS; pad++)
    {
        const uint32_t c = rgb[pad];
        const uint32_t grb = (((c >> 8) & 0xFFu) << 16) | (((c >> 16) & 0xFFu) << 8) | (c & 0xFFu);
        uint8_t *out = frame + SMK37_LIGHT_LEAD_BYTES + SMK37_LIGHT_LED_BYTES * smk37_light_chain[pad];
        for (int bit = 23; bit >= 0; bit--)
        {
            *out++ = (uint8_t)((grb >> bit) & 1u ? SMK37_LIGHT_BIT_ONE : SMK37_LIGHT_BIT_ZERO);
        }
    }
    return SMK37_LIGHT_FRAME_BYTES;
}
