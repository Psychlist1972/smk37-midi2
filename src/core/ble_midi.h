// SPDX-License-Identifier: MIT
// MIDI over Bluetooth Low Energy: the framing of the Universal MIDI Packet characteristic and of the MIDI 1.0
// characteristic. The UMP characteristic is based on a draft of the Bluetooth LE MIDI 2.0 specification, and will
// change to match the published one. The MIDI 1.0 characteristic follows BLE MIDI 1.0 (RP-052). It does no
// Bluetooth: the firmware hands it payloads. Portable C99, no allocation.
#ifndef MU_BLE_MIDI_H
#define MU_BLE_MIDI_H

#include <stddef.h>
#include <stdint.h>

#include "ump_queue.h"

#ifdef __cplusplus
extern "C" {
#endif

// UUIDs in the order they are written in text (most significant byte first). Bluetooth stacks usually want them
// reversed.
extern const uint8_t mu_ble_midi_service_uuid[16];         // 03B80E5A-EDE8-4B33-A751-6CE34EC4C700
extern const uint8_t mu_ble_midi1_characteristic_uuid[16]; // 7772E5DB-3868-4112-A1A9-F2669D106BF3
extern const uint8_t mu_ble_ump_characteristic_uuid[16];   // C3B10ECF-88F5-4F7D-BFFA-8AD2C91FBAFE

// The largest UMP is 4 words. A payload this small can always carry one whole message.
#define MU_BLE_UMP_LARGEST_MESSAGE_BYTES 16

// ---- UMP characteristic -------------------------------------------------------------------------------------------
// The ATT payload is UMP words with no header or other framing, each word most significant byte first. Several
// messages may share one payload, but a message is never split across two.

// Writes words as bytes. Returns the byte count (4 per word).
size_t mu_ble_ump_pack(const uint32_t *words, size_t word_count, uint8_t *out);

// Takes whole messages from the front of the queue that fit in payload_size bytes and writes them to out. Returns
// the byte count. A message that does not fit stays in the queue for the next payload. Returns 0 when the queue is
// empty or payload_size is too small for the first message.
size_t mu_ble_ump_take_payload(mu_ump_queue *queue, size_t payload_size, uint8_t *out);

// With JR Timestamps (ble_jr.h), every message in the queue follows a JR Timestamp of when it was made, and the two
// come out together.

// Adds each message in words to the queue after a JR Timestamp of jr_time. A message goes in with its timestamp or
// not at all. Stops at the first message that is incomplete, has an unknown size, or does not fit, and counts it and
// every message after it in the queue's dropped count, as mu_ump_queue_push does. Returns the number of words of
// words accepted, not counting the timestamps.
size_t mu_ble_ump_queue_timed(mu_ump_queue *queue, uint16_t jr_time, const uint32_t *words, size_t count);

// mu_ble_ump_take_payload for a queue filled by mu_ble_ump_queue_timed. With timestamps, every payload starts with a
// JR Timestamp, so a receiver never needs one from an earlier payload. A timestamp equal to the one before it in the
// same payload is left out, since UMP lets messages meant for the same time share one. A message with no timestamp
// in front of it in the queue goes without one. Without timestamps, the queue's JR Timestamps are left out: they were
// made while the stream had them.
size_t mu_ble_ump_take_timed_payload(mu_ump_queue *queue, size_t payload_size, int with_timestamps, uint8_t *out);

// Reads the messages in a received payload. A byte sequence that is not a whole valid message ends the parse: it
// and everything after it in the same payload are discarded. Writes up to max_words words of whole messages and
// returns the number written. If *malformed is not NULL it is set to 1 when something was discarded for being
// malformed (not for lack of room in out).
size_t mu_ble_ump_unpack(const uint8_t *bytes, size_t byte_count, uint32_t *out, size_t max_words, int *malformed);

// ---- MIDI 1.0 characteristic --------------------------------------------------------------------------------------
// A packet is a header byte (bit 7 set, then the high 6 bits of a 13-bit millisecond timestamp), then for each
// message a timestamp byte (bit 7 set, then the low 7 bits) and the whole message with its status byte. This
// encoder never uses running status and cannot send System Exclusive.

typedef struct
{
    uint8_t *buffer;
    size_t capacity;      // ATT payload size: the negotiated MTU minus 3
    size_t length;        // bytes used, including the header byte once there is a message
    uint16_t timestamp;   // 13 bits, of the first message
    uint8_t last_low;     // low 7 bits of the newest message's timestamp
} mu_ble1_packet;

void mu_ble1_packet_begin(mu_ble1_packet *p, uint8_t *buffer, size_t capacity);

// Adds one message (1 to 3 bytes, starting with its status byte). The receiver rebuilds the timestamp from the
// header's high bits and each message's low bits, and adds one to the high part if the low bits go down, so a
// message is refused (returns 0) if its timestamp is in a different high part than the first one or lower than the
// last one in this packet: send the packet and begin another. Returns 1 when added, 0 when it does not fit or must
// start a new packet, and -1 when the message is not valid or is System Exclusive.
int mu_ble1_packet_add(mu_ble1_packet *p, uint16_t timestamp_ms, const uint8_t *message, size_t length);

// Converts one MIDI 1.0 UMP (message type 2 channel voice, or message type 1 system common or real time) and adds it.
// Same returns, and -1 for any other kind of UMP, which has no MIDI 1.0 characteristic form here.
int mu_ble1_packet_add_ump(mu_ble1_packet *p, uint16_t timestamp_ms, uint32_t word0);

// ---- When to hand the stack a notification ---------------------------------------------------------------------------

// Whether a sender should keep what it has to send a little longer, rather than hand it to the Bluetooth stack now.
// A link carries only a few notifications per connection event. A sender that hands over every message as its own
// small notification, such as each step of a moving wheel, fills the stack's buffer faster than the link empties it,
// and every message then waits several intervals there. Holding while the stack still has bytes from an earlier
// notification lets what comes in meanwhile go out packed into one notification instead.
//   stack_backlog: bytes from earlier notifications still in the stack's buffer
//   pending_bytes: what is waiting to be sent; payload: the most one notification carries
//   held_us: how long it has been held so far; hold_limit_us: the longest it may be held, about one connection
//   interval, so a stack that never reports an empty buffer can't stop the sender
// Holds only while the stack has a backlog, there's less than a full notification waiting, and the limit isn't up.
int mu_ble_hold(size_t stack_backlog, size_t pending_bytes, size_t payload, uint32_t held_us, uint32_t hold_limit_us);

#ifdef __cplusplus
}
#endif

#endif
