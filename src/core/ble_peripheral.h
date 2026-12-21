// SPDX-License-Identifier: MIT
// The connection logic of a BLE MIDI peripheral, kept apart from the Bluetooth stack so it can be tested on a host.
// It's based on a draft of the Bluetooth LE MIDI 2.0 specification, and will change to match the published one. What
// it does:
//   - one MIDI characteristic at a time: a second subscription is refused with ATT error 0x80,
//   - on the UMP characteristic, the central discovers the endpoint first and the peripheral then starts in the MIDI 1.0
//     Protocol until the central asks for MIDI 2.0,
//   - UMP stream state is reset on every connection and every new subscription.
// Not thread safe: the caller locks. Portable C99, no allocation.
#ifndef MU_BLE_PERIPHERAL_H
#define MU_BLE_PERIPHERAL_H

#include <stddef.h>
#include <stdint.h>

#include "ump_endpoint.h"
#include "ump_queue.h"

#ifdef __cplusplus
extern "C" {
#endif

// The ATT error a peripheral returns when a second MIDI characteristic is subscribed (Application Error).
#define MU_BLE_ATT_APPLICATION_ERROR 0x80

// The ATT payload before the central negotiates a larger MTU: the default MTU of 23 minus 3.
#define MU_BLE_DEFAULT_PAYLOAD 20

typedef enum
{
    MU_BLE_CHARACTERISTIC_NONE = 0,
    MU_BLE_CHARACTERISTIC_UMP = 1,
    MU_BLE_CHARACTERISTIC_MIDI1 = 2,
} mu_ble_characteristic;

typedef struct
{
    mu_endpoint endpoint;
    uint16_t payload;      // bytes in one notification
    uint8_t subscribed;    // mu_ble_characteristic
    uint8_t discovered;    // UMP characteristic: an Endpoint Discovery has arrived since the subscription
    uint8_t carry_valid;   // MIDI 1.0 characteristic: carry is a message that did not fit the last packet
    uint32_t carry;
} mu_ble_peripheral;

// Sets up the state for a new connection. Also the way to reset after one ends. config must outlive the peripheral.
void mu_blep_connected(mu_ble_peripheral *p, const mu_endpoint_config *config);

// The ATT payload the central negotiated (the MTU minus 3). Values under MU_BLE_DEFAULT_PAYLOAD are raised to it.
void mu_blep_set_payload(mu_ble_peripheral *p, size_t payload);

// The central wrote the Client Characteristic Configuration of a characteristic. Returns 0, or
// MU_BLE_ATT_APPLICATION_ERROR when the other characteristic is already subscribed (and nothing changes). Bit 0 of
// value is notifications; every other bit is ignored because the characteristics do not indicate.
int mu_blep_write_ccc(mu_ble_peripheral *p, mu_ble_characteristic which, uint16_t value);

// What a read of that characteristic's Client Characteristic Configuration returns.
uint16_t mu_blep_read_ccc(const mu_ble_peripheral *p, mu_ble_characteristic which);

// The central wrote to the UMP characteristic. Replies to its UMP Stream messages go in replies (UMP words), as many
// as fit; returns the word count. A malformed message and everything after it in the payload are ignored. Writes
// while the UMP characteristic is not subscribed are ignored, since no reply could be sent.
size_t mu_blep_receive_ump(mu_ble_peripheral *p, const uint8_t *bytes, size_t count, uint32_t *replies,
                           size_t replies_capacity);

// The protocol to make channel messages in (MU_PROTOCOL_MIDI1 or MU_PROTOCOL_MIDI2), or 0 when they may not be sent
// yet: nothing is subscribed, or the central has not discovered the endpoint on the UMP characteristic.
uint8_t mu_blep_protocol(const mu_ble_peripheral *p);

// Whether this endpoint sends JR Timestamps and JR Clocks (ble_jr.h): the UMP characteristic is subscribed, and the
// central asked for them in a Stream Configuration Request and the endpoint's configuration says it can.
int mu_blep_sends_jr(const mu_ble_peripheral *p);

// Puts messages in a queue for mu_blep_next_notification: each after a JR Timestamp of jr_time when mu_blep_sends_jr,
// as they are otherwise. Returns the number of words of words accepted.
size_t mu_blep_queue(const mu_ble_peripheral *p, mu_ump_queue *queue, uint16_t jr_time, const uint32_t *words,
                     size_t count);

// Takes messages from the queue and writes one notification for the subscribed characteristic into out. Returns the
// byte count, or 0 when there is nothing to send or nothing is subscribed. The payload is at most the negotiated
// payload and at most out_capacity. For the MIDI 1.0 characteristic, only MIDI 1.0 messages are sent, stamped with
// timestamp_ms (13 bits are used), and anything else is dropped. On the UMP characteristic, when mu_blep_sends_jr,
// the notification starts with a JR Timestamp and each message has one (see mu_ble_ump_take_timed_payload); when not,
// any JR Timestamps still in the queue from before are left out.
size_t mu_blep_next_notification(mu_ble_peripheral *p, mu_ump_queue *queue, uint16_t timestamp_ms, uint8_t *out,
                                 size_t out_capacity);

#ifdef __cplusplus
}
#endif

#endif
