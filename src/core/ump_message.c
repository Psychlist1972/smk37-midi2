// SPDX-License-Identifier: MIT
#include "ump_message.h"

uint8_t mu_ump_words_for_mt(uint8_t message_type)
{
    static const uint8_t words[16] = {
        1, 1, 1, 2, 2, 4, 1, 1,  // 0x0 to 0x7
        2, 2, 2, 3, 3, 4, 4, 4,  // 0x8 to 0xF
    };
    return words[message_type & 0xF];
}

static uint32_t m2_word0(uint8_t group, uint8_t status, uint8_t channel, uint8_t byte3, uint8_t byte4)
{
    return ((uint32_t)MU_MT_MIDI2_CV << 28) | ((uint32_t)(group & 0xF) << 24) |
           ((uint32_t)(status & 0xF) << 20) | ((uint32_t)(channel & 0xF) << 16) |
           ((uint32_t)byte3 << 8) | (uint32_t)byte4;
}

void mu_m2_note_on(uint8_t group, uint8_t channel, uint8_t note, uint16_t velocity16,
                   uint8_t attribute_type, uint16_t attribute_data, uint32_t out[2])
{
    out[0] = m2_word0(group, MU_M2_NOTE_ON, channel, note & 0x7F, attribute_type);
    out[1] = ((uint32_t)velocity16 << 16) | attribute_data;
}

void mu_m2_note_off(uint8_t group, uint8_t channel, uint8_t note, uint16_t velocity16,
                    uint8_t attribute_type, uint16_t attribute_data, uint32_t out[2])
{
    out[0] = m2_word0(group, MU_M2_NOTE_OFF, channel, note & 0x7F, attribute_type);
    out[1] = ((uint32_t)velocity16 << 16) | attribute_data;
}

void mu_m2_poly_pressure(uint8_t group, uint8_t channel, uint8_t note, uint32_t data32, uint32_t out[2])
{
    out[0] = m2_word0(group, MU_M2_POLY_PRESSURE, channel, note & 0x7F, 0);
    out[1] = data32;
}

void mu_m2_control_change(uint8_t group, uint8_t channel, uint8_t index, uint32_t data32, uint32_t out[2])
{
    out[0] = m2_word0(group, MU_M2_CONTROL_CHANGE, channel, index & 0x7F, 0);
    out[1] = data32;
}

void mu_m2_channel_pressure(uint8_t group, uint8_t channel, uint32_t data32, uint32_t out[2])
{
    out[0] = m2_word0(group, MU_M2_CHANNEL_PRESSURE, channel, 0, 0);
    out[1] = data32;
}

void mu_m2_pitch_bend(uint8_t group, uint8_t channel, uint32_t data32, uint32_t out[2])
{
    out[0] = m2_word0(group, MU_M2_PITCH_BEND, channel, 0, 0);
    out[1] = data32;
}

void mu_m2_program_change(uint8_t group, uint8_t channel, uint8_t program, int bank_valid,
                          uint8_t bank_msb, uint8_t bank_lsb, uint32_t out[2])
{
    // Option flags are bits 7..1 of the last byte of word 0 (all reserved); B is bit 0.
    out[0] = m2_word0(group, MU_M2_PROGRAM_CHANGE, channel, 0, bank_valid ? 1 : 0);
    out[1] = ((uint32_t)(program & 0x7F) << 24) | ((uint32_t)(bank_valid ? (bank_msb & 0x7F) : 0) << 8) |
             (uint32_t)(bank_valid ? (bank_lsb & 0x7F) : 0);
}

void mu_m2_registered_per_note(uint8_t group, uint8_t channel, uint8_t note, uint8_t index,
                               uint32_t data32, uint32_t out[2])
{
    out[0] = m2_word0(group, MU_M2_REGISTERED_PER_NOTE, channel, note & 0x7F, index);
    out[1] = data32;
}

void mu_m2_assignable_per_note(uint8_t group, uint8_t channel, uint8_t note, uint8_t index,
                               uint32_t data32, uint32_t out[2])
{
    out[0] = m2_word0(group, MU_M2_ASSIGNABLE_PER_NOTE, channel, note & 0x7F, index);
    out[1] = data32;
}

static uint32_t m1_word(uint8_t group, uint8_t status, uint8_t channel, uint8_t d1, uint8_t d2)
{
    return ((uint32_t)MU_MT_MIDI1_CV << 28) | ((uint32_t)(group & 0xF) << 24) |
           ((uint32_t)(status & 0xF) << 20) | ((uint32_t)(channel & 0xF) << 16) |
           ((uint32_t)(d1 & 0x7F) << 8) | (uint32_t)(d2 & 0x7F);
}

uint32_t mu_m1_note_on(uint8_t group, uint8_t channel, uint8_t note, uint8_t velocity7)
{
    return m1_word(group, 0x9, channel, note, velocity7);
}

uint32_t mu_m1_note_off(uint8_t group, uint8_t channel, uint8_t note, uint8_t velocity7)
{
    return m1_word(group, 0x8, channel, note, velocity7);
}

uint32_t mu_m1_poly_pressure(uint8_t group, uint8_t channel, uint8_t note, uint8_t pressure7)
{
    return m1_word(group, 0xA, channel, note, pressure7);
}

uint32_t mu_m1_control_change(uint8_t group, uint8_t channel, uint8_t index, uint8_t value7)
{
    return m1_word(group, 0xB, channel, index, value7);
}

uint32_t mu_m1_program_change(uint8_t group, uint8_t channel, uint8_t program)
{
    return m1_word(group, 0xC, channel, program, 0);
}

uint32_t mu_m1_channel_pressure(uint8_t group, uint8_t channel, uint8_t pressure7)
{
    return m1_word(group, 0xD, channel, pressure7, 0);
}

uint32_t mu_m1_pitch_bend(uint8_t group, uint8_t channel, uint16_t value14)
{
    return m1_word(group, 0xE, channel, (uint8_t)(value14 & 0x7F), (uint8_t)((value14 >> 7) & 0x7F));
}
