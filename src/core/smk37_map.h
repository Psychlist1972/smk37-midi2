// SPDX-License-Identifier: MIT
// Turns SMK-37 scan events into UMP words for the protocol the host chose. Keys and pads become notes, pad
// pressure becomes polyphonic pressure, and the faders, encoders, buttons, pedal and wheels become controllers and
// pitch bend. The keys (with the wheels and pedal), the pads, and the other controls each have their own UMP group, so
// a host sees three function blocks. Keys, faders and pressure keep their full 10-bit resolution, which is scaled up
// by the core. The wheels are read in fractions of a count, so pitch bend and modulation have more steps than the ADC
// alone gives.
// Portable C99, no allocation.
#ifndef MU_SMK37_MAP_H
#define MU_SMK37_MAP_H

#include <stddef.h>
#include <stdint.h>

#include "smk37_scan.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
    // Readings are the scan's, in 1/SMK37_WHEEL_SCALE ADC counts.
    uint16_t rest;      // Reading with the wheel at rest: learned from the first reading, or the calibrated bottom.
    uint16_t low, high; // Furthest readings seen on each side of rest.
    uint8_t have_rest;
    int8_t direction;   // Modulation wheel only: +1 when readings rise as the wheel goes up, -1 when they fall.
    uint16_t reach;     // Modulation wheel only: the distance from rest to the top.
    uint16_t margin;    // Modulation wheel only: the distance at each end that reads as the stop itself.
    uint8_t have_sent;
    uint32_t sent;      // The last value sent, at the resolution the host gets, so a reading it can't see sends nothing.
} smk37_wheel_map;

// Wheel calibration in 10-bit ADC counts.
typedef struct
{
    uint16_t pitch_center; // Pitch wheel at rest.
    uint16_t pitch_reach;  // Distance from rest that sends full bend, either way.
    uint16_t mod_bottom;   // Modulation wheel at its lowest stop.
    uint16_t mod_top;      // Modulation wheel at its highest stop.
    uint8_t swapped;       // 1: the harness has the wheels the other way round.
} smk37_wheel_calibration;

// The stock firmware (V16) keeps its settings, the wheel calibration included, at this flash address. Every firmware
// built here leaves that sector alone, so the calibration a unit left the factory with stays readable.
#define SMK37_STOCK_SETTINGS_ADDRESS 0xC2000u
#define SMK37_STOCK_SETTINGS_BYTES   134u

// The panel buttons that move the keys an octave down and up (M-VAVE's OCT- and OCT+), and the octaves they reach:
// with the keys at notes 48 to 84 at octave 0, these keep every key between 0 and 127.
#define SMK37_BUTTON_OCTAVE_DOWN 4u
#define SMK37_BUTTON_OCTAVE_UP   5u
#define SMK37_OCTAVE_MIN         (-4)
#define SMK37_OCTAVE_MAX         3

// The panel buttons that step back and forward through a synth's programs (M-VAVE's < and >). See ci_browser.h.
#define SMK37_BUTTON_BROWSE_BACK    2u
#define SMK37_BUTTON_BROWSE_FORWARD 3u

// No button: for octave_down_button, octave_up_button, browse_back_button or browse_forward_button, so the button
// sends its controller instead.
#define SMK37_NO_BUTTON          0xFFu

typedef struct
{
    // Configuration. Each part of the panel has its own UMP group, which is its own function block.
    uint8_t key_group;      // Keys, wheels and pedal.
    uint8_t pad_group;      // Pads and their pressure.
    uint8_t control_group;  // Faders, encoders and buttons.
    uint8_t protocol;       // MU_PROTOCOL_MIDI1 or MU_PROTOCOL_MIDI2
    uint8_t key_channel;
    uint8_t pad_channel;
    uint8_t control_channel;
    uint8_t key_base_note;  // Note of the leftmost key at octave 0.
    uint8_t pad_base_note;
    int8_t octave;          // Keys move by 12 notes per octave.
    uint8_t octave_down_button; // Button id, or SMK37_NO_BUTTON.
    uint8_t octave_up_button;
    uint8_t browse_back_button; // Button id, or SMK37_NO_BUTTON.
    uint8_t browse_forward_button;
    uint8_t fader_cc[SMK37_FADER_COUNT];
    uint8_t encoder_cc[SMK37_ENCODER_COUNT];
    uint8_t button_cc[SMK37_BUTTON_COUNT];
    uint8_t pedal_cc;
    uint8_t modulation_cc;
    uint8_t wheels_swapped; // 0: wheel 0 is pitch bend and wheel 1 is modulation.
    uint32_t encoder_step;  // Change in a 32-bit controller for one reported encoder step.

    // State.
    uint8_t key_note[SMK37_KEY_COUNT];
    uint8_t key_down[SMK37_KEY_COUNT];
    uint8_t pad_down[SMK37_PAD_COUNT];
    uint8_t octave_buttons_down; // Bit 0: octave down held, bit 1: octave up held.
    uint32_t encoder_value[SMK37_ENCODER_COUNT];
    smk37_wheel_map pitch, modulation;
    smk37_wheel_calibration wheel_cal;
    uint8_t have_wheel_cal;
    uint8_t pedal_have_sent;
    uint16_t pedal_sent;
} smk37_map;

void smk37_map_init(smk37_map *m, uint8_t protocol);

// Reads the wheel calibration from the stock firmware's settings record (the SMK37_STOCK_SETTINGS_BYTES at
// SMK37_STOCK_SETTINGS_ADDRESS). Returns 1 and fills cal when the record holds a finished calibration, otherwise 0.
int smk37_wheel_calibration_from_stock(const uint8_t *record, size_t length, smk37_wheel_calibration *cal);

// Uses a wheel calibration instead of learning the wheels from their first readings. The modulation wheel can then
// be anywhere at power-on. Call before the first wheel event.
void smk37_map_set_wheel_calibration(smk37_map *m, const smk37_wheel_calibration *cal);

// Converts one scan event into at most one UMP message (1 or 2 words). Returns the number of words written, or 0
// when the event sends nothing. The octave buttons send nothing: each press moves the keys an octave, within
// SMK37_OCTAVE_MIN to SMK37_OCTAVE_MAX, and pressing both together returns them to octave 0. A key that is down
// when the octave changes still ends on the note it started. The browse buttons send nothing either; see
// smk37_map_browse_button.
size_t smk37_map_event(smk37_map *m, uint32_t event, uint32_t out[2]);

// Says whether an event is a browse button: -1 for back, +1 for forward, 0 for any other event. *down is then 1 for a
// press and 0 for a release.
int smk37_map_browse_button(const smk37_map *m, uint32_t event, int *down);

// Switches the protocol, and forgets every note that is down without sending anything. The host has reset its own
// state by changing protocol, so a Note Off sent in either protocol would be wrong. The wheels and pedal send their
// next reading even if it hasn't changed.
void smk37_map_set_protocol(smk37_map *m, uint8_t protocol);

// Release every note that is down, as UMP messages for the current protocol, so a host is not left with a stuck
// note when events were lost. Fills up to max_words and returns the words used.
size_t smk37_map_release_all(smk37_map *m, uint32_t *out, size_t max_words);

#ifdef __cplusplus
}
#endif

#endif
