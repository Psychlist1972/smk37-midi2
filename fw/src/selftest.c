// SPDX-License-Identifier: MIT
// Bring-up aid: plays a short phrase over USB so a host sees traffic without any keys, faders or pads read. It sends
// 16-bit velocities and a 32-bit controller sweep in the MIDI 2.0 Protocol, and 7-bit values in the MIDI 1.0
// Protocol, whichever the host has chosen.
#include "app_config.h"

#include "system/includes.h"
#include "os/os_api.h"

#include "selftest.h"
#include "usb/midi2_usb.h"
#include "core/keyboard_map.h"

#define SELFTEST_CHANNEL        0
#define SELFTEST_GROUP          0

static void selftest_task(void *p)
{
    static const u8 notes[] = {60, 64, 67, 72};
    u32 step = 0;

    for (;;) {
        os_time_dly(50);

        if (!midi2_usb_mode()) {
            continue;
        }

        const mu_keyboard_output out = {SELFTEST_GROUP, SELFTEST_CHANNEL, (u8)midi2_usb_protocol()};
        const u8 note = notes[step % sizeof(notes)];
        // A 10-bit reading, as the key scan will give, from soft to hard. The core scales it up.
        const u32 reading = 64 + (step * 97) % 960;
        u32 words[2];

        u32 count = (u32)mu_kbd_note_on(&out, note, reading, 10, words);
        midi2_usb_send(words, count);

        // Controller 74 sweeps through its range while the note sounds.
        for (u32 i = 1; i <= 4; i++) {
            os_time_dly(10);
            count = (u32)mu_kbd_control_change(&out, 74, (i * 1023) / 4, 10, words);
            midi2_usb_send(words, count);
        }

        count = (u32)mu_kbd_note_off(&out, note, 512, 10, words);
        midi2_usb_send(words, count);
        step++;
    }
}

void selftest_start(void)
{
    os_task_create(selftest_task, NULL, 10, 600, 0, "selftest");
}
