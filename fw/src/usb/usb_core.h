// SPDX-License-Identifier: MIT
// The parts of the SDK's USB device support that the MIDI class needs, in a form that has only this class: device
// and string descriptors, controller start-up, the control-request filter and the connect and disconnect events.
#ifndef USB_CORE_H
#define USB_CORE_H

#include "typedef.h"

// The one bulk endpoint number, used in both directions.
#define MIDI2_EP    1

// Starts the controller with the descriptors that midi2_usb_start() just registered.
void midi2_usb_core_init(u8 usb_id);

// Stops the controller and gives its resources back.
void midi2_usb_core_hold(u8 usb_id);

#endif
