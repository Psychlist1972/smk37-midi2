// SPDX-License-Identifier: MIT
// USB MIDI 2.0 device class for the AC79 USB stack: one MIDIStreaming interface with alternate setting 0 (USB MIDI
// 1.0) and alternate setting 1 (USB MIDI 2.0, UMP). Modeled on the SDK's cdc.c and hid.c class drivers (Apache-2.0).
#ifndef MIDI2_USB_H
#define MIDI2_USB_H

#include "typedef.h"

// Brings the class up on a controller when the host connects, and takes it down when it goes away.
void midi2_usb_start(u8 usb_id);
void midi2_usb_stop(u8 usb_id);

// Creates the class's task. Call once, before any host can connect.
void midi2_usb_init(void);

// What the host has selected: 0 nothing usable yet, 1 USB MIDI 1.0 (alternate setting 0), 2 UMP (alternate setting 1).
u32 midi2_usb_mode(void);

// For mode 2, the protocol the host chose with a Stream Configuration Request: MU_PROTOCOL_MIDI1 or MU_PROTOCOL_MIDI2.
// For mode 1 always MU_PROTOCOL_MIDI1.
u32 midi2_usb_protocol(void);

// Queues whole UMP messages for the host. Safe from any task, not from an interrupt. In mode 1 only MIDI 1.0
// Channel Voice, System Common and Real Time messages are sent. Returns the number of words queued.
u32 midi2_usb_send(const u32 *words, u32 count);

// Messages from the host other than UMP Stream and Utility messages, in mode 2 only. Takes the oldest one into out and
// returns its word count, or 0 when there is none. They are dropped when the host restarts the interface.
u32 midi2_usb_receive(u32 out[4]);

// Called from the USB task when messages for midi2_usb_receive arrive. Set it once, before a host connects.
void midi2_usb_set_host_notify(void (*notify)(void));

#endif
