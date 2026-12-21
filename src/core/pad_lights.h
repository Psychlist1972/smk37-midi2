/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Copyright (c) 2026 珠海笙科智能科技有限公司 (M-VAVE).
 * Modified for this firmware in 2026. See THIRD_PARTY_NOTICES.md.
 *
 * The pads' lights. Each of the 16 pads has an RGB LED under it, on a WS2812-style chain. A hit lights its pad in a
 * color that shows how hard it was: blue for the softest, then cyan, green, yellow and orange, up to red for the
 * hardest. The light flashes brighter the harder the hit, then settles to a glow that follows the pad's pressure
 * while it's held: a quarter of full brightness with no pressure, and full brightness with a firm squeeze. Once the
 * pad is let go, the light fades out in about half a second.
 *
 * The frame's layout (a run of zero bytes, then 24 bytes per LED, green then red then blue, most significant bit
 * first, one byte per bit) and the order the LEDs are chained in are from app/board/panel.c in M-VAVE's SMK-37 Open
 * (GPL-3.0-only with the GPL-3.0 linking exception). The colors and the fades are new.
 *
 * Portable C99, no allocation.
 */
#ifndef SMK37_PAD_LIGHTS_H
#define SMK37_PAD_LIGHTS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SMK37_LIGHT_PADS        16

/* What the task that reads the scan events tells the task that draws the lights about one pad, packed into one 32-bit
 * word so it can be handed over without a lock. Bits 9..0 are the latest hit's 10-bit velocity, bits 19..10 the pad's
 * 10-bit pressure, bit 20 is 1 while the pad is down, and bits 31..24 count hits, so the drawing task sees a hit even
 * when the pad was let go again before it looked. */
#define SMK37_LIGHT_VELOCITY(input) ((unsigned)((input) & 0x3FFu))
#define SMK37_LIGHT_PRESSURE(input) ((unsigned)(((input) >> 10) & 0x3FFu))
#define SMK37_LIGHT_DOWN(input)     ((unsigned)(((input) >> 20) & 1u))
#define SMK37_LIGHT_HITS(input)     ((unsigned)((input) >> 24))

/* The input word after one scan event for its pad (smk37_scan.h): a hit, a release or a pressure reading. A release
 * clears the pressure. Events of other kinds, and pressure for a pad that isn't down, leave it as it was. The caller
 * picks the word by the event's pad id. */
uint32_t smk37_light_input(uint32_t input, uint32_t event);

/* The input word with the pad let go, for when events were lost and its release may be among them. */
uint32_t smk37_light_input_release(uint32_t input);

/* The brightest a color channel gets, of 255, and the most all 48 channels may add up to. Up to 8 pads can be lit at
 * full brightness in one primary color; beyond that, every light is dimmed by the same factor, so a hand across every
 * pad draws no more current than 8 lit pads would: under 80 mA for WS2812B parts. M-VAVE's own pad colors go up to
 * 48. */
#define SMK37_LIGHT_BRIGHTEST   128u
#define SMK37_LIGHT_POWER       (8u * SMK37_LIGHT_BRIGHTEST)

typedef struct
{
    uint8_t hits;       /* the input's hit count when this light last looked */
    uint8_t down;
    uint8_t hue;        /* 0 for red, the hardest hit, to 240 for blue, the softest */
    uint16_t level;     /* brightness, 0 to 65535 */
} smk37_pad_light;

typedef struct
{
    smk37_pad_light pad[SMK37_LIGHT_PADS];
    uint32_t rgb[SMK37_LIGHT_PADS];   /* each pad's color last worked out, 0xRRGGBB, after the power limit */
} smk37_lights;

/* All dark. */
void smk37_lights_init(smk37_lights *l);

/* Brings the lights up to date with each pad's input word, elapsed_us after the last call, and works out their
 * colors into l->rgb. Returns 1 when a color changed, so a frame should be sent. *busy is set to 1 while the lights
 * need further calls without new input: a light is still settling or fading, or a pad is down and its pressure may
 * change. */
int smk37_lights_step(smk37_lights *l, const uint32_t input[SMK37_LIGHT_PADS], uint32_t elapsed_us, int *busy);

/* The chain's frame: SMK37_LIGHT_LEAD_BYTES of zero, which hold the line low, then SMK37_LIGHT_LED_BYTES for each
 * LED. Each bit of an LED's color is one byte: SMK37_LIGHT_BIT_ZERO or SMK37_LIGHT_BIT_ONE. Sent at about 175 ns a
 * bit, a 0 is high for about 350 ns and a 1 for about 700 ns, in a period of 1.4 us. The lead is long enough to reset
 * the chain on its own, even for parts that need the line low for 280 us, so whatever the line did before the frame,
 * the first LED starts at its first bit. M-VAVE's frame has a lead of 36 bytes. */
#define SMK37_LIGHT_LEAD_BYTES  240u
#define SMK37_LIGHT_LED_BYTES   24u
#define SMK37_LIGHT_FRAME_BYTES (SMK37_LIGHT_LEAD_BYTES + SMK37_LIGHT_PADS * SMK37_LIGHT_LED_BYTES)
#define SMK37_LIGHT_BIT_ZERO    0xC0u
#define SMK37_LIGHT_BIT_ONE     0xF0u

/* Where each pad's LED is on the chain, by pad id: 0 is the first LED the data reaches. */
extern const uint8_t smk37_light_chain[SMK37_LIGHT_PADS];

/* Fills frame with the chain's data for the colors rgb (0xRRGGBB, by pad id). Returns SMK37_LIGHT_FRAME_BYTES. */
size_t smk37_lights_frame(const uint32_t rgb[SMK37_LIGHT_PADS], uint8_t frame[SMK37_LIGHT_FRAME_BYTES]);

#ifdef __cplusplus
}
#endif

#endif
