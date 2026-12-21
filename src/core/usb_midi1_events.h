// SPDX-License-Identifier: MIT
// USB MIDI 1.0 event packets (USB Device Class Definition for MIDI Devices v1.0, table 4-1), for the alternate
// setting 0 of the MIDIStreaming interface. Portable C99, no allocation.
#ifndef MU_USB_MIDI1_EVENTS_H
#define MU_USB_MIDI1_EVENTS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Turns one MIDI 1.0 UMP into a 4-byte USB MIDI 1.0 event packet: a Channel Voice message (message type 2) or a
// System Common or System Real Time message (message type 1). The UMP Group becomes the cable number. Returns 4, or 0
// for anything else (other message types, System Exclusive, status bytes with no defined meaning, or a status byte
// that does not belong to the message type).
size_t mu_usb_midi1_event_from_ump(uint32_t word0, uint8_t out[4]);

#ifdef __cplusplus
}
#endif

#endif
