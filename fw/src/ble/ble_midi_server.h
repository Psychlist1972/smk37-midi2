// SPDX-License-Identifier: MIT
// BLE MIDI for the SMK-37: a GATT server on the AC79 Bluetooth stack that carries the keyboard's UMP to a central, on
// the UMP characteristic or the MIDI 1.0 characteristic of the MIDI Service. The protocol work (one characteristic at
// a time, discovery, packing) is in the portable core (ble_peripheral.c). This file is the glue to the stack, modeled
// on the SDK's apps/common/ble/le_trans_data.c (Apache-2.0).
#ifndef BLE_MIDI_SERVER_H
#define BLE_MIDI_SERVER_H

#include "typedef.h"
#include "core/load_report.h"

struct sys_event;

// Starts the Bluetooth stack and the sender task. Call once from app_main. Advertising starts when the stack is up.
void ble_midi_server_init(void);

// Passes a system event to the server. Call it from app_default_event_handler. Returns 0.
int ble_midi_server_event(struct sys_event *event);

// The protocol channel messages should be made in (MU_PROTOCOL_MIDI1 or MU_PROTOCOL_MIDI2), or 0 when no central is
// ready to receive them: nobody is connected or subscribed, or the central has not yet discovered the endpoint.
u32 ble_midi_server_protocol(void);

// Queues whole UMP messages for the central. Safe from any task, not from an interrupt. Returns the number of words
// queued.
u32 ble_midi_server_send(const u32 *words, u32 count);

// Fills the Bluetooth fields of a load report with what the sender did since the last report, then starts over.
void ble_midi_server_report(u32 values[SMK37_LOAD_FIELDS]);

#endif
