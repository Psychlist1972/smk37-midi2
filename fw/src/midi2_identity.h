// SPDX-License-Identifier: MIT
// What the SMK-37 tells the host about itself: USB strings and UMP Endpoint identity.
#ifndef MIDI2_IDENTITY_H
#define MIDI2_IDENTITY_H

#include "core/ump_endpoint.h"

// USB string descriptor indexes. 0 to 3 are fixed by the SDK stack (language, manufacturer, product, serial).
#define MIDI2_STR_MANUFACTURER      1
#define MIDI2_STR_PRODUCT           2
#define MIDI2_STR_SERIAL            3
#define MIDI2_STR_INTERFACE         4
// One name per Group Terminal Block, from here up, in group order.
#define MIDI2_STR_FIRST_BLOCK       5

// The panel is split into one block per part: the keys (with the wheels and pedal), the pads, and the faders,
// encoders and buttons. Block n is on UMP group n, and both its Group Terminal Block and its function block are
// called midi2_block_names[n].
#define MIDI2_BLOCK_COUNT           3

// Prototype IDs from the pid.codes test range. Not for anything that ships.
#define MIDI2_USB_VID               0x1209
#define MIDI2_USB_PID               0x0001

extern const char midi2_manufacturer_name[];
extern const char midi2_product_name[];
extern const char midi2_interface_name[];
extern const char *const midi2_block_names[MIDI2_BLOCK_COUNT];

// This unit's ID: the first 8 bytes of the flash chip's unique ID as 16 uppercase hex digits. It is the USB serial
// number and the UMP Product Instance Id, so two keyboards are told apart. Returns 0, with out empty, when the flash
// driver has no ID.
#define MIDI2_UNIT_ID_CHARS 16
int midi2_unit_id(char out[MIDI2_UNIT_ID_CHARS + 1]);

// Reads the unit ID into the Endpoint identity. Call once at start-up, before USB or Bluetooth starts.
void midi2_identity_init(void);

const mu_endpoint_config *midi2_endpoint_config(void);

#if SMK37_BLE
// The same endpoint for a Bluetooth LE central. With with_jr it also says it can send JR Timestamps, for a sender with
// a clock to make them from. USB keeps midi2_endpoint_config, which doesn't send them.
const mu_endpoint_config *midi2_ble_endpoint_config(int with_jr);
#endif

#endif
