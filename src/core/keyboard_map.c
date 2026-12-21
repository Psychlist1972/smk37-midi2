// SPDX-License-Identifier: MIT
#include "keyboard_map.h"

#include "ump_endpoint.h"
#include "ump_message.h"
#include "value_scale.h"

static uint32_t clamp_bits(uint32_t value, uint8_t bits)
{
    if (bits >= 32)
    {
        return value;
    }

    const uint32_t max = ((uint32_t)1 << bits) - 1;
    return value > max ? max : value;
}

static int is_midi2(const mu_keyboard_output *o)
{
    return o->protocol == MU_PROTOCOL_MIDI2;
}

size_t mu_kbd_note_on(const mu_keyboard_output *o, uint8_t note, uint32_t velocity, uint8_t value_bits,
                      uint32_t out[2])
{
    velocity = clamp_bits(velocity, value_bits);

    if (is_midi2(o))
    {
        uint32_t v = mu_scale(velocity, value_bits, 16);
        mu_m2_note_on(o->group, o->channel, note, (uint16_t)(v == 0 ? 1 : v), 0, 0, out);
        return 2;
    }

    out[0] = mu_m1_note_on(o->group, o->channel, note, mu_velocity_to_7_nonzero(velocity, value_bits));
    return 1;
}

size_t mu_kbd_note_off(const mu_keyboard_output *o, uint8_t note, uint32_t velocity, uint8_t value_bits,
                       uint32_t out[2])
{
    velocity = clamp_bits(velocity, value_bits);

    if (is_midi2(o))
    {
        mu_m2_note_off(o->group, o->channel, note, (uint16_t)mu_scale(velocity, value_bits, 16), 0, 0, out);
        return 2;
    }

    out[0] = mu_m1_note_off(o->group, o->channel, note, (uint8_t)mu_scale(velocity, value_bits, 7));
    return 1;
}

size_t mu_kbd_poly_pressure(const mu_keyboard_output *o, uint8_t note, uint32_t pressure, uint8_t value_bits,
                            uint32_t out[2])
{
    pressure = clamp_bits(pressure, value_bits);

    if (is_midi2(o))
    {
        mu_m2_poly_pressure(o->group, o->channel, note, mu_scale(pressure, value_bits, 32), out);
        return 2;
    }

    out[0] = mu_m1_poly_pressure(o->group, o->channel, note, (uint8_t)mu_scale(pressure, value_bits, 7));
    return 1;
}

size_t mu_kbd_channel_pressure(const mu_keyboard_output *o, uint32_t pressure, uint8_t value_bits,
                               uint32_t out[2])
{
    pressure = clamp_bits(pressure, value_bits);

    if (is_midi2(o))
    {
        mu_m2_channel_pressure(o->group, o->channel, mu_scale(pressure, value_bits, 32), out);
        return 2;
    }

    out[0] = mu_m1_channel_pressure(o->group, o->channel, (uint8_t)mu_scale(pressure, value_bits, 7));
    return 1;
}

size_t mu_kbd_control_change(const mu_keyboard_output *o, uint8_t index, uint32_t value, uint8_t value_bits,
                             uint32_t out[2])
{
    value = clamp_bits(value, value_bits);

    if (is_midi2(o))
    {
        mu_m2_control_change(o->group, o->channel, index, mu_scale(value, value_bits, 32), out);
        return 2;
    }

    out[0] = mu_m1_control_change(o->group, o->channel, index, (uint8_t)mu_scale(value, value_bits, 7));
    return 1;
}

size_t mu_kbd_pitch_bend(const mu_keyboard_output *o, uint32_t value, uint8_t value_bits, uint32_t out[2])
{
    value = clamp_bits(value, value_bits);

    if (is_midi2(o))
    {
        mu_m2_pitch_bend(o->group, o->channel, mu_scale(value, value_bits, 32), out);
        return 2;
    }

    out[0] = mu_m1_pitch_bend(o->group, o->channel, (uint16_t)mu_scale(value, value_bits, 14));
    return 1;
}
