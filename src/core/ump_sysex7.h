// SPDX-License-Identifier: MIT
// System Exclusive (7-bit) in Universal MIDI Packets: message type 0x3, Data 64, up to 6 bytes a packet
// (M2-104-UM v1.1.2, 7.7). The bytes are the message without its F0 and F7. Portable C99, no allocation.
#ifndef MU_UMP_SYSEX7_H
#define MU_UMP_SYSEX7_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The status nibble of a SysEx7 packet: bits 23..20 of word 0.
enum
{
    MU_SYSEX7_COMPLETE = 0x0,
    MU_SYSEX7_START = 0x1,
    MU_SYSEX7_CONTINUE = 0x2,
    MU_SYSEX7_END = 0x3,
};

// Words needed for a message of length bytes: two per packet, and one packet even when it is empty.
size_t mu_sysex7_words_for(size_t length);

// Writes the message as packets on group. Bytes above 0x7F are masked to 7 bits. Returns the word count, or 0 when
// capacity is too small.
size_t mu_sysex7_packets(uint8_t group, const uint8_t *data, size_t length, uint32_t *out, size_t capacity);

// Puts a message back together from its packets, for one group at a time.
typedef struct
{
    uint8_t *buffer;
    size_t capacity;
    size_t length;      // bytes so far, or of the finished message
    uint8_t group;      // the group of the message being read
    uint8_t active;     // 1 between a start packet and its end packet
    uint8_t skipping;   // 1 while the rest of a message that did not fit is ignored
    uint32_t dropped;   // messages that did not fit or arrived broken
} mu_sysex7_reader;

void mu_sysex7_reader_init(mu_sysex7_reader *r, uint8_t *buffer, size_t capacity);

// Takes one SysEx7 packet. Returns 1 when it finishes a message, which is then buffer[0 .. length - 1] until the next
// call. A message too long for the buffer, one with a packet that says it holds more than 6 bytes, a continue or end
// with no start, and a start that cuts off an unfinished message are counted in dropped and never returned.
int mu_sysex7_reader_add(mu_sysex7_reader *r, uint32_t word0, uint32_t word1);

#ifdef __cplusplus
}
#endif

#endif
