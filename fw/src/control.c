// SPDX-License-Identifier: MIT
// Takes the events the scan interrupts queue and sends them to the host as UMP, in whichever protocol the host chose.
// This is the only task that touches the mapping state.
#include "app_config.h"

#include "system/includes.h"
#include "os/os_api.h"

#include "control.h"
#include "display.h"
#include "midi2_identity.h"
#include "perf.h"
#include "scan_hw.h"
#include "usb/midi2_usb.h"
#if SMK37_BLE
#include "ble/ble_midi_server.h"
#endif
#include "core/ci_browser.h"
#include "core/load_report.h"
#include "core/note_guard.h"
#include "core/smk37_map.h"
#include "core/ump_endpoint.h"
#include "core/wheel_noise.h"
#include "asm/sfc_norflash_api.h"

#define CONTROL_PRIORITY   20   // Under the USB task (22 is numerically higher, so the USB task wins), over the self-test.
#define CONTROL_STACK      1024 // In 4-byte units.
#define RELEASE_WORDS      (2 * (SMK37_KEY_COUNT + SMK37_PAD_COUNT))
#define MS_PER_TICK        (1000 / OS_TICKS_PER_SEC)
#define USB_MODE_UMP       2u   // midi2_usb_mode: the host selected alternate setting 1

enum { TRANSPORT_NONE = 0, TRANSPORT_USB = 1, TRANSPORT_BLE = 2 };

static smk37_map g_map;
static u32 g_transport;   // Where messages go. Written and read only by the control task.
static mu_note_guard g_guard;   // Note Offs the transport had no room for. Control task only.

// The program browser (core/ci_browser.h), on buttons 2 and 3. Control task only. It needs replies from the host, and
// those only come in from a USB host that selected UMP, so it runs only then.
static smk37_ci_browser g_ci;
static u32 g_ci_shown;   // g_ci.revision when the display was last given the browser's text

// The wheels' raw sample stream (core/wheel_noise.h). Control task only.
static struct {
    u8 active;
    u32 start_tick;
    u32 end_tick;
    u32 unsent;
    smk37_noise_packer packer;
} g_noise;

static size_t transport_send(void *context, const uint32_t *words, size_t count)
{
    (void)context;
#if SMK37_BLE
    if (g_transport == TRANSPORT_BLE) {
        return ble_midi_server_send(words, (u32)count);
    }
#endif
    return midi2_usb_send(words, (u32)count);
}

// The keyboard's notes, controllers and pressure. A Note Off the transport can't take yet goes out once it can.
static void send_words(const u32 *words, size_t count)
{
    if (count) {
        mu_note_guard_send(&g_guard, words, count, transport_send, NULL);
    }
}

#if SMK37_DEBUG_RAW
// Tuning aid, not for the shipping image: the wheels' readings as 15-bit controllers 110 and 111 on channel 16, so
// their rest and end positions can be read in a MIDI monitor. A reading is in 1/SMK37_WHEEL_SCALE ADC counts, so the
// top 15 bits of a MIDI 2.0 value divided by 32 are ADC counts.
#include "core/keyboard_map.h"

static void send_raw_wheel(u32 event, u32 protocol)
{
    if (SMK37_EVENT_KIND(event) != SMK37_EV_FADER || SMK37_EVENT_ID(event) < 4) {
        return;
    }
    const mu_keyboard_output out = {0, 15, (u8)protocol};
    const u32 raw = SMK37_EVENT_VALUE(event);
    u32 words[2];
    const size_t count = mu_kbd_control_change(&out, (u8)(106 + SMK37_EVENT_ID(event)),
                                               raw > SMK37_WHEEL_MAX ? SMK37_WHEEL_MAX : raw, 15, words);
    send_words(words, count);
}
#endif

// The host that gets the messages: USB when a host has the interface open, otherwise a BLE central that has subscribed
// and is ready for them. USB wins when both are there.
static void current_target(u32 *transport, u32 *protocol)
{
    *transport = TRANSPORT_NONE;
    *protocol = 0;
    if (midi2_usb_mode()) {
        *transport = TRANSPORT_USB;
        *protocol = midi2_usb_protocol();
        return;
    }
#if SMK37_BLE
    const u32 ble_protocol = ble_midi_server_protocol();
    if (ble_protocol) {
        *transport = TRANSPORT_BLE;
        *protocol = ble_protocol;
    }
#endif
}

// The factory wheel calibration, from the stock firmware's settings, which no image built here writes over. Without
// it the map learns the wheels from their first readings. The record is plain data in flash; norflash_origin_read is
// the raw read, in case norflash_read treats the address as part of the encrypted code area.
static void load_wheel_calibration(void)
{
    u8 record[SMK37_STOCK_SETTINGS_BYTES];
    smk37_wheel_calibration cal;

    memset(record, 0, sizeof record);
    norflash_read(NULL, record, sizeof record, SMK37_STOCK_SETTINGS_ADDRESS);
    if (!smk37_wheel_calibration_from_stock(record, sizeof record, &cal)) {
        memset(record, 0, sizeof record);
        norflash_origin_read(record, SMK37_STOCK_SETTINGS_ADDRESS, sizeof record);
        if (!smk37_wheel_calibration_from_stock(record, sizeof record, &cal)) {
            return;
        }
    }
    smk37_map_set_wheel_calibration(&g_map, &cal);
}

// ---- the raw sample stream: the wheels, or two pads ----

// The stream goes to a USB host that uses the MIDI 2.0 Protocol, on the keyboard's group.
static u32 noise_host_ok(u32 protocol)
{
    return g_transport == TRANSPORT_USB && protocol == MU_PROTOCOL_MIDI2;
}

static void noise_send_pairs(void)
{
    u32 pair;
    while (smk37_hw_noise_pop(&pair)) {
        u32 words[4];
        const u32 count = (u32)smk37_noise_add(&g_noise.packer, (u16)(pair & 0x3FF), (u16)((pair >> 16) & 0x3FF), words);
        if (count) {
            g_noise.unsent += (count - midi2_usb_send(words, count)) / 2;
        }
    }
}

static void noise_report(u32 reason, u32 pairs, u32 lost, u32 ms)
{
    const smk37_noise_summary summary = {(u8)reason, pairs, lost, g_noise.unsent, ms};
    u32 words[SMK37_NOISE_REPORT_WORDS];
    midi2_usb_send(words, (u32)smk37_noise_report(g_map.key_group, &summary, words));
}

static void noise_finish(u32 reason)
{
    smk37_hw_noise_stop();
    if (reason != SMK37_NOISE_HOST_GONE) {
        noise_send_pairs();
    }
    noise_report(reason, smk37_hw_noise_pairs(), smk37_hw_noise_lost(), (os_time_get() - g_noise.start_tick) * MS_PER_TICK);
    g_noise.active = 0;
}

static void noise_start(const smk37_noise_request *request, u32 protocol)
{
    if (g_noise.active) {
        noise_finish(SMK37_NOISE_STOPPED);
    }
    if (!noise_host_ok(protocol)) {
        g_noise.unsent = 0;
        noise_report(SMK37_NOISE_REFUSED, 0, 0, 0);
        return;
    }
    u32 words[SMK37_NOISE_STARTED_WORDS];
    midi2_usb_send(words, (u32)smk37_noise_started(g_map.key_group, request, words));
    smk37_noise_packer_init(&g_noise.packer, g_map.key_group);
    g_noise.unsent = 0;
    g_noise.start_tick = os_time_get();
    g_noise.end_tick = g_noise.start_tick + request->seconds * OS_TICKS_PER_SEC;
    g_noise.active = 1;
    smk37_hw_noise_start(request->pads, request->first_pad, request->second_pad);
}

static void noise_run(u32 protocol)
{
    if (!g_noise.active) {
        return;
    }
    if (!noise_host_ok(protocol)) {
        noise_finish(SMK37_NOISE_HOST_GONE);
        return;
    }
    noise_send_pairs();
    if ((int)(os_time_get() - g_noise.end_tick) >= 0) {
        noise_finish(SMK37_NOISE_FINISHED);
    }
}

// ---- the program browser ----

static u32 ci_now_ms(void)
{
    return os_time_get() * MS_PER_TICK;
}

static u32 ci_host_ok(void)
{
    return g_transport == TRANSPORT_USB && midi2_usb_mode() == USB_MODE_UMP;
}

static void ci_send(const u32 *words, size_t count)
{
    if (count && ci_host_ok()) {
        midi2_usb_send(words, (u32)count);
    }
}

// A seed for the browser's MUID, which MIDI-CI wants to differ from one power-on to the next: the unit ID, the
// hardware random number register and the time since power-on.
static u32 ci_seed(void)
{
    char id[MIDI2_UNIT_ID_CHARS + 1];
    u32 hash = 2166136261u;

    if (midi2_unit_id(id)) {
        for (const char *c = id; *c; c++) {
            hash = (hash ^ (u8)*c) * 16777619u;
        }
    }
    return hash ^ rand32() ^ (os_time_get() * 2654435761u);
}

static void ci_init(void)
{
    const mu_endpoint_config *config = midi2_endpoint_config();
    smk37_ci_identity identity;

    memcpy(identity.manufacturer, config->manufacturer_id, sizeof identity.manufacturer);
    identity.family = config->device_family;
    identity.model = config->device_model;
    memcpy(identity.version, config->software_revision, sizeof identity.version);
    identity.function_block = 0;   // Keyboard
    smk37_ci_init(&g_ci, g_map.key_group, g_map.key_channel, MU_PROTOCOL_MIDI2, &identity, ci_seed());
    g_ci_shown = g_ci.revision;
}

static void ci_button(int direction, int down)
{
    if (!ci_host_ok()) {
        if (down) {
            // Shown until the browser has something new to say, which a new host brings.
            display_set_program("NEEDS USB MIDI 2.0", NULL, NULL);
        }
        return;
    }
    u32 words[SMK37_CI_OUT_WORDS];
    ci_send(words, smk37_ci_button(&g_ci, direction, down, ci_now_ms(), words, SMK37_CI_OUT_WORDS));
}

static void ci_run(void)
{
    if (ci_host_ok()) {
        u32 words[SMK37_CI_OUT_WORDS];
        ci_send(words, smk37_ci_tick(&g_ci, ci_now_ms(), words, SMK37_CI_OUT_WORDS));
    }
    if (g_ci.revision != g_ci_shown) {
        char status[SMK37_CI_STATUS_BYTES];
        char title[SMK37_CI_TITLE_BYTES];
        char line1[DISPLAY_LINE_CHARS + 1];
        char line2[DISPLAY_LINE_CHARS + 1];

        g_ci_shown = g_ci.revision;
        smk37_ci_describe(&g_ci, status, title);
        smk37_ci_wrap(title, DISPLAY_LINE_CHARS, line1, line2);
        display_set_program(status, line1, line2);
    }
}

// ---- messages from the host ----

// The load report (core/load_report.h, perf.h), to a USB host only: requests come in only over USB.
static void load_report_send(void)
{
    u32 values[SMK37_LOAD_FIELDS];
    u32 words[SMK37_LOAD_REPORT_WORDS];

    perf_report(values);
#if SMK37_BLE
    ble_midi_server_report(values);
#endif
    if (g_transport == TRANSPORT_USB) {
        const size_t count = smk37_load_report(g_map.key_group, values, words, SMK37_LOAD_REPORT_WORDS);
        if (count) {
            midi2_usb_send(words, (u32)count);
        }
    }
}

static void host_message(const u32 *words, u32 count, u32 protocol)
{
    smk37_noise_request request;
    if (count == 2 && smk37_noise_parse_request(words[0], words[1], &request)) {
        if (request.seconds) {
            noise_start(&request, protocol);
        } else if (g_noise.active) {
            noise_finish(SMK37_NOISE_STOPPED);
        }
    }
    if (count == 2 && smk37_load_parse_request(words[0], words[1])) {
        load_report_send();
    }
    if (count == 2) {
        u32 out[SMK37_CI_OUT_WORDS];
        ci_send(out, smk37_ci_receive(&g_ci, words[0], words[1], ci_now_ms(), out, SMK37_CI_OUT_WORDS));
    }
}

static void control_task(void *p)
{
    u32 protocol = 0;
    u32 usb_mode = 0;
    u32 last_poll = os_time_get();

    smk37_map_init(&g_map, MU_PROTOCOL_MIDI2);
    mu_note_guard_init(&g_guard);
    load_wheel_calibration();
    ci_init();
    smk37_hw_start();
    midi2_usb_set_host_notify(smk37_hw_wake);

    for (;;) {
        // Wakes on the first event of a burst, and at least once per tick.
        smk37_hw_wait(1);
        const u32 woke = perf_now();

        const u32 now = os_time_get();
        if (now != last_poll) {
            last_poll = now;
            smk37_hw_poll();
            perf_fold();
        }

        u32 new_transport;
        u32 new_protocol;
        current_target(&new_transport, &new_protocol);
        const u32 new_usb_mode = new_transport == TRANSPORT_USB ? midi2_usb_mode() : 0;
        if (new_transport != g_transport || new_protocol != protocol || new_usb_mode != usb_mode) {
            if (g_transport) {
                // End every note this host was told about while messages still go to it, in its protocol. Setting
                // the protocol below forgets held notes without sending anything.
                u32 words[RELEASE_WORDS];
                send_words(words, smk37_map_release_all(&g_map, words, RELEASE_WORDS));
                mu_note_guard_flush(&g_guard, transport_send, NULL);
            }
            mu_note_guard_clear(&g_guard);   // Whatever is still owed was for a host that's gone.
            g_transport = new_transport;
            protocol = new_protocol;
            usb_mode = new_usb_mode;
            if (g_transport) {
                smk37_map_set_protocol(&g_map, (u8)protocol);
            }
            // A different host, or the same one starting over: its synth and program list may not be the same.
            smk37_ci_reset(&g_ci, (u8)(protocol ? protocol : MU_PROTOCOL_MIDI2));
        }

        // Note Offs the host is still owed go before anything new.
        if (g_transport) {
            mu_note_guard_flush(&g_guard, transport_send, NULL);
        }

        if (smk37_hw_take_overflow()) {
            // Events were lost, so a pad's release may be among them, and a Note Off.
            display_lights_release_all();
            if (g_transport) {
                // End every note the host has been told about.
                u32 words[RELEASE_WORDS];
                send_words(words, smk37_map_release_all(&g_map, words, RELEASE_WORDS));
            }
        }

        u32 event;
        while (smk37_hw_pop(&event)) {
            display_light_event(event);   // The lights work with no host too.
            if (!g_transport) {
                continue;   // Nobody is listening. The held-note state stays empty.
            }
            int down;
            const int direction = smk37_map_browse_button(&g_map, event, &down);
            if (direction) {
                ci_button(direction, down);
                continue;
            }
            u32 words[2];
#if SMK37_DEBUG_RAW
            send_raw_wheel(event, protocol);
#endif
            send_words(words, smk37_map_event(&g_map, event, words));
        }

        u32 host[4];
        u32 host_count;
        while ((host_count = midi2_usb_receive(host)) != 0) {
            host_message(host, host_count, protocol);
        }
        noise_run(protocol);
        ci_run();

        display_set_octave(g_map.octave);
        display_set_link(g_transport == TRANSPORT_USB   ? DISPLAY_LINK_USB
                         : g_transport == TRANSPORT_BLE ? DISPLAY_LINK_BLUETOOTH
                                                        : DISPLAY_LINK_NONE);
        perf_count(&g_perf_control, woke);
    }
}

void control_start(void)
{
    // Before the display: it times the lights' SPI port with the load meter's timer. Before the scan: the display and
    // the scan both set pin routing in the same register.
    perf_start();
    display_start();
    os_task_create(control_task, NULL, CONTROL_PRIORITY, CONTROL_STACK, 0, "control");
}
