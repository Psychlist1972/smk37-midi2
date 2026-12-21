// SPDX-License-Identifier: MIT
// Universal MIDI Packet builders and field helpers (M2-104-UM v1.1.2). Portable C99, no allocation.
// Every builder writes whole 32-bit words in UMP bit order, most significant bit first. Byte order on a
// transport is the transport's business (USB sends each word least significant byte first).
#ifndef MU_UMP_MESSAGE_H
#define MU_UMP_MESSAGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum
{
    MU_MT_UTILITY = 0x0,
    MU_MT_SYSTEM = 0x1,
    MU_MT_MIDI1_CV = 0x2,
    MU_MT_DATA64 = 0x3,
    MU_MT_MIDI2_CV = 0x4,
    MU_MT_DATA128 = 0x5,
    MU_MT_FLEX_DATA = 0xD,
    MU_MT_STREAM = 0xF,
};

// MIDI 2.0 channel voice status nibbles (message type 0x4).
enum
{
    MU_M2_REGISTERED_PER_NOTE = 0x0,
    MU_M2_ASSIGNABLE_PER_NOTE = 0x1,
    MU_M2_NOTE_OFF = 0x8,
    MU_M2_NOTE_ON = 0x9,
    MU_M2_POLY_PRESSURE = 0xA,
    MU_M2_CONTROL_CHANGE = 0xB,
    MU_M2_PROGRAM_CHANGE = 0xC,
    MU_M2_CHANNEL_PRESSURE = 0xD,
    MU_M2_PITCH_BEND = 0xE,
};

// UMP packet size in 32-bit words for a message type (table 3-1 of the USB MIDI 2.0 class specification,
// which repeats the UMP specification).
uint8_t mu_ump_words_for_mt(uint8_t message_type);

static inline uint8_t mu_ump_mt(uint32_t word0) { return (uint8_t)(word0 >> 28); }
static inline uint8_t mu_ump_group(uint32_t word0) { return (uint8_t)((word0 >> 24) & 0xF); }

// UMP Stream messages (message type 0xF): form is bits 27..26, status is bits 25..16.
static inline uint8_t mu_stream_form(uint32_t word0) { return (uint8_t)((word0 >> 26) & 0x3); }
static inline uint16_t mu_stream_status(uint32_t word0) { return (uint16_t)((word0 >> 16) & 0x3FF); }

// MIDI 2.0 Protocol channel voice messages. Each writes two words. Group and channel are 0 to 15.
void mu_m2_note_on(uint8_t group, uint8_t channel, uint8_t note, uint16_t velocity16,
                   uint8_t attribute_type, uint16_t attribute_data, uint32_t out[2]);
void mu_m2_note_off(uint8_t group, uint8_t channel, uint8_t note, uint16_t velocity16,
                    uint8_t attribute_type, uint16_t attribute_data, uint32_t out[2]);
void mu_m2_poly_pressure(uint8_t group, uint8_t channel, uint8_t note, uint32_t data32, uint32_t out[2]);
void mu_m2_control_change(uint8_t group, uint8_t channel, uint8_t index, uint32_t data32, uint32_t out[2]);
void mu_m2_channel_pressure(uint8_t group, uint8_t channel, uint32_t data32, uint32_t out[2]);
// Pitch bend is unsigned bipolar and centered at 0x80000000.
void mu_m2_pitch_bend(uint8_t group, uint8_t channel, uint32_t data32, uint32_t out[2]);
void mu_m2_program_change(uint8_t group, uint8_t channel, uint8_t program, int bank_valid,
                          uint8_t bank_msb, uint8_t bank_lsb, uint32_t out[2]);
void mu_m2_registered_per_note(uint8_t group, uint8_t channel, uint8_t note, uint8_t index,
                               uint32_t data32, uint32_t out[2]);
void mu_m2_assignable_per_note(uint8_t group, uint8_t channel, uint8_t note, uint8_t index,
                               uint32_t data32, uint32_t out[2]);

// MIDI 1.0 Protocol channel voice messages in a UMP (message type 0x2). Each returns one word.
// Data bytes are masked to 7 bits.
uint32_t mu_m1_note_on(uint8_t group, uint8_t channel, uint8_t note, uint8_t velocity7);
uint32_t mu_m1_note_off(uint8_t group, uint8_t channel, uint8_t note, uint8_t velocity7);
uint32_t mu_m1_poly_pressure(uint8_t group, uint8_t channel, uint8_t note, uint8_t pressure7);
uint32_t mu_m1_control_change(uint8_t group, uint8_t channel, uint8_t index, uint8_t value7);
uint32_t mu_m1_program_change(uint8_t group, uint8_t channel, uint8_t program);
uint32_t mu_m1_channel_pressure(uint8_t group, uint8_t channel, uint8_t pressure7);
uint32_t mu_m1_pitch_bend(uint8_t group, uint8_t channel, uint16_t value14);

#ifdef __cplusplus
}
#endif

#endif
