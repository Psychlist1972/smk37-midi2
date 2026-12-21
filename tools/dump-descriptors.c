// SPDX-License-Identifier: MIT
// Prints the USB descriptors the firmware will give a host, built by the same portable code and with the same
// settings as fw/src/usb/midi2_usb.c and usb_core.c, so they can be compared with what USBView shows once the
// keyboard is running. Host tool only. If the settings in the firmware change, change them here too.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/core/usb_midi2_descriptors.h"

// Same values as fw/src/usb/usb_core.h, usb_core.c, midi2_usb.c and midi2_identity.h.
#define EP_NUMBER        1
#define MAX_PACKET       64
#define STR_INTERFACE    4
#define STR_FIRST_BLOCK  5
#define BLOCK_COUNT      3

static void hex(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; ++i) printf("%02X%s", p[i], i + 1 < n ? " " : "");
}

static void decode(const uint8_t *p, size_t total)
{
    size_t at = 0;
    while (at + 2 <= total)
    {
        const size_t length = p[at];
        if (length < 2 || at + length > total) { printf("  bad length %zu at offset %zu\n", length, at); return; }
        const uint8_t type = p[at + 1];
        printf("  [%3zu] ", at);
        if (type == 0x02 && length >= 9)
            printf("Configuration: wTotalLength %u, %u interfaces, value %u, bmAttributes 0x%02X, %u mA", p[at + 2] | (p[at + 3] << 8), p[at + 4], p[at + 5], p[at + 7], p[at + 8] * 2u);
        else if (type == 0x04 && length >= 9)
            printf("Interface %u alt %u: %u endpoints, class 0x%02X subclass 0x%02X protocol 0x%02X, iInterface %u", p[at + 2], p[at + 3], p[at + 4], p[at + 5], p[at + 6], p[at + 7], p[at + 8]);
        else if (type == 0x05 && length >= 7)
            printf("Endpoint 0x%02X: %s, attributes 0x%02X, max packet %u, interval %u", p[at + 2], (p[at + 2] & 0x80) ? "IN" : "OUT", p[at + 3], p[at + 4] | (p[at + 5] << 8), p[at + 6]);
        else if (type == 0x24)
            printf("Class-specific interface, subtype 0x%02X", length > 2 ? p[at + 2] : 0);
        else if (type == 0x25)
            printf("Class-specific endpoint, subtype 0x%02X", length > 2 ? p[at + 2] : 0);
        else if (type == 0x26)
            printf("Group Terminal Block, subtype 0x%02X", length > 2 ? p[at + 2] : 0);
        else
            printf("Descriptor type 0x%02X", type);
        printf("\n        ");
        hex(p + at, length);
        printf("\n");
        at += length;
    }
}

int main(void)
{
    mu_usb_midi2_params params;
    memset(&params, 0, sizeof params);
    params.audio_control_interface = 0;
    params.midi_streaming_interface = 1;
    params.interface_string = STR_INTERFACE;
    params.out_endpoint = EP_NUMBER;
    params.in_endpoint = 0x80 | EP_NUMBER;
    params.max_packet_size = MAX_PACKET;
    // As fill_params in midi2_usb.c: Keyboard (bidirectional), then Pads and Controllers, which only send.
    params.block_count = BLOCK_COUNT;
    for (uint8_t i = 0; i < BLOCK_COUNT; ++i)
    {
        params.blocks[i].id = (uint8_t)(i + 1);
        params.blocks[i].type = i == 0 ? MU_GTB_BIDIRECTIONAL : MU_GTB_OUTPUT_ONLY;
        params.blocks[i].first_group = i;
        params.blocks[i].group_count = 1;
        params.blocks[i].name_string = (uint8_t)(STR_FIRST_BLOCK + i);
        params.blocks[i].protocol = MU_GTB_PROTOCOL_MIDI2;
    }

    // Bus powered, 100 mA, as the configuration header in usb_core.c.
    uint8_t configuration[256];
    const size_t configuration_size = mu_usb_build_configuration(&params, 1, 0x80, 50, configuration, sizeof configuration);
    if (!configuration_size) { printf("The descriptors could not be built.\n"); return 1; }

    printf("Configuration descriptor set (%zu bytes):\n", configuration_size);
    decode(configuration, configuration_size);

    uint8_t blocks[128];
    const size_t blocks_size = mu_usb_build_group_terminal_blocks(&params, 1, 0xFFFF, blocks, sizeof blocks);
    printf("\nGroup Terminal Blocks for alternate setting 1 (%zu bytes, returned for GET_DESCRIPTOR type 0x26):\n", blocks_size);
    decode(blocks, blocks_size);
    return 0;
}
