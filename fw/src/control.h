// SPDX-License-Identifier: MIT
// The control task: reads the keyboard's scan events and sends them to the host over USB.
#ifndef CONTROL_H
#define CONTROL_H

// Starts the scan hardware and the task that sends what it reports. Call once, after midi2_usb_init().
void control_start(void);

#endif
