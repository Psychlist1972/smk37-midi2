// SPDX-License-Identifier: MIT
#include "midi2_identity.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

const char midi2_manufacturer_name[] = "MIDI2 prototype";
// The Pro and the Elite run the same image apart from these names (ELITE=1 in fw/Makefile builds the Elite's).
#if SMK37_ELITE
#define MIDI2_DEVICE_NAME "SMK-37 Elite MIDI 2.0"
#else
#define MIDI2_DEVICE_NAME "SMK-37 Pro MIDI 2.0"
#endif
const char midi2_product_name[] = MIDI2_DEVICE_NAME;
const char midi2_interface_name[] = MIDI2_DEVICE_NAME;
// Group Terminal Block and function block names, in group order. They match the map's groups (core/smk37_map.h).
const char *const midi2_block_names[MIDI2_BLOCK_COUNT] = {"Keyboard", "Pads", "Controllers"};

// The unit ID once midi2_identity_init has read it. Until then, or without one, every unit says the same thing.
static char g_product_instance_id[MIDI2_UNIT_ID_CHARS + 1] = "SMK37-PROTOTYPE";

// 0x7D is the System Exclusive ID for non-commercial use. One function block per part of the panel, each on its own
// group: the keys with the wheels and pedal, the pads, and the faders, encoders and buttons. Only the keyboard's block
// takes input, which is where MIDI Capability Inquiry (MIDI-CI 1.2, message version 2) goes out and comes back.
static const mu_endpoint_config k_config = {
    .endpoint_name = MIDI2_DEVICE_NAME,
    .product_instance_id = g_product_instance_id,
    .manufacturer_id = {0x7D, 0x00, 0x00},
    .device_family = 0x0001,
    .device_model = 0x0001,
    .software_revision = {0x00, 0x00, 0x00, 0x01},
    .supports_midi1 = 1,
    .supports_midi2 = 1,
    .supports_rx_jr = 0,
    .supports_tx_jr = 0,
    .static_function_blocks = 1,
    .function_block_count = MIDI2_BLOCK_COUNT,
    .function_blocks = {
        {
            .active = 1,
            .direction = MU_FB_DIRECTION_BIDIRECTIONAL,
            .ui_hint = MU_FB_HINT_SENDER,
            .midi1_port = 0,
            .first_group = 0,
            .group_count = 1,
            .midi_ci_version = 0x02,
            .max_sysex8_streams = 0,
            .name = "Keyboard",
        },
        {
            .active = 1,
            .direction = MU_FB_DIRECTION_OUTPUT,
            .ui_hint = MU_FB_HINT_SENDER,
            .midi1_port = 0,
            .first_group = 1,
            .group_count = 1,
            .midi_ci_version = 0,
            .max_sysex8_streams = 0,
            .name = "Pads",
        },
        {
            .active = 1,
            .direction = MU_FB_DIRECTION_OUTPUT,
            .ui_hint = MU_FB_HINT_SENDER,
            .midi1_port = 0,
            .first_group = 2,
            .group_count = 1,
            .midi_ci_version = 0,
            .max_sysex8_streams = 0,
            .name = "Controllers",
        },
    },
};

#if SMK37_BLE
// k_config, saying it can send JR Timestamps. Filled in by midi2_identity_init.
static mu_endpoint_config g_ble_jr_config;
#endif

int midi2_unit_id(char out[MIDI2_UNIT_ID_CHARS + 1])
{
    extern __attribute__((weak)) uint8_t *get_norflash_uuid(void);
    static const char hex[] = "0123456789ABCDEF";
    const uint8_t *uuid = get_norflash_uuid ? get_norflash_uuid() : NULL;

    out[0] = 0;
    if (!uuid) {
        return 0;
    }
    for (int i = 0; i < MIDI2_UNIT_ID_CHARS / 2; i++) {
        out[i * 2] = hex[uuid[i] >> 4];
        out[i * 2 + 1] = hex[uuid[i] & 0xF];
    }
    out[MIDI2_UNIT_ID_CHARS] = 0;
    return 1;
}

void midi2_identity_init(void)
{
    char id[MIDI2_UNIT_ID_CHARS + 1];
    if (midi2_unit_id(id)) {
        memcpy(g_product_instance_id, id, sizeof id);
    }
#if SMK37_BLE
    g_ble_jr_config = k_config;
    g_ble_jr_config.supports_tx_jr = 1;
#endif
}

const mu_endpoint_config *midi2_endpoint_config(void)
{
    return &k_config;
}

#if SMK37_BLE
const mu_endpoint_config *midi2_ble_endpoint_config(int with_jr)
{
    return with_jr ? &g_ble_jr_config : &k_config;
}
#endif
