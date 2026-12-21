// SPDX-License-Identifier: MIT
// Turns controller readings of any bit width into UMP words for the protocol the host selected: full
// resolution MIDI 2.0 channel voice messages, or MIDI 1.0 messages in a UMP (7-bit data, 14-bit pitch
// bend). Portable C99, no allocation.
#ifndef MU_KEYBOARD_MAP_H
#define MU_KEYBOARD_MAP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
    uint8_t group;     // UMP Group, 0 to 15
    uint8_t channel;   // 0 to 15
    uint8_t protocol;  // MU_PROTOCOL_MIDI1 (1) or MU_PROTOCOL_MIDI2 (2)
} mu_keyboard_output;

// Each function writes into out (at most 2 words) and returns the number of words written.
// value is a reading of value_bits bits (2 to 32). Key and pad velocities of 0 are raised to the smallest
// non-zero value because a MIDI 1.0 Note On with velocity 0 means Note Off.
size_t mu_kbd_note_on(const mu_keyboard_output *o, uint8_t note, uint32_t velocity, uint8_t value_bits,
                      uint32_t out[2]);
size_t mu_kbd_note_off(const mu_keyboard_output *o, uint8_t note, uint32_t velocity, uint8_t value_bits,
                       uint32_t out[2]);
size_t mu_kbd_poly_pressure(const mu_keyboard_output *o, uint8_t note, uint32_t pressure, uint8_t value_bits,
                            uint32_t out[2]);
size_t mu_kbd_channel_pressure(const mu_keyboard_output *o, uint32_t pressure, uint8_t value_bits,
                               uint32_t out[2]);
size_t mu_kbd_control_change(const mu_keyboard_output *o, uint8_t index, uint32_t value, uint8_t value_bits,
                             uint32_t out[2]);
// The reading is unsigned with its center at 1 << (value_bits - 1), as a wheel's ADC reading is.
size_t mu_kbd_pitch_bend(const mu_keyboard_output *o, uint32_t value, uint8_t value_bits, uint32_t out[2]);

#ifdef __cplusplus
}
#endif

#endif
