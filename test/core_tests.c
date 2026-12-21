// SPDX-License-Identifier: MIT
// Host tests for the portable core. Expected words and bytes are worked out by hand from the figures and
// tables in M2-104-UM v1.1.2 and the USB Device Class Definition for MIDI Devices v2.0.
#include "../src/core/ble_gatt.h"
#include "../src/core/ble_jr.h"
#include "../src/core/ble_midi.h"
#include "../src/core/ble_peripheral.h"
#include "../src/core/ci_browser.h"
#include "../src/core/diag_report.h"
#include "../src/core/keyboard_map.h"
#include "../src/core/load_report.h"
#include "../src/core/note_guard.h"
#include "../src/core/pad_lights.h"
#include "../src/core/smk37_map.h"
#include "../src/core/smk37_scan.h"
#include "../src/core/ump_endpoint.h"
#include "../src/core/ump_message.h"
#include "../src/core/ump_queue.h"
#include "../src/core/ump_sysex7.h"
#include "../src/core/usb_midi1_events.h"
#include "../src/core/usb_midi2_descriptors.h"
#include "../src/core/value_scale.h"
#include "../src/core/wheel_noise.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(condition)                                                                           \
    do                                                                                             \
    {                                                                                              \
        g_checks++;                                                                                \
        if (!(condition))                                                                          \
        {                                                                                          \
            g_failures++;                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                            \
        }                                                                                          \
    } while (0)

#define CHECK_EQ(actual, expected)                                                                 \
    do                                                                                             \
    {                                                                                              \
        const unsigned long long a_ = (unsigned long long)(actual);                                \
        const unsigned long long e_ = (unsigned long long)(expected);                              \
        g_checks++;                                                                                \
        if (a_ != e_)                                                                              \
        {                                                                                          \
            g_failures++;                                                                          \
            printf("FAIL %s:%d: %s == 0x%llX, expected 0x%llX\n", __FILE__, __LINE__, #actual, a_, e_); \
        }                                                                                          \
    } while (0)

// ---------------------------------------------------------------------------------------------------
static void test_scaling(void)
{
    // Endpoints and center land exactly, for the widths this keyboard uses.
    static const uint8_t sources[] = {7, 10, 12, 14};
    static const uint8_t targets[] = {16, 32};

    for (size_t s = 0; s < sizeof(sources); s++)
    {
        for (size_t t = 0; t < sizeof(targets); t++)
        {
            const uint8_t sb = sources[s], tb = targets[t];
            const uint32_t src_max = ((uint32_t)1 << sb) - 1;
            const uint32_t dst_max = (tb == 32) ? 0xFFFFFFFFu : (((uint32_t)1 << tb) - 1);
            const uint32_t src_center = (uint32_t)1 << (sb - 1);

            CHECK_EQ(mu_scale_up(0, sb, tb), 0);
            CHECK_EQ(mu_scale_up(src_max, sb, tb), dst_max);
            CHECK_EQ(mu_scale_up(src_center, sb, tb), (uint64_t)src_center << (tb - sb));

            // Never decreases as the input rises, and shifting back down returns the input.
            uint32_t previous = 0;

            for (uint32_t v = 0; v <= src_max; v++)
            {
                const uint32_t up = mu_scale_up(v, sb, tb);
                CHECK(up >= previous);
                CHECK_EQ(mu_scale_down(up, tb, sb), v);
                previous = up;
            }
        }
    }

    // A 7-bit center is exactly the 32-bit center, which pitch bend relies on.
    CHECK_EQ(mu_scale(0x40, 7, 32), 0x80000000u);
    CHECK_EQ(mu_scale(512, 10, 32), 0x80000000u);
    CHECK_EQ(mu_scale(512, 10, 14), 0x2000);
    CHECK_EQ(mu_scale(1023, 10, 7), 127);
    CHECK_EQ(mu_scale(77, 16, 16), 77);

    CHECK_EQ(mu_velocity_to_7_nonzero(0, 10), 1);
    CHECK_EQ(mu_velocity_to_7_nonzero(7, 10), 1);
    CHECK_EQ(mu_velocity_to_7_nonzero(1023, 10), 127);
}

// ---------------------------------------------------------------------------------------------------
static void test_message_builders(void)
{
    uint32_t w[2];

    CHECK_EQ(mu_ump_words_for_mt(0x0), 1);
    CHECK_EQ(mu_ump_words_for_mt(0x2), 1);
    CHECK_EQ(mu_ump_words_for_mt(0x3), 2);
    CHECK_EQ(mu_ump_words_for_mt(0x4), 2);
    CHECK_EQ(mu_ump_words_for_mt(0x5), 4);
    CHECK_EQ(mu_ump_words_for_mt(0xB), 3);
    CHECK_EQ(mu_ump_words_for_mt(0xF), 4);

    mu_m2_note_on(0, 0, 60, 0xFFFF, 0, 0, w);
    CHECK_EQ(w[0], 0x40903C00u);
    CHECK_EQ(w[1], 0xFFFF0000u);

    mu_m2_note_off(2, 3, 61, 0x1234, 0, 0, w);
    CHECK_EQ(w[0], 0x42833D00u);
    CHECK_EQ(w[1], 0x12340000u);

    mu_m2_control_change(1, 2, 7, 0x80000000u, w);
    CHECK_EQ(w[0], 0x41B20700u);
    CHECK_EQ(w[1], 0x80000000u);

    mu_m2_poly_pressure(0, 15, 127, 0xDEADBEEFu, w);
    CHECK_EQ(w[0], 0x40AF7F00u);
    CHECK_EQ(w[1], 0xDEADBEEFu);

    mu_m2_channel_pressure(0, 1, 0x01020304u, w);
    CHECK_EQ(w[0], 0x40D10000u);
    CHECK_EQ(w[1], 0x01020304u);

    mu_m2_pitch_bend(0, 0, 0x80000000u, w);
    CHECK_EQ(w[0], 0x40E00000u);
    CHECK_EQ(w[1], 0x80000000u);

    mu_m2_program_change(0, 1, 5, 1, 1, 2, w);
    CHECK_EQ(w[0], 0x40C10001u);
    CHECK_EQ(w[1], 0x05000102u);

    // Bank bytes are zero when the bank is not valid.
    mu_m2_program_change(0, 1, 5, 0, 9, 9, w);
    CHECK_EQ(w[0], 0x40C10000u);
    CHECK_EQ(w[1], 0x05000000u);

    mu_m2_registered_per_note(0, 0, 64, 3, 0x11111111u, w);
    CHECK_EQ(w[0], 0x40004003u);
    mu_m2_assignable_per_note(0, 0, 64, 3, 0x11111111u, w);
    CHECK_EQ(w[0], 0x40104003u);

    CHECK_EQ(mu_m1_note_on(0, 0, 60, 100), 0x20903C64u);
    CHECK_EQ(mu_m1_note_off(1, 2, 60, 64), 0x21823C40u);
    CHECK_EQ(mu_m1_control_change(0, 0, 1, 127), 0x20B0017Fu);
    CHECK_EQ(mu_m1_pitch_bend(0, 0, 0x2000), 0x20E00040u);
    CHECK_EQ(mu_m1_channel_pressure(0, 0, 33), 0x20D02100u);
    CHECK_EQ(mu_m1_poly_pressure(0, 0, 60, 33), 0x20A03C21u);
    CHECK_EQ(mu_m1_program_change(0, 0, 9), 0x20C00900u);
    // Data bytes are masked to 7 bits.
    CHECK_EQ(mu_m1_note_on(0, 0, 0xFF, 0xFF), 0x20907F7Fu);
}

// ---------------------------------------------------------------------------------------------------
static void test_usb_packing(void)
{
    const uint32_t words[2] = {0x40903C00u, 0xFFFF0000u};
    uint8_t bytes[8];

    CHECK_EQ(mu_usb_pack_ump(words, 2, bytes), 8);
    static const uint8_t expected[8] = {0x00, 0x3C, 0x90, 0x40, 0x00, 0x00, 0xFF, 0xFF};
    CHECK(memcmp(bytes, expected, 8) == 0);

    uint32_t back[2];
    CHECK_EQ(mu_usb_unpack_ump(bytes, 8, back), 2);
    CHECK_EQ(back[0], words[0]);
    CHECK_EQ(back[1], words[1]);
    CHECK_EQ(mu_usb_unpack_ump(bytes, 7, back), 1);
}

// ---------------------------------------------------------------------------------------------------
static mu_usb_midi2_params make_usb_params(void)
{
    mu_usb_midi2_params p;
    memset(&p, 0, sizeof(p));
    p.audio_control_interface = 0;
    p.midi_streaming_interface = 1;
    p.interface_string = 4;
    p.out_endpoint = 0x01;
    p.in_endpoint = 0x81;
    p.max_packet_size = 512;
    p.block_count = 1;
    p.blocks[0].id = 1;
    p.blocks[0].type = MU_GTB_BIDIRECTIONAL;
    p.blocks[0].first_group = 0;
    p.blocks[0].group_count = 1;
    p.blocks[0].name_string = 5;
    p.blocks[0].protocol = MU_GTB_PROTOCOL_MIDI2;
    return p;
}

static void test_usb_descriptors(void)
{
    mu_usb_midi2_params p = make_usb_params();
    uint8_t config[512];
    const size_t size = mu_usb_build_configuration(&p, 1, 0x80, 50, config, sizeof(config));

    // 9 configuration + 18 AudioControl + 74 alternate setting 0 + 40 alternate setting 1.
    CHECK_EQ(size, 141);
    CHECK_EQ(config[0], 9);
    CHECK_EQ(config[1], 2);
    CHECK_EQ(config[2] | (config[3] << 8), 141);
    CHECK_EQ(config[4], 2);  // interfaces
    CHECK_EQ(config[5], 1);  // configuration value

    // Walk every descriptor: lengths must tile the buffer exactly.
    size_t offset = 0;
    int interface_descriptors = 0;
    int endpoint_descriptors = 0;
    int alt1_endpoints_with_block_list = 0;
    uint8_t current_alt = 0xFF;

    while (offset < size)
    {
        const uint8_t length = config[offset];
        // Stop at a length that would never move on, or run past the end.
        CHECK(length >= 2 && offset + length <= size);
        if (length < 2 || offset + length > size)
        {
            break;
        }
        const uint8_t type = config[offset + 1];

        if (type == 0x04)
        {
            interface_descriptors++;
            current_alt = config[offset + 3];
            CHECK_EQ(config[offset + 5], 1);  // AUDIO
        }
        else if (type == 0x05)
        {
            endpoint_descriptors++;
            CHECK_EQ(config[offset + 3], 2);  // bulk
            CHECK_EQ(config[offset + 4] | (config[offset + 5] << 8), 512);

            if (current_alt == 1)
            {
                CHECK_EQ(length, 7);  // no bRefresh or bSynchAddress in USB MIDI 2.0
            }
            else
            {
                CHECK_EQ(length, 9);
            }
        }
        else if (type == 0x25 && config[offset + 2] == 0x02)
        {
            // MS_GENERAL_2_0: one block, id 1.
            CHECK_EQ(length, 5);
            CHECK_EQ(config[offset + 3], 1);
            CHECK_EQ(config[offset + 4], 1);
            alt1_endpoints_with_block_list++;
        }

        offset += length;
    }

    CHECK_EQ(offset, size);
    CHECK_EQ(interface_descriptors, 3);  // AudioControl, alternate 0, alternate 1
    CHECK_EQ(endpoint_descriptors, 4);
    CHECK_EQ(alt1_endpoints_with_block_list, 2);

    // Alternate setting 0 header: bcdMSC 1.00, wTotalLength 65 as in appendix B.3.2.
    // Alternate setting 1 header: bcdMSC 2.00, wTotalLength 7.
    static const uint8_t alt0_header[] = {7, 0x24, 0x01, 0x00, 0x01, 65, 0};
    static const uint8_t alt1_header[] = {7, 0x24, 0x01, 0x00, 0x02, 7, 0};
    int found0 = 0, found1 = 0;

    for (size_t i = 0; i + 7 <= size; i++)
    {
        if (memcmp(config + i, alt0_header, 7) == 0) found0++;
        if (memcmp(config + i, alt1_header, 7) == 0) found1++;
    }

    CHECK_EQ(found0, 1);
    CHECK_EQ(found1, 1);

    // The 65 bytes after the alternate setting 0 interface descriptor are the MIDI 1.0 class descriptors.
    // The interface descriptor sits right after the AudioControl pair (9 + 9 + 9).
    CHECK_EQ(config[27 + 1], 4);
    CHECK_EQ(config[27 + 3], 0);
    CHECK_EQ(27 + 9 + 65 + 0, 101);
    CHECK_EQ(config[101 + 1], 4);  // next descriptor is the alternate setting 1 interface
    CHECK_EQ(config[101 + 3], 1);

    // Interfaces alone are the configuration minus its 9-byte header.
    uint8_t interfaces[512];
    CHECK_EQ(mu_usb_build_interfaces(&p, interfaces, sizeof(interfaces)), 132);
    CHECK(memcmp(interfaces, config + 9, 132) == 0);

    // Too small a buffer is rejected whole.
    CHECK_EQ(mu_usb_build_configuration(&p, 1, 0x80, 50, config, 100), 0);

    // Group Terminal Blocks: 5-byte header then one 13-byte block, total 18 (0x12) as in appendix B.9.
    uint8_t gtb[64];
    CHECK_EQ(mu_usb_group_terminal_blocks_size(&p), 18);
    CHECK_EQ(mu_usb_build_group_terminal_blocks(&p, 1, 5, gtb, sizeof(gtb)), 5);
    static const uint8_t header_only[5] = {5, 0x26, 0x01, 0x12, 0x00};
    CHECK(memcmp(gtb, header_only, 5) == 0);

    CHECK_EQ(mu_usb_build_group_terminal_blocks(&p, 1, 0xFFFF, gtb, sizeof(gtb)), 18);
    static const uint8_t block[13] = {13, 0x26, 0x02, 1, 0, 0, 1, 5, 0x11, 0, 0, 0, 0};
    CHECK(memcmp(gtb + 5, block, 13) == 0);

    CHECK_EQ(mu_usb_build_group_terminal_blocks(&p, 0, 0xFFFF, gtb, sizeof(gtb)), 0);  // only alternate 1
    CHECK_EQ(mu_usb_build_group_terminal_blocks(&p, 1, 12, gtb, sizeof(gtb)), 12);     // cut to wLength

    // Invalid parameters.
    mu_usb_midi2_params bad = p;
    bad.block_count = 0;
    CHECK_EQ(mu_usb_build_configuration(&bad, 1, 0x80, 50, config, sizeof(config)), 0);
    bad = p;
    bad.blocks[0].first_group = 15;
    bad.blocks[0].group_count = 2;
    CHECK_EQ(mu_usb_build_group_terminal_blocks(&bad, 1, 0xFFFF, gtb, sizeof(gtb)), 0);
    bad = p;
    bad.in_endpoint = 0x01;
    CHECK_EQ(mu_usb_build_configuration(&bad, 1, 0x80, 50, config, sizeof(config)), 0);

    // Two blocks.
    mu_usb_midi2_params two = p;
    two.block_count = 2;
    two.blocks[1] = two.blocks[0];
    two.blocks[1].id = 2;
    two.blocks[1].first_group = 1;
    CHECK_EQ(mu_usb_group_terminal_blocks_size(&two), 31);
    // Each class-specific endpoint descriptor grows by one byte per extra block.
    CHECK_EQ(mu_usb_build_configuration(&two, 1, 0x80, 50, config, sizeof(config)), 143);
    two.blocks[1].id = 1;  // duplicate id
    CHECK_EQ(mu_usb_build_configuration(&two, 1, 0x80, 50, config, sizeof(config)), 0);

    // The keyboard's layout: a bidirectional block, then two that only send. The OUT endpoint lists only the first;
    // the IN endpoint lists all three. Each block's type is its own direction: 0x02 sends.
    mu_usb_midi2_params three = p;
    three.block_count = 3;
    for (uint8_t i = 1; i < 3; i++)
    {
        three.blocks[i] = three.blocks[0];
        three.blocks[i].id = (uint8_t)(i + 1);
        three.blocks[i].type = MU_GTB_OUTPUT_ONLY;
        three.blocks[i].first_group = i;
        three.blocks[i].name_string = (uint8_t)(5 + i);
    }
    CHECK_EQ(mu_usb_build_configuration(&three, 1, 0x80, 50, config, sizeof(config)), 143);
    static const uint8_t out_list[] = {7, 0x05, 0x01, 0x02, 0x00, 0x02, 0, 5, 0x25, 0x02, 1, 1};
    static const uint8_t in_list[] = {7, 0x05, 0x81, 0x02, 0x00, 0x02, 0, 7, 0x25, 0x02, 3, 1, 2, 3};
    CHECK(memcmp(config + 143 - sizeof(in_list) - sizeof(out_list), out_list, sizeof(out_list)) == 0);
    CHECK(memcmp(config + 143 - sizeof(in_list), in_list, sizeof(in_list)) == 0);
    CHECK_EQ(mu_usb_build_group_terminal_blocks(&three, 1, 0xFFFF, gtb, sizeof(gtb)), 44);
    CHECK_EQ(gtb[5 + 13 + 4], MU_GTB_OUTPUT_ONLY);
    CHECK_EQ(gtb[5 + 26 + 4], MU_GTB_OUTPUT_ONLY);

    // A block that only receives is listed on the OUT endpoint only.
    three.blocks[2].type = MU_GTB_INPUT_ONLY;
    CHECK_EQ(mu_usb_build_configuration(&three, 1, 0x80, 50, config, sizeof(config)), 143);
    static const uint8_t out_two[] = {6, 0x25, 0x02, 2, 1, 3};
    static const uint8_t in_two[] = {6, 0x25, 0x02, 2, 1, 2};
    CHECK(memcmp(config + 143 - 6 - 7 - 6, out_two, sizeof(out_two)) == 0);
    CHECK(memcmp(config + 143 - 6, in_two, sizeof(in_two)) == 0);

    // Every endpoint needs a block: blocks that all only send leave the OUT endpoint with none.
    three.blocks[0].type = MU_GTB_OUTPUT_ONLY;
    three.blocks[2].type = MU_GTB_OUTPUT_ONLY;
    CHECK_EQ(mu_usb_build_configuration(&three, 1, 0x80, 50, config, sizeof(config)), 0);
}

// ---------------------------------------------------------------------------------------------------
static mu_endpoint_config make_endpoint_config(void)
{
    mu_endpoint_config c;
    memset(&c, 0, sizeof(c));
    c.endpoint_name = "SMK-37 Pro MIDI 2.0";
    c.product_instance_id = "SMK37-0001";
    c.manufacturer_id[0] = 0x7D;
    c.device_family = 0x0102;
    c.device_model = 0x0001;
    c.software_revision[0] = 0;
    c.software_revision[1] = 1;
    c.supports_midi1 = 1;
    c.supports_midi2 = 1;
    c.static_function_blocks = 1;
    c.function_block_count = 1;
    c.function_blocks[0].active = 1;
    c.function_blocks[0].direction = MU_FB_DIRECTION_BIDIRECTIONAL;
    c.function_blocks[0].ui_hint = MU_FB_HINT_SENDER;
    c.function_blocks[0].first_group = 0;
    c.function_blocks[0].group_count = 1;
    c.function_blocks[0].name = "Keyboard";
    return c;
}

static void discovery(uint32_t out[4], uint8_t filter)
{
    out[0] = 0xF0000101u;  // Endpoint Discovery, UMP 1.1
    out[1] = filter;
    out[2] = 0;
    out[3] = 0;
}

static size_t gather_text(const uint32_t *words, size_t count, uint16_t status, int skip_block_byte, char *out,
                          size_t out_size, uint8_t *forms, size_t max_forms)
{
    size_t length = 0;
    size_t messages = 0;

    for (size_t i = 0; i + 4 <= count; i += 4)
    {
        if (mu_ump_mt(words[i]) != MU_MT_STREAM || mu_stream_status(words[i]) != status)
        {
            continue;
        }

        uint8_t bytes[16];

        for (int w = 0; w < 4; w++)
        {
            bytes[w * 4 + 0] = (uint8_t)(words[i + w] >> 24);
            bytes[w * 4 + 1] = (uint8_t)(words[i + w] >> 16);
            bytes[w * 4 + 2] = (uint8_t)(words[i + w] >> 8);
            bytes[w * 4 + 3] = (uint8_t)(words[i + w]);
        }

        if (messages < max_forms)
        {
            forms[messages] = mu_stream_form(words[i]);
        }

        messages++;

        for (size_t b = (skip_block_byte ? 3 : 2); b < 16 && length + 1 < out_size; b++)
        {
            if (bytes[b] != 0)
            {
                out[length++] = (char)bytes[b];
            }
        }
    }

    out[length] = '\0';
    return messages;
}

static void test_endpoint_discovery(void)
{
    mu_endpoint_config c = make_endpoint_config();
    mu_endpoint e;
    mu_endpoint_init(&e, &c);
    CHECK_EQ(e.protocol, MU_PROTOCOL_MIDI2);

    uint32_t in[4], out[128];
    discovery(in, 0x1F);
    const size_t n = mu_endpoint_process(&e, in, 4, out, 128);

    // Info (4) + identity (4) + name 19 bytes in 2 messages (8) + id 10 bytes in 1 (4) + config (4).
    CHECK_EQ(n, 24);

    // Endpoint Info: status 0x001, UMP 1.1, static, one block, MIDI 2.0 and MIDI 1.0, no JR.
    CHECK_EQ(out[0], 0xF0010101u);
    CHECK_EQ(out[1], 0x81000300u);

    // Device Identity: 7D 00 00, family 0x0102 as 0x02 0x02, model 1 as 0x01 0x00, revision 00 01 00 00.
    CHECK_EQ(out[4], 0xF0020000u);
    CHECK_EQ(out[5], 0x007D0000u);
    CHECK_EQ(out[6], 0x02020100u);
    CHECK_EQ(out[7], 0x00010000u);

    char text[128];
    uint8_t forms[8];
    size_t messages = gather_text(out, n, MU_STREAM_ENDPOINT_NAME, 0, text, sizeof(text), forms, 8);
    CHECK_EQ(messages, 2);
    CHECK(strcmp(text, "SMK-37 Pro MIDI 2.0") == 0);
    CHECK_EQ(forms[0], 1);
    CHECK_EQ(forms[1], 3);

    messages = gather_text(out, n, MU_STREAM_PRODUCT_INSTANCE_ID, 0, text, sizeof(text), forms, 8);
    CHECK_EQ(messages, 1);
    CHECK(strcmp(text, "SMK37-0001") == 0);
    CHECK_EQ(forms[0], 0);

    // Stream Configuration Notification: MIDI 2.0 Protocol, no JR.
    CHECK_EQ(out[20], 0xF0060200u);

    // Only the requested pieces come back.
    discovery(in, MU_FILTER_STREAM_CONFIG);
    CHECK_EQ(mu_endpoint_process(&e, in, 4, out, 128), 4);
    discovery(in, 0x00);
    CHECK_EQ(mu_endpoint_process(&e, in, 4, out, 128), 0);

    // Not enough room: whole messages only, and a name is never cut between Start and End.
    discovery(in, 0x1F);
    CHECK_EQ(mu_endpoint_process(&e, in, 4, out, 4), 4);
    CHECK_EQ(mu_endpoint_process(&e, in, 4, out, 3), 0);
    CHECK_EQ(mu_endpoint_process(&e, in, 4, out, 14), 8);  // info + identity, the name needs 8 more

    // Other messages in the same packet are skipped by their size.
    uint32_t mixed[8];
    mu_m2_note_on(0, 0, 60, 1000, 0, 0, mixed);
    mixed[2] = mu_m1_note_on(0, 0, 60, 90);
    discovery(mixed + 3, MU_FILTER_STREAM_CONFIG);
    // 2 words + 1 word + 4 words, but the 4-word message begins at index 3 and ends at 7.
    CHECK_EQ(mu_endpoint_process(&e, mixed, 7, out, 128), 4);
    // A cut-off message is ignored.
    CHECK_EQ(mu_endpoint_process(&e, mixed, 6, out, 128), 0);
}

static void test_stream_configuration(void)
{
    mu_endpoint_config c = make_endpoint_config();
    mu_endpoint e;
    mu_endpoint_init(&e, &c);
    uint32_t out[16];

    // Request MIDI 1.0 Protocol.
    uint32_t request[4] = {0xF0050100u, 0, 0, 0};
    CHECK_EQ(mu_endpoint_process(&e, request, 4, out, 16), 4);
    CHECK_EQ(out[0], 0xF0060100u);
    CHECK_EQ(e.protocol, MU_PROTOCOL_MIDI1);

    // Request MIDI 2.0 with both JR timestamps: this device has none, so they come back clear.
    request[0] = 0xF0050203u;
    CHECK_EQ(mu_endpoint_process(&e, request, 4, out, 16), 4);
    CHECK_EQ(out[0], 0xF0060200u);
    CHECK_EQ(e.protocol, MU_PROTOCOL_MIDI2);

    // A protocol that does not exist leaves the setting alone but is still answered.
    request[0] = 0xF0050300u;
    CHECK_EQ(mu_endpoint_process(&e, request, 4, out, 16), 4);
    CHECK_EQ(out[0], 0xF0060200u);

    // A device that does not do MIDI 1.0 refuses that request.
    mu_endpoint_config only2 = c;
    only2.supports_midi1 = 0;
    mu_endpoint e2;
    mu_endpoint_init(&e2, &only2);
    request[0] = 0xF0050100u;
    CHECK_EQ(mu_endpoint_process(&e2, request, 4, out, 16), 4);
    CHECK_EQ(out[0], 0xF0060200u);

    // JR is honored when the device supports it.
    mu_endpoint_config jr = c;
    jr.supports_rx_jr = 1;
    jr.supports_tx_jr = 1;
    mu_endpoint e3;
    mu_endpoint_init(&e3, &jr);
    request[0] = 0xF0050203u;
    CHECK_EQ(mu_endpoint_process(&e3, request, 4, out, 16), 4);
    CHECK_EQ(out[0], 0xF0060203u);

    // With no room for the notification, a request changes nothing, so the host can't miss a change.
    request[0] = 0xF0050100u;
    CHECK_EQ(mu_endpoint_process(&e3, request, 4, out, 3), 0);
    CHECK_EQ(e3.protocol, MU_PROTOCOL_MIDI2);
    CHECK_EQ(e3.tx_jr, 1);
}

static void test_function_blocks(void)
{
    mu_endpoint_config c = make_endpoint_config();
    c.function_block_count = 2;
    c.function_blocks[1] = c.function_blocks[0];
    c.function_blocks[1].first_group = 1;
    c.function_blocks[1].name = "Pads and a rather long name!";  // 28 bytes: 3 messages
    mu_endpoint e;
    mu_endpoint_init(&e, &c);

    uint32_t request[4] = {0xF010FF03u, 0, 0, 0};  // all blocks, info and name
    uint32_t out[64];
    size_t n = mu_endpoint_process(&e, request, 4, out, 64);

    // Block 0: info (4) + name 8 bytes (4). Block 1: info (4) + name 28 bytes in 3 messages (12).
    CHECK_EQ(n, 24);

    // Info for block 0: active, number 0, sender hint, not MIDI 1.0 port, bidirectional.
    CHECK_EQ(out[0], 0xF0118023u);
    // Group 0, spans 1, no MIDI-CI, no SysEx 8.
    CHECK_EQ(out[1], 0x00010000u);
    CHECK_EQ(out[8], 0xF0118123u);
    CHECK_EQ(out[9], 0x01010000u);

    char text[64];
    uint8_t forms[8];
    CHECK_EQ(gather_text(out + 12, 12, MU_STREAM_FUNCTION_BLOCK_NAME, 1, text, sizeof(text), forms, 8), 3);
    CHECK(strcmp(text, "Pads and a rather long name!") == 0);
    CHECK_EQ(forms[0], 1);
    CHECK_EQ(forms[1], 2);
    CHECK_EQ(forms[2], 3);

    // The block number is in the name message.
    CHECK_EQ((out[12] >> 8) & 0xFF, 1);

    // One block by number, info only.
    request[0] = 0xF0100001u;
    CHECK_EQ(mu_endpoint_process(&e, request, 4, out, 64), 4);
    CHECK_EQ(out[0], 0xF0118023u);

    // A block that does not exist gets no answer.
    request[0] = 0xF0100501u;
    CHECK_EQ(mu_endpoint_process(&e, request, 4, out, 64), 0);
}

static void test_name_limits(void)
{
    mu_endpoint_config c = make_endpoint_config();
    char name[128];
    memset(name, 'a', 110);
    name[110] = '\0';
    c.endpoint_name = name;
    mu_endpoint e;
    mu_endpoint_init(&e, &c);

    uint32_t in[4], out[128];
    discovery(in, MU_FILTER_ENDPOINT_NAME);
    size_t n = mu_endpoint_process(&e, in, 4, out, 128);

    // 98 bytes is 7 messages: Start, five Continue, End.
    CHECK_EQ(n, 28);
    uint8_t forms[8];
    char text[128];
    CHECK_EQ(gather_text(out, n, MU_STREAM_ENDPOINT_NAME, 0, text, sizeof(text), forms, 8), 7);
    CHECK_EQ(strlen(text), 98);
    CHECK_EQ(forms[0], 1);
    for (int i = 1; i < 6; i++) CHECK_EQ(forms[i], 2);
    CHECK_EQ(forms[6], 3);

    // 14 bytes exactly fills one Complete message.
    c.endpoint_name = "12345678901234";
    n = mu_endpoint_process(&e, in, 4, out, 128);
    CHECK_EQ(n, 4);
    CHECK_EQ(mu_stream_form(out[0]), 0);

    // A UTF-8 character that would be split by the limit is dropped whole.
    char utf8[128];
    memset(utf8, 'a', 97);
    utf8[97] = (char)0xC3;
    utf8[98] = (char)0xA9;
    utf8[99] = '\0';
    c.endpoint_name = utf8;
    n = mu_endpoint_process(&e, in, 4, out, 128);
    CHECK_EQ(gather_text(out, n, MU_STREAM_ENDPOINT_NAME, 0, text, sizeof(text), forms, 8), 7);
    CHECK_EQ(strlen(text), 97);

    // An empty name sends nothing.
    c.endpoint_name = "";
    CHECK_EQ(mu_endpoint_process(&e, in, 4, out, 128), 0);
    c.endpoint_name = NULL;
    CHECK_EQ(mu_endpoint_process(&e, in, 4, out, 128), 0);
}

// ---------------------------------------------------------------------------------------------------
static void test_keyboard_map(void)
{
    mu_keyboard_output m2 = {0, 0, MU_PROTOCOL_MIDI2};
    mu_keyboard_output m1 = {0, 0, MU_PROTOCOL_MIDI1};
    uint32_t w[2];

    CHECK_EQ(mu_kbd_note_on(&m2, 60, 1023, 10, w), 2);
    CHECK_EQ(w[0], 0x40903C00u);
    CHECK_EQ(w[1], 0xFFFF0000u);

    CHECK_EQ(mu_kbd_note_on(&m2, 60, 0, 10, w), 2);
    CHECK_EQ(w[1], 0x00010000u);  // never velocity 0

    CHECK_EQ(mu_kbd_note_on(&m1, 60, 1023, 10, w), 1);
    CHECK_EQ(w[0], 0x20903C7Fu);
    CHECK_EQ(mu_kbd_note_on(&m1, 60, 3, 10, w), 1);
    CHECK_EQ(w[0], 0x20903C01u);

    CHECK_EQ(mu_kbd_note_off(&m2, 60, 512, 10, w), 2);
    CHECK_EQ(w[0], 0x40803C00u);
    CHECK_EQ(w[1], 0x80000000u);

    CHECK_EQ(mu_kbd_note_off(&m1, 60, 0, 10, w), 1);
    CHECK_EQ(w[0], 0x20803C00u);

    CHECK_EQ(mu_kbd_poly_pressure(&m2, 36, 1023, 10, w), 2);
    CHECK_EQ(w[0], 0x40A02400u);
    CHECK_EQ(w[1], 0xFFFFFFFFu);

    CHECK_EQ(mu_kbd_channel_pressure(&m2, 512, 10, w), 2);
    CHECK_EQ(w[1], 0x80000000u);
    CHECK_EQ(mu_kbd_channel_pressure(&m1, 1023, 10, w), 1);
    CHECK_EQ(w[0], 0x20D07F00u);

    CHECK_EQ(mu_kbd_control_change(&m2, 74, 1023, 10, w), 2);
    CHECK_EQ(w[0], 0x40B04A00u);
    CHECK_EQ(w[1], 0xFFFFFFFFu);
    CHECK_EQ(mu_kbd_control_change(&m1, 74, 512, 10, w), 1);
    CHECK_EQ(w[0], 0x20B04A40u);

    // A wheel at rest sends exact center in both protocols.
    CHECK_EQ(mu_kbd_pitch_bend(&m2, 512, 10, w), 2);
    CHECK_EQ(w[0], 0x40E00000u);
    CHECK_EQ(w[1], 0x80000000u);
    CHECK_EQ(mu_kbd_pitch_bend(&m1, 512, 10, w), 1);
    CHECK_EQ(w[0], 0x20E00040u);

    // Readings above the declared width are clamped, not wrapped.
    CHECK_EQ(mu_kbd_note_on(&m2, 60, 5000, 10, w), 2);
    CHECK_EQ(w[1], 0xFFFF0000u);

    // Group and channel carry through.
    mu_keyboard_output g = {3, 9, MU_PROTOCOL_MIDI2};
    CHECK_EQ(mu_kbd_note_on(&g, 36, 1023, 10, w), 2);
    CHECK_EQ(w[0], 0x43992400u);
}

static void test_usb_midi1_events(void)
{
    uint8_t p[4];

    CHECK_EQ(mu_usb_midi1_event_from_ump(0x20903C40u, p), 4);
    CHECK_EQ(p[0], 0x09);
    CHECK_EQ(p[1], 0x90);
    CHECK_EQ(p[2], 0x3C);
    CHECK_EQ(p[3], 0x40);

    // The UMP Group is the cable number.
    CHECK_EQ(mu_usb_midi1_event_from_ump(0x23B00764u, p), 4);
    CHECK_EQ(p[0], 0x3B);
    CHECK_EQ(p[1], 0xB0);
    CHECK_EQ(p[2], 0x07);
    CHECK_EQ(p[3], 0x64);

    // One data byte: the third byte is zero.
    CHECK_EQ(mu_usb_midi1_event_from_ump(0x20C10500u, p), 4);
    CHECK_EQ(p[0], 0x0C);
    CHECK_EQ(p[1], 0xC1);
    CHECK_EQ(p[2], 0x05);
    CHECK_EQ(p[3], 0x00);
    CHECK_EQ(mu_usb_midi1_event_from_ump(0x20D24055u, p), 4);
    CHECK_EQ(p[0], 0x0D);
    CHECK_EQ(p[3], 0x00);

    CHECK_EQ(mu_usb_midi1_event_from_ump(0x20E00040u, p), 4);
    CHECK_EQ(p[0], 0x0E);
    CHECK_EQ(p[2], 0x00);
    CHECK_EQ(p[3], 0x40);

    // System messages are Message Type 0x1.
    CHECK_EQ(mu_usb_midi1_event_from_ump(0x10F20102u, p), 4);
    CHECK_EQ(p[0], 0x03);
    CHECK_EQ(p[2], 0x01);
    CHECK_EQ(p[3], 0x02);
    CHECK_EQ(mu_usb_midi1_event_from_ump(0x10F31200u, p), 4);
    CHECK_EQ(p[0], 0x02);
    CHECK_EQ(p[2], 0x12);
    CHECK_EQ(p[3], 0x00);
    CHECK_EQ(mu_usb_midi1_event_from_ump(0x10F60000u, p), 4);
    CHECK_EQ(p[0], 0x05);
    CHECK_EQ(mu_usb_midi1_event_from_ump(0x10F80000u, p), 4);
    CHECK_EQ(p[0], 0x0F);
    CHECK_EQ(p[1], 0xF8);

    // Data bytes are 7 bits.
    CHECK_EQ(mu_usb_midi1_event_from_ump(0x2090FFFFu, p), 4);
    CHECK_EQ(p[2], 0x7F);
    CHECK_EQ(p[3], 0x7F);

    // Not converted: other message types, undefined status bytes, System Exclusive markers, data bytes, and a
    // status byte in the wrong message type (a Note On in type 1, a system message in type 2).
    CHECK_EQ(mu_usb_midi1_event_from_ump(0x40903C00u, p), 0);
    CHECK_EQ(mu_usb_midi1_event_from_ump(0x10F90000u, p), 0);
    CHECK_EQ(mu_usb_midi1_event_from_ump(0x10F00000u, p), 0);
    CHECK_EQ(mu_usb_midi1_event_from_ump(0x10F70000u, p), 0);
    CHECK_EQ(mu_usb_midi1_event_from_ump(0x20403C40u, p), 0);
    CHECK_EQ(mu_usb_midi1_event_from_ump(0x10903C40u, p), 0);
    CHECK_EQ(mu_usb_midi1_event_from_ump(0x20F80000u, p), 0);
}

static void test_ump_queue(void)
{
    uint32_t storage[8];
    mu_ump_queue q;
    mu_ump_queue_init(&q, storage, 8);

    // A 2-word Note On (MT 4), a 1-word MIDI 1.0 Note On (MT 2) and a 4-word stream message (MT F).
    const uint32_t note2[2] = {0x40903C00u, 0x80000000u};
    const uint32_t note1 = 0x20903C40u;
    const uint32_t stream[4] = {0xF0010101u, 0x11111111u, 0x22222222u, 0x33333333u};

    CHECK_EQ(mu_ump_queue_push(&q, note2, 2), 2);
    CHECK_EQ(mu_ump_queue_push(&q, &note1, 1), 1);
    CHECK_EQ(mu_ump_queue_size(&q), 3);

    // Only 5 words are free, and the stream message needs 4: it fits, then 1 word is left.
    CHECK_EQ(mu_ump_queue_push(&q, stream, 4), 4);
    CHECK_EQ(mu_ump_queue_size(&q), 7);

    // A 2-word message does not fit in the 1 word left. It is counted and refused.
    CHECK_EQ(mu_ump_queue_push(&q, note2, 2), 0);
    CHECK_EQ(q.dropped, 1);

    // Popping with room for 3 words returns the first two messages only, whole.
    uint32_t out[8];
    CHECK_EQ(mu_ump_queue_pop(&q, out, 3), 3);
    CHECK_EQ(out[0], 0x40903C00u);
    CHECK_EQ(out[1], 0x80000000u);
    CHECK_EQ(out[2], 0x20903C40u);

    // Room for 3 words cannot take the 4-word message, so nothing comes out.
    CHECK_EQ(mu_ump_queue_pop(&q, out, 3), 0);
    CHECK_EQ(mu_ump_queue_size(&q), 4);

    // The storage wraps: 4 words are queued at the end of an 8-word buffer, and these 2 land at its start.
    CHECK_EQ(mu_ump_queue_push(&q, note2, 2), 2);
    CHECK_EQ(mu_ump_queue_pop(&q, out, 8), 6);
    CHECK_EQ(out[0], 0xF0010101u);
    CHECK_EQ(out[3], 0x33333333u);
    CHECK_EQ(out[4], 0x40903C00u);
    CHECK_EQ(out[5], 0x80000000u);
    CHECK_EQ(mu_ump_queue_size(&q), 0);

    // A message cut short at the end of the input is refused, and what came before it is kept.
    mu_ump_queue_clear(&q);
    CHECK_EQ(mu_ump_queue_size(&q), 0);
    mu_ump_queue_init(&q, storage, 8);
    const uint32_t cut[3] = {0x20903C40u, 0x40903C00u, 0x80000000u};
    CHECK_EQ(mu_ump_queue_push(&q, cut, 2), 1);
    CHECK_EQ(q.dropped, 1);
    CHECK_EQ(mu_ump_queue_size(&q), 1);

    // When a message doesn't fit, a smaller one behind it in the same call is refused too, so order is kept. Pop
    // never splits a message either.
    mu_ump_queue_init(&q, storage, 3);
    const uint32_t first[2] = {0x40903C00u, 0x80000000u};
    const uint32_t behind[3] = {0x40903D00u, 0x80000000u, 0x20903C40u};
    CHECK_EQ(mu_ump_queue_push(&q, first, 2), 2);
    CHECK_EQ(mu_ump_queue_push(&q, behind, 3), 0);   // 1 word is free: the 1-word message would fit, but it waits
    CHECK_EQ(q.dropped, 2);
    CHECK_EQ(mu_ump_queue_size(&q), 2);
    CHECK_EQ(mu_ump_queue_pop(&q, out, 1), 0);
    CHECK_EQ(mu_ump_queue_pop(&q, out, 3), 2);
    CHECK_EQ(out[0], 0x40903C00u);
}

// A transport for the note guard: a queue that takes whole messages while it has room.
static size_t guard_sink(void *context, const uint32_t *words, size_t count)
{
    return mu_ump_queue_push((mu_ump_queue *)context, words, count);
}

static void test_note_guard(void)
{
    uint32_t storage[4];
    uint32_t out[4];
    mu_ump_queue q;
    mu_note_guard g;
    mu_ump_queue_init(&q, storage, 4);
    mu_note_guard_init(&g);

    // A full transport drops a controller but owes the Note Off, which goes as soon as there's room.
    const uint32_t full[4] = {0x40903C00u, 0xFFFF0000u, 0x40903E00u, 0xFFFF0000u};
    const uint32_t control_change[2] = {0x40B00100u, 0x80000000u};
    uint32_t note_off[2];
    mu_m2_note_off(0, 0, 0x3C, 0x8000, 0, 0, note_off);
    CHECK_EQ(mu_note_guard_send(&g, full, 4, guard_sink, &q), 4);
    CHECK_EQ(mu_note_guard_send(&g, control_change, 2, guard_sink, &q), 0);
    CHECK_EQ(mu_note_guard_send(&g, note_off, 2, guard_sink, &q), 0);
    CHECK_EQ(g.dropped, 1);
    CHECK_EQ(mu_note_guard_owed(&g), 1);
    CHECK_EQ(mu_note_guard_flush(&g, guard_sink, &q), 1);

    CHECK_EQ(mu_ump_queue_pop(&q, out, 2), 2);
    CHECK_EQ(mu_note_guard_flush(&g, guard_sink, &q), 0);
    CHECK_EQ(mu_ump_queue_pop(&q, out, 4), 4);
    CHECK_EQ(out[2], note_off[0]);
    CHECK_EQ(out[3], note_off[1]);

    // A Note On for a note still owed its Note Off sends the Note Off first. With room for only one of them, the Note
    // Off goes and the Note On is dropped.
    uint32_t note_on[2];
    mu_m2_note_on(0, 0, 0x3C, 0xFFFF, 0, 0, note_on);
    CHECK_EQ(mu_note_guard_send(&g, full, 4, guard_sink, &q), 4);
    CHECK_EQ(mu_note_guard_send(&g, note_off, 2, guard_sink, &q), 0);
    CHECK_EQ(mu_ump_queue_pop(&q, out, 2), 2);
    CHECK_EQ(mu_note_guard_send(&g, note_on, 2, guard_sink, &q), 0);
    CHECK_EQ(g.dropped, 2);
    CHECK_EQ(mu_note_guard_owed(&g), 0);
    CHECK_EQ(mu_ump_queue_pop(&q, out, 4), 4);
    CHECK_EQ(out[2], note_off[0]);

    // With room for neither, the Note On is dropped and the Note Off stays owed.
    mu_ump_queue_clear(&q);
    CHECK_EQ(mu_note_guard_send(&g, full, 4, guard_sink, &q), 4);
    CHECK_EQ(mu_note_guard_send(&g, note_off, 2, guard_sink, &q), 0);
    CHECK_EQ(mu_ump_queue_pop(&q, out, 2), 2);
    CHECK_EQ(mu_ump_queue_push(&q, control_change, 2), 2);
    CHECK_EQ(mu_note_guard_send(&g, note_on, 2, guard_sink, &q), 0);
    CHECK_EQ(g.dropped, 3);
    CHECK_EQ(mu_note_guard_owed(&g), 1);

    // The Note Off itself getting through settles what's owed.
    mu_ump_queue_clear(&q);
    CHECK_EQ(mu_note_guard_send(&g, note_off, 2, guard_sink, &q), 2);
    CHECK_EQ(mu_note_guard_owed(&g), 0);

    // In the MIDI 1.0 Protocol a Note On with velocity 0 is a Note Off, and what's owed for it is a Note Off at the
    // keyboard's release velocity, on the same group and channel.
    mu_ump_queue_init(&q, storage, 1);
    const uint32_t m1_full = 0x20B00100u;
    const uint32_t m1_zero_note_on = 0x23954000u;
    CHECK_EQ(mu_note_guard_send(&g, &m1_full, 1, guard_sink, &q), 1);
    CHECK_EQ(mu_note_guard_send(&g, &m1_zero_note_on, 1, guard_sink, &q), 0);
    CHECK_EQ(mu_note_guard_owed(&g), 1);
    mu_ump_queue_clear(&q);
    CHECK_EQ(mu_note_guard_flush(&g, guard_sink, &q), 0);
    CHECK_EQ(mu_ump_queue_pop(&q, out, 1), 1);
    CHECK_EQ(out[0], mu_m1_note_off(3, 5, 0x40, 64));

    // A host that's gone isn't owed anything.
    CHECK_EQ(mu_note_guard_send(&g, &m1_full, 1, guard_sink, &q), 1);
    CHECK_EQ(mu_note_guard_send(&g, &m1_zero_note_on, 1, guard_sink, &q), 0);
    mu_note_guard_clear(&g);
    CHECK_EQ(mu_note_guard_owed(&g), 0);
}

typedef struct
{
    uint32_t messages[512];
    size_t count;
} scan_capture;

static void scan_capture_sink(void *context, uint32_t message)
{
    scan_capture *c = (scan_capture *)context;
    if (c->count < 512) c->messages[c->count++] = message;
}

// White noise like the Pro's wheels: -4 to 4 counts, standard deviation 2. Measured on Dec 20 2026: 1.3 to 2.2.
static int wheel_noise(uint32_t *seed)
{
    int total = 0;
    for (int i = 0; i < 2; ++i)
    {
        *seed = *seed * 1664525u + 1013904223u;
        total += (int)((*seed >> 16) % 5u) - 2;
    }
    return total;
}

static uint16_t last_value(const scan_capture *c)
{
    return c->count ? SMK37_EVENT_VALUE(c->messages[c->count - 1]) : 0;
}

static void scan_open_all(uint8_t lines[SMK37_LINE_COUNT])
{
    memset(lines, 0xFF, SMK37_LINE_COUNT);
}

// A pin is a (scan line << 4) | sense bit. Pulling it low closes the contact.
static void scan_close(uint8_t lines[SMK37_LINE_COUNT], unsigned pin)
{
    lines[pin >> 4] = (uint8_t)(lines[pin >> 4] & ~(1u << (pin & 0xF)));
}

static void scan_passes(smk37_scan *s, const uint8_t lines[SMK37_LINE_COUNT], unsigned count)
{
    for (unsigned i = 0; i < count; ++i) smk37_scan_pass(s, lines);
}

static void scan_polls(smk37_scan *s, unsigned count)
{
    for (unsigned i = 0; i < count; ++i) smk37_scan_poll(s);
}

// Presses key 0 (contacts 0x10 then 0x52) so the second contact closes on pass P, counted from the first
// contact closing on pass 1, and holds it until the debounce finishes.
static void scan_press_key0(smk37_scan *s, unsigned second_contact_pass)
{
    uint8_t first[SMK37_LINE_COUNT], both[SMK37_LINE_COUNT];
    scan_open_all(first);
    scan_close(first, 0x10);
    memcpy(both, first, sizeof both);
    scan_close(both, 0x52);
    scan_passes(s, first, second_contact_pass - 1);
    scan_passes(s, both, 10);
}

static void test_smk37_key_velocity(void)
{
    smk37_scan s;
    scan_capture c = {{0}, 0};
    smk37_scan_init(&s, scan_capture_sink, &c);

    // Contact 1 settles on pass 11, so it is counted 11 on that pass and one more on each pass after.
    // The second contact closes on pass P and settles after 10 more passes, with the count at P + 9.
    // P = 300 gives 309. x = 1023 - 309 = 714 lies between the anchors 640 and 800: 256 + 74 * 256 / 160 = 374.
    scan_press_key0(&s, 300);
    CHECK_EQ(c.count, 0);
    uint8_t both[SMK37_LINE_COUNT];
    scan_open_all(both);
    scan_close(both, 0x10);
    scan_close(both, 0x52);
    smk37_scan_pass(&s, both);
    CHECK_EQ(c.count, 1);
    CHECK_EQ(c.messages[0], SMK37_EVENT(SMK37_EV_KEY, 0, 374));

    // Releasing the second contact settles with no event, then releasing the first sends velocity 0.
    uint8_t first[SMK37_LINE_COUNT], none[SMK37_LINE_COUNT];
    scan_open_all(first);
    scan_close(first, 0x10);
    scan_open_all(none);
    scan_passes(&s, first, 11);
    CHECK_EQ(c.count, 1);
    scan_passes(&s, none, 10);
    CHECK_EQ(c.count, 1);
    smk37_scan_pass(&s, none);
    CHECK_EQ(c.count, 2);
    CHECK_EQ(c.messages[1], SMK37_EVENT(SMK37_EV_KEY, 0, 0));

    // A fast hit: P = 21 gives a count of 30, x = 993, which is beyond the last anchor (980).
    c.count = 0;
    scan_press_key0(&s, 21);
    smk37_scan_pass(&s, both);
    CHECK_EQ(c.count, 1);
    CHECK_EQ(c.messages[0], SMK37_EVENT(SMK37_EV_KEY, 0, 1023));

    // The slowest hits fall on the first anchor and still send velocity 1, never 0. P = 1000: count 1009, x = 14.
    // 14 > 5 and < 640, so it is in the first segment: 0 + (14 - 5) * 256 / (640 - 5) = 3.
    smk37_scan_init(&s, scan_capture_sink, &c);
    c.count = 0;
    scan_press_key0(&s, 1000);
    smk37_scan_pass(&s, both);
    CHECK_EQ(c.count, 1);
    CHECK_EQ(c.messages[0], SMK37_EVENT(SMK37_EV_KEY, 0, 3));
}

static void test_smk37_key_reverse_contacts(void)
{
    smk37_scan s;
    scan_capture c = {{0}, 0};
    smk37_scan_init(&s, scan_capture_sink, &c);

    // Key 1 has contacts 0x20 then 0x72. The second contact alone is not a key press.
    uint8_t lines[SMK37_LINE_COUNT];
    scan_open_all(lines);
    scan_close(lines, 0x72);
    scan_passes(&s, lines, 60);
    CHECK_EQ(c.count, 0);
}

static void scan_encoder_state(smk37_scan *s, unsigned state)
{
    // Encoder 0 reads pins 0x97 (bit 0 of the state) and 0xa7 (bit 1). Each state needs two identical passes.
    uint8_t lines[SMK37_LINE_COUNT];
    scan_open_all(lines);
    if (state & 1) scan_close(lines, 0x97);
    if (state & 2) scan_close(lines, 0xa7);
    scan_passes(s, lines, 2);
}

static void test_smk37_encoders(void)
{
    smk37_scan s;
    scan_capture c = {{0}, 0};
    smk37_scan_init(&s, scan_capture_sink, &c);

    // One direction goes 0, 2, 3, 1, 0, ...; each state change counts one step, except the first, which only
    // fills the history. Two full cycles are 8 changes, so 7 steps. With the default shift of 1, 7 steps are 3.
    const unsigned forward[8] = {2, 3, 1, 0, 2, 3, 1, 0};
    for (unsigned i = 0; i < 8; ++i) scan_encoder_state(&s, forward[i]);
    scan_polls(&s, 1);
    CHECK_EQ(c.count, 1);
    CHECK_EQ(c.messages[0], SMK37_EVENT(SMK37_EV_ENCODER, 0, 3));

    // The odd step stays and joins the next one: one more change makes 2 steps, which is 1 report.
    c.count = 0;
    scan_encoder_state(&s, 2);
    scan_polls(&s, 1);
    CHECK_EQ(c.count, 1);
    CHECK_EQ(c.messages[0], SMK37_EVENT(SMK37_EV_ENCODER, 0, 1));

    // The other direction goes 0, 1, 3, 2. Turning back in the middle of a cycle is ambiguous and counts nothing:
    // from state 2 the way back is 0, then 1, then 3. The first step back at 1 is half a report and is not sent,
    // not even as -1.
    c.count = 0;
    scan_encoder_state(&s, 0);
    scan_encoder_state(&s, 1);
    scan_polls(&s, 1);
    CHECK_EQ(c.count, 0);
    // A second step back completes it. The report is -1, sent as a 16-bit two's complement value.
    scan_encoder_state(&s, 3);
    scan_polls(&s, 1);
    CHECK_EQ(c.count, 1);
    CHECK_EQ(c.messages[0], SMK37_EVENT(SMK37_EV_ENCODER, 0, 0xFFFF));
}

static void test_smk37_buttons(void)
{
    smk37_scan s;
    scan_capture c = {{0}, 0};
    smk37_scan_init(&s, scan_capture_sink, &c);

    // Button 0 is pin 0x26. It is accepted on the third poll that sees the change, and released the same way.
    uint8_t lines[SMK37_LINE_COUNT];
    scan_open_all(lines);
    scan_close(lines, 0x26);
    smk37_scan_pass(&s, lines);
    scan_polls(&s, 2);
    CHECK_EQ(c.count, 0);
    scan_polls(&s, 1);
    CHECK_EQ(c.count, 1);
    CHECK_EQ(c.messages[0], SMK37_EVENT(SMK37_EV_BUTTON, 0, 1));
    scan_polls(&s, 5);
    CHECK_EQ(c.count, 1);

    scan_open_all(lines);
    smk37_scan_pass(&s, lines);
    scan_polls(&s, 3);
    CHECK_EQ(c.count, 2);
    CHECK_EQ(c.messages[1], SMK37_EVENT(SMK37_EV_BUTTON, 0, 0));
}

static void scan_feed_pad(smk37_scan *s, unsigned id, int value, unsigned times)
{
    for (unsigned i = 0; i < times; ++i) smk37_scan_pad_sample(s, id, value);
}

static void scan_feed_pad_list(smk37_scan *s, unsigned id, const int *values, size_t count)
{
    for (size_t i = 0; i < count; ++i) smk37_scan_pad_sample(s, id, values[i]);
}

static size_t scan_count_kind(const scan_capture *c, unsigned kind)
{
    size_t n = 0;
    for (size_t i = 0; i < c->count; ++i)
        if (SMK37_EVENT_KIND(c->messages[i]) == kind) ++n;
    return n;
}

// Messages of one kind, in order.
static uint32_t scan_nth_of_kind(const scan_capture *c, unsigned kind, size_t n)
{
    for (size_t i = 0; i < c->count; ++i)
        if (SMK37_EVENT_KIND(c->messages[i]) == kind && n-- == 0) return c->messages[i];
    return 0xFFFFFFFFu;
}

// Pad hits recorded on a Pro with the raw pad stream (run 10, Dec 20 2026), from the first reading over rest to the
// last before the pad read 0 again. Each is a spike, often a gap at 0, then the finger resting on the pad.
static const int pad_hit_768[] = {
    591, 753, 768, 676, 608, 311, 0, 0, 163, 337, 542, 590, 621, 624, 635, 637, 652, 679, 690, 709, 720, 721,
    732, 733, 744, 749, 755, 770, 775, 775, 779, 780, 782, 792, 798, 797, 796, 797, 797, 798, 800, 798, 798, 797,
    795, 799, 797, 793, 795, 796, 789, 791, 789, 789, 773, 772, 770, 765, 759, 759, 760, 744, 741, 732, 730, 721,
    718, 702, 677, 677, 673, 647, 619, 598, 570, 549, 481, 483, 481, 469, 425, 394, 395, 393, 393, 302, 282, 192};
static const int pad_hit_986[] = {
    965, 986, 972, 800, 0, 0, 909, 965, 962, 958, 957, 962, 964, 967, 968, 973, 973, 972, 976, 976, 977, 975,
    975, 975, 975, 975, 975, 976, 974, 974, 974, 974, 974, 970, 968, 967, 968, 968, 965, 963, 961, 957, 956, 955,
    953, 947, 942, 935, 931, 922, 908, 887, 877, 843, 798, 739, 667, 385};
static const int pad_hit_484[] = {
    345, 484, 387, 364, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 140, 161, 174, 183, 183, 184, 184, 184,
    184, 184, 188, 184, 184, 183, 184, 184, 184, 184, 184, 178, 84};

static void test_smk37_pads(void)
{
    smk37_scan s;
    scan_capture c = {{0}, 0};
    smk37_scan_init(&s, scan_capture_sink, &c);

    // The velocity table is monotone and fills the 10-bit range. Full velocity takes a reading of 980, where the Pro's
    // sensor tops out, and the hard hits measured below that (914 to 972) play at different velocities.
    uint16_t previous = smk37_pad_velocity_for(&s, 0);
    int monotone = 1;
    for (unsigned i = 1; i < 1024; ++i)
    {
        const uint16_t v = smk37_pad_velocity_for(&s, i);
        if (v < previous) monotone = 0;
        previous = v;
    }
    CHECK(monotone);
    CHECK_EQ(smk37_pad_velocity_for(&s, 1023), 1023);
    CHECK_EQ(smk37_pad_velocity_for(&s, 5000), 1023);
    CHECK_EQ(smk37_pad_velocity_for(&s, 980), 1023);
    CHECK(smk37_pad_velocity_for(&s, 979) < 1023);
    CHECK(smk37_pad_velocity_for(&s, 914) < smk37_pad_velocity_for(&s, 943));
    CHECK(smk37_pad_velocity_for(&s, 943) < smk37_pad_velocity_for(&s, 966));
    CHECK(smk37_pad_velocity_for(&s, 966) < smk37_pad_velocity_for(&s, 972));
    CHECK(smk37_pad_velocity_for(&s, 41) > 0);

    // A resting pad, and readings up to 40 above its rest, send nothing.
    scan_feed_pad(&s, 0, 0, 200);
    scan_feed_pad(&s, 0, 40, 30);
    scan_feed_pad(&s, 0, 0, 100);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PAD), 0);

    // A hit plays once, at the peak of its spike, before the spike is over. The gap and the finger resting on the
    // pad afterward don't play again, even where the resting finger reads higher than the spike.
    scan_feed_pad_list(&s, 0, pad_hit_768, 6);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PAD), 1);
    CHECK(smk37_pad_velocity_for(&s, 753) < smk37_pad_velocity_for(&s, 768));   // so the next check tells them apart
    CHECK_EQ(scan_nth_of_kind(&c, SMK37_EV_PAD, 0), SMK37_EVENT(SMK37_EV_PAD, 0, smk37_pad_velocity_for(&s, 768)));
    scan_feed_pad_list(&s, 0, pad_hit_768 + 6, sizeof pad_hit_768 / sizeof pad_hit_768[0] - 6);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PAD), 1);

    // It counts as released after 24 quiet samples, but not before.
    scan_feed_pad(&s, 0, 0, 23);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PAD), 1);
    scan_feed_pad(&s, 0, 0, 1);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PAD), 2);
    CHECK_EQ(scan_nth_of_kind(&c, SMK37_EV_PAD, 1), SMK37_EVENT(SMK37_EV_PAD, 0, 0));

    // A hard hit plays at the peak of its spike, not at the finger's pressure afterward.
    scan_feed_pad(&s, 0, 0, 300);
    c.count = 0;
    scan_feed_pad_list(&s, 0, pad_hit_986, sizeof pad_hit_986 / sizeof pad_hit_986[0]);
    scan_feed_pad(&s, 0, 0, 24);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PAD), 2);
    CHECK_EQ(scan_nth_of_kind(&c, SMK37_EV_PAD, 0), SMK37_EVENT(SMK37_EV_PAD, 0, smk37_pad_velocity_for(&s, 986)));
    CHECK_EQ(scan_nth_of_kind(&c, SMK37_EV_PAD, 1), SMK37_EVENT(SMK37_EV_PAD, 0, 0));

    // A light hit plays, and the 16 samples at 0 after its spike don't release it.
    scan_feed_pad(&s, 8, 0, 300);
    c.count = 0;
    scan_feed_pad_list(&s, 8, pad_hit_484, sizeof pad_hit_484 / sizeof pad_hit_484[0]);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PAD), 1);
    CHECK_EQ(scan_nth_of_kind(&c, SMK37_EV_PAD, 0), SMK37_EVENT(SMK37_EV_PAD, 8, smk37_pad_velocity_for(&s, 484)));
    scan_feed_pad(&s, 8, 0, 24);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PAD), 2);

    // A spike one sample long plays.
    scan_feed_pad(&s, 1, 0, 300);
    c.count = 0;
    smk37_scan_pad_sample(&s, 1, 700);
    smk37_scan_pad_sample(&s, 1, 0);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PAD), 1);
    CHECK_EQ(scan_nth_of_kind(&c, SMK37_EV_PAD, 0), SMK37_EVENT(SMK37_EV_PAD, 1, smk37_pad_velocity_for(&s, 700)));
    scan_feed_pad(&s, 1, 0, 24);

    // A light press that doesn't fall back plays after 6 samples, about 6 ms.
    scan_feed_pad(&s, 2, 0, 300);
    c.count = 0;
    scan_feed_pad(&s, 2, 100, 5);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PAD), 0);
    scan_feed_pad(&s, 2, 100, 1);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PAD), 1);
    CHECK_EQ(scan_nth_of_kind(&c, SMK37_EV_PAD, 0), SMK37_EVENT(SMK37_EV_PAD, 2, smk37_pad_velocity_for(&s, 100)));
    scan_feed_pad(&s, 2, 0, 24);

    // A slow press plays once, softly, from its first readings rather than from where it ends up.
    scan_feed_pad(&s, 3, 0, 300);
    c.count = 0;
    for (int v = 0; v <= 880; v += 3) smk37_scan_pad_sample(&s, 3, v);
    scan_feed_pad(&s, 3, 880, 100);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PAD), 1);
    CHECK(SMK37_EVENT_VALUE(scan_nth_of_kind(&c, SMK37_EV_PAD, 0)) <= smk37_pad_velocity_for(&s, 150));
    scan_feed_pad(&s, 3, 0, 24);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PAD), 2);

    // A contact that starts 12 samples (about 15 ms) or less after a release is the end of the hit before it, after a
    // long gap at 0: it doesn't play, and its release sends nothing. The next contact plays, and so does one that
    // starts 13 samples after a release.
    scan_feed_pad(&s, 4, 0, 300);
    scan_feed_pad(&s, 4, 600, 10);
    scan_feed_pad(&s, 4, 0, 24);
    c.count = 0;
    scan_feed_pad(&s, 4, 0, 11);
    scan_feed_pad(&s, 4, 184, 20);
    scan_feed_pad(&s, 4, 0, 24);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PAD), 0);
    scan_feed_pad(&s, 4, 0, 100);
    scan_feed_pad(&s, 4, 184, 6);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PAD), 1);
    scan_feed_pad(&s, 4, 0, 24);
    c.count = 0;
    scan_feed_pad(&s, 4, 0, 12);
    scan_feed_pad(&s, 4, 184, 6);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PAD), 1);
    CHECK_EQ(scan_nth_of_kind(&c, SMK37_EV_PAD, 0), SMK37_EVENT(SMK37_EV_PAD, 4, smk37_pad_velocity_for(&s, 184)));

    // Light taps recorded on a Pro (run 11): a double stroke 84 ms apart, then the lightest tap, one sample long, after
    // a pause. All three play. M-VAVE's retrigger guard held back the second and third.
    static const int light_tap[] = {495, 506, 415, 397, 185};
    scan_feed_pad(&s, 5, 0, 300);
    c.count = 0;
    scan_feed_pad_list(&s, 5, light_tap, sizeof light_tap / sizeof light_tap[0]);
    scan_feed_pad(&s, 5, 0, 64);
    smk37_scan_pad_sample(&s, 5, 179);
    smk37_scan_pad_sample(&s, 5, 118);
    scan_feed_pad(&s, 5, 0, 135);
    smk37_scan_pad_sample(&s, 5, 63);
    scan_feed_pad(&s, 5, 0, 30);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PAD), 6);
    CHECK_EQ(scan_nth_of_kind(&c, SMK37_EV_PAD, 0), SMK37_EVENT(SMK37_EV_PAD, 5, smk37_pad_velocity_for(&s, 506)));
    CHECK_EQ(scan_nth_of_kind(&c, SMK37_EV_PAD, 2), SMK37_EVENT(SMK37_EV_PAD, 5, smk37_pad_velocity_for(&s, 179)));
    CHECK_EQ(scan_nth_of_kind(&c, SMK37_EV_PAD, 4), SMK37_EVENT(SMK37_EV_PAD, 5, smk37_pad_velocity_for(&s, 63)));

    // Steady pressure sends one averaged pressure value after 16 samples.
    smk37_scan_init(&s, scan_capture_sink, &c);
    c.count = 0;
    scan_feed_pad(&s, 1, 600, 15);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PRESSURE), 0);
    scan_feed_pad(&s, 1, 600, 1);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PRESSURE), 1);
    CHECK_EQ(scan_nth_of_kind(&c, SMK37_EV_PRESSURE, 0), SMK37_EVENT(SMK37_EV_PRESSURE, 1, 600));
    scan_feed_pad(&s, 1, 603, 40);
    CHECK_EQ(scan_count_kind(&c, SMK37_EV_PRESSURE), 1);
}

static void test_smk37_faders_wheels_pedal(void)
{
    smk37_scan s;
    scan_capture c = {{0}, 0};
    smk37_scan_init(&s, scan_capture_sink, &c);

    // A fader sends the average of 8 samples, 10 bits wide, and the first average is always sent.
    for (int i = 0; i < 7; ++i) smk37_scan_fader_sample(&s, 0, 500);
    CHECK_EQ(c.count, 0);
    smk37_scan_fader_sample(&s, 0, 500);
    CHECK_EQ(c.count, 1);
    CHECK_EQ(c.messages[0], SMK37_EVENT(SMK37_EV_FADER, 0, 500));
    // Noise of up to 5 counts is ignored.
    for (int i = 0; i < 40; ++i) smk37_scan_fader_sample(&s, 0, i % 2 ? 503 : 498);
    CHECK_EQ(c.count, 1);
    for (int i = 0; i < 8; ++i) smk37_scan_fader_sample(&s, 0, 520);
    CHECK_EQ(c.count, 2);
    CHECK_EQ(c.messages[1], SMK37_EVENT(SMK37_EV_FADER, 0, 520));
    smk37_scan_fader_sample(&s, 7, 100);
    CHECK_EQ(c.count, 2);

    // A wheel's first sample is its position, reported at once in 1/32 counts.
    c.count = 0;
    smk37_scan_wheel_sample(&s, 0, 300);
    CHECK_EQ(c.count, 1);
    CHECK_EQ(c.messages[0], SMK37_EVENT(SMK37_EV_FADER, 4, 9600));
    // Ten seconds of noise around a still wheel (825 samples a second) sends nothing.
    uint32_t seed = 1;
    for (int i = 0; i < 8250; ++i) smk37_scan_wheel_sample(&s, 0, 300 + wheel_noise(&seed));
    CHECK_EQ(c.count, 1);
    // A move from 300 to 600 at 3 counts a sample, about half as fast as the fastest flick measured: every chance to
    // report (every 2 samples) does, and at the end the report is no more than 8 counts behind.
    for (int i = 1; i <= 100; ++i) smk37_scan_wheel_sample(&s, 0, 300 + 3 * i);
    CHECK(c.count >= 1 + 48);
    CHECK(last_value(&c) >= (600 - 8) * SMK37_WHEEL_SCALE);
    CHECK(last_value(&c) < 600 * SMK37_WHEEL_SCALE);
    // Still, it reports exactly where it stopped, then nothing more.
    for (int i = 0; i < 64; ++i) smk37_scan_wheel_sample(&s, 0, 600);
    CHECK_EQ(last_value(&c), 600 * SMK37_WHEEL_SCALE);
    size_t before = c.count;
    for (int i = 0; i < 640; ++i) smk37_scan_wheel_sample(&s, 0, 600);
    CHECK_EQ(c.count, before);
    // Parked mid-travel in noise for ten seconds, at most one report, and it stays within 2 counts.
    for (int i = 0; i < 8250; ++i) smk37_scan_wheel_sample(&s, 0, 600 + wheel_noise(&seed));
    CHECK(c.count <= before + 1);
    CHECK(last_value(&c) >= 598 * SMK37_WHEEL_SCALE && last_value(&c) <= 602 * SMK37_WHEEL_SCALE);
    // A sudden jump to 200, faster than a hand can move a wheel, is followed within 10 samples (about 12 ms), to within
    // the hold of 2.5 counts.
    for (int i = 0; i < 10; ++i) smk37_scan_wheel_sample(&s, 0, 200);
    CHECK(last_value(&c) <= 200 * SMK37_WHEEL_SCALE + 80 + SMK37_WHEEL_SCALE);
    for (int i = 0; i < 64; ++i) smk37_scan_wheel_sample(&s, 0, 200);
    CHECK_EQ(last_value(&c), 200 * SMK37_WHEEL_SCALE);
    // Once settled, a wheel has to move 4 counts to report again: 3 sends nothing, 5 does, and settles exactly.
    before = c.count;
    for (int i = 0; i < 640; ++i) smk37_scan_wheel_sample(&s, 0, 203);
    CHECK_EQ(c.count, before);
    for (int i = 0; i < 640; ++i) smk37_scan_wheel_sample(&s, 0, 205);
    CHECK(c.count > before);
    CHECK_EQ(last_value(&c), 205 * SMK37_WHEEL_SCALE);
    // The other wheel is separate, and there are only two.
    before = c.count;
    smk37_scan_wheel_sample(&s, 2, 100);
    smk37_scan_wheel_sample(&s, 1, 1023);
    CHECK_EQ(c.count, before + 1);
    CHECK_EQ(c.messages[before], SMK37_EVENT(SMK37_EV_FADER, 5, SMK37_WHEEL_MAX));
    // The ends are reachable exactly: full travel each way settles on 0 and the maximum.
    for (int i = 0; i < 200; ++i) smk37_scan_wheel_sample(&s, 1, 0);
    CHECK_EQ(last_value(&c), 0);
    for (int i = 0; i < 200; ++i) smk37_scan_wheel_sample(&s, 1, 1023);
    CHECK_EQ(last_value(&c), SMK37_WHEEL_MAX);

    // The pedal is unknown until its first 8 samples. 400 reads 623 from the other end: (623 - 20) * 256 / 830 = 185.
    c.count = 0;
    for (int i = 0; i < 7; ++i) smk37_scan_pedal_sample(&s, 400);
    scan_polls(&s, 1);
    CHECK_EQ(c.count, 0);
    smk37_scan_pedal_sample(&s, 400);
    scan_polls(&s, 1);
    CHECK_EQ(c.count, 1);
    CHECK_EQ(c.messages[0], SMK37_EVENT(SMK37_EV_PEDAL, 0, 185));
    scan_polls(&s, 3);
    CHECK_EQ(c.count, 1);
}

static void test_smk37_calibration(void)
{
    smk37_calibration cal;
    smk37_calibration_defaults(&cal);
    CHECK(smk37_calibration_curves_valid(&cal.key[0][0], SMK37_KEY_COUNT));
    CHECK(smk37_calibration_curves_valid(&cal.pad[0][0], SMK37_PAD_COUNT));
    CHECK(smk37_calibration_curves_valid(cal.pedal, 1));

    // A curve must rise at every anchor and stay in 10 bits.
    cal.key[3][2] = cal.key[3][1];
    CHECK(!smk37_calibration_curves_valid(&cal.key[0][0], SMK37_KEY_COUNT));
    smk37_calibration_defaults(&cal);
    cal.pad[15][4] = 1024;
    CHECK(!smk37_calibration_curves_valid(&cal.pad[0][0], SMK37_PAD_COUNT));
}

static void test_smk37_map_notes(void)
{
    smk37_map m;
    uint32_t w[2];
    smk37_map_init(&m, MU_PROTOCOL_MIDI2);

    // Key 0 is note 48 (0x30) on channel 0. Velocity 374 is under the 10-bit center, so it scales by a plain shift:
    // 374 << 6 = 0x5D80.
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, 0, 374), w), 2);
    CHECK_EQ(w[0], 0x40903000u);
    CHECK_EQ(w[1], 0x5D800000u);
    // A second press without a release is ignored.
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, 0, 374), w), 0);

    // The octave can change while the key is down: the Note Off still goes to the note that was started.
    m.octave = 1;
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, 0, 0), w), 2);
    CHECK_EQ(w[0], 0x40803000u);
    CHECK_EQ(w[1], 0x80000000u); // release velocity is not measured: the 10-bit center, 512, is 0x8000
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, 0, 0), w), 0);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, 0, 1023), w), 2);
    CHECK_EQ(w[0], 0x40903C00u);
    CHECK_EQ(w[1], 0xFFFF0000u);

    // A key that would land beyond note 127 sends nothing, and neither does its release.
    m.octave = 7;
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, 36, 500), w), 0);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, 36, 0), w), 0);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, 37, 500), w), 0);

    // Pad 3 is note 39 (0x27) on channel 9, in the pads' own group (UMP group 1, shown as group 2). Pressure is
    // polyphonic and only follows a pad that is down.
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_PRESSURE, 3, 600), w), 0);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_PAD, 3, 1023), w), 2);
    CHECK_EQ(w[0], 0x41992700u);
    CHECK_EQ(w[1], 0xFFFF0000u);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_PRESSURE, 3, 600), w), 2);
    CHECK_EQ(w[0], 0x41A92700u);
    CHECK_EQ(w[1], mu_scale(600, 10, 32));
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_PAD, 3, 0), w), 2);
    CHECK_EQ(w[0], 0x41892700u);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_PRESSURE, 3, 600), w), 0);

    // The MIDI 1.0 Protocol sends 7-bit values in one word: 374 >> 3 = 46 = 0x2E.
    smk37_map_init(&m, MU_PROTOCOL_MIDI1);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, 0, 374), w), 1);
    CHECK_EQ(w[0], 0x2090302Eu);
    // The softest hit still sounds: velocity 1 of 1023 would be 0, which MIDI 1.0 reads as Note Off.
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, 1, 1), w), 1);
    CHECK_EQ(w[0], 0x20903101u);
}

static void test_smk37_map_controllers(void)
{
    smk37_map m;
    uint32_t w[2];
    smk37_map_init(&m, MU_PROTOCOL_MIDI2);

    // Faders are CC 20 to 23, in the controls' own group (UMP group 2, shown as group 3). Fader 2 is CC 22 (0x16).
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_FADER, 2, 1023), w), 2);
    CHECK_EQ(w[0], 0x42B01600u);
    CHECK_EQ(w[1], 0xFFFFFFFFu);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_FADER, 2, 0), w), 2);
    CHECK_EQ(w[1], 0u);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_FADER, 9, 1), w), 0);

    // Buttons are CC 102 and up, off or fully on. Button 6 is CC 108 (0x6C). Buttons 4 and 5 move the octave instead.
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, 6, 1), w), 2);
    CHECK_EQ(w[0], 0x42B06C00u);
    CHECK_EQ(w[1], 0xFFFFFFFFu);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, 6, 0), w), 2);
    CHECK_EQ(w[1], 0u);

    // The pedal is CC 64 (0x40) at full resolution, with the keys.
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_PEDAL, 0, 185), w), 2);
    CHECK_EQ(w[0], 0x40B04000u);
    CHECK_EQ(w[1], mu_scale(185, 10, 32));

    // Encoders are 32-bit absolute CCs from 24 up, starting at the middle, 128 steps end to end.
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_ENCODER, 0, 1), w), 2);
    CHECK_EQ(w[0], 0x42B01800u);
    CHECK_EQ(w[1], 0x82000000u);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_ENCODER, 0, 0xFFFF), w), 2);
    CHECK_EQ(w[1], 0x80000000u);
    // They stop at each end: 63 steps fit above the middle, so 127 runs out, and the next step is not sent.
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_ENCODER, 0, 127), w), 2);
    CHECK_EQ(w[1], 0xFFFFFFFFu);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_ENCODER, 0, 1), w), 0);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_ENCODER, 0, (uint16_t)-200), w), 2);
    CHECK_EQ(w[1], 0u);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_ENCODER, 0, 0xFFFF), w), 0);

    // The MIDI 1.0 Protocol: CC 22 with value 127.
    smk37_map_init(&m, MU_PROTOCOL_MIDI1);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_FADER, 2, 1023), w), 1);
    CHECK_EQ(w[0], 0x22B0167Fu);
}

static void test_smk37_map_octave_buttons(void)
{
    smk37_map m;
    uint32_t w[2];
    smk37_map_init(&m, MU_PROTOCOL_MIDI2);

    // Octave up sends nothing itself, and the next key is an octave higher: key 0 is note 60 (0x3C).
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_OCTAVE_UP, 1), w), 0);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_OCTAVE_UP, 0), w), 0);
    CHECK_EQ(m.octave, 1);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, 0, 500), w), 2);
    CHECK_EQ(w[0], 0x40903C00u);

    // A key held across an octave change ends on the note it started.
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_OCTAVE_DOWN, 1), w), 0);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_OCTAVE_DOWN, 0), w), 0);
    CHECK_EQ(m.octave, 0);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, 0, 0), w), 2);
    CHECK_EQ(w[0], 0x40803C00u);

    // It stops at each end, where the top or bottom key is still a MIDI note.
    for (int i = 0; i < 10; ++i)
    {
        smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_OCTAVE_UP, 1), w);
        smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_OCTAVE_UP, 0), w);
    }
    CHECK_EQ(m.octave, SMK37_OCTAVE_MAX);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, SMK37_KEY_COUNT - 1, 500), w), 2);
    CHECK_EQ(w[0], 0x40907800u); // 84 + 36 = 120
    smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, SMK37_KEY_COUNT - 1, 0), w);
    for (int i = 0; i < 10; ++i)
    {
        smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_OCTAVE_DOWN, 1), w);
        smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_OCTAVE_DOWN, 0), w);
    }
    CHECK_EQ(m.octave, SMK37_OCTAVE_MIN);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, 0, 500), w), 2);
    CHECK_EQ(w[0], 0x40900000u); // 48 - 48 = 0

    // Both together go back to octave 0: the first press moves, the second, while the first is held, resets.
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_OCTAVE_UP, 1), w), 0);
    CHECK_EQ(m.octave, SMK37_OCTAVE_MIN + 1);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_OCTAVE_DOWN, 1), w), 0);
    CHECK_EQ(m.octave, 0);
    smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_OCTAVE_UP, 0), w);
    smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_OCTAVE_DOWN, 0), w);
    CHECK_EQ(m.octave, 0);

    // Lost events release the buttons too, so the next press moves (to 1) rather than resets (to 0).
    uint32_t out[8];
    smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_OCTAVE_UP, 1), w);
    smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_OCTAVE_UP, 0), w);
    smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_OCTAVE_UP, 1), w);
    CHECK_EQ(m.octave, 2);
    smk37_map_release_all(&m, out, 8);
    smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_OCTAVE_DOWN, 1), w);
    CHECK_EQ(m.octave, 1);

    // With no octave buttons, they're ordinary buttons.
    smk37_map_init(&m, MU_PROTOCOL_MIDI2);
    m.octave_down_button = SMK37_NO_BUTTON;
    m.octave_up_button = SMK37_NO_BUTTON;
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_OCTAVE_UP, 1), w), 2);
    CHECK_EQ(w[0], 0x42B06B00u);
    CHECK_EQ(m.octave, 0);
}

static void test_smk37_map_browse_buttons(void)
{
    smk37_map m;
    uint32_t w[2];
    int down = -1;
    smk37_map_init(&m, MU_PROTOCOL_MIDI2);

    // The browse buttons send nothing themselves, and say which way they go.
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_BROWSE_BACK, 1), w), 0);
    CHECK_EQ(smk37_map_browse_button(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_BROWSE_BACK, 1), &down), -1);
    CHECK_EQ(down, 1);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_BROWSE_FORWARD, 0), w), 0);
    CHECK_EQ(smk37_map_browse_button(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_BROWSE_FORWARD, 0), &down), 1);
    CHECK_EQ(down, 0);

    // Other buttons and other controls aren't browse buttons.
    CHECK_EQ(smk37_map_browse_button(&m, SMK37_EVENT(SMK37_EV_BUTTON, 6, 1), &down), 0);
    CHECK_EQ(smk37_map_browse_button(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_OCTAVE_UP, 1), &down), 0);
    CHECK_EQ(smk37_map_browse_button(&m, SMK37_EVENT(SMK37_EV_KEY, SMK37_BUTTON_BROWSE_BACK, 1), &down), 0);

    // With no browse buttons, they're ordinary buttons: button 2 is controller 104 on the controls' group.
    m.browse_back_button = SMK37_NO_BUTTON;
    m.browse_forward_button = SMK37_NO_BUTTON;
    CHECK_EQ(smk37_map_browse_button(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_BROWSE_BACK, 1), &down), 0);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_BUTTON, SMK37_BUTTON_BROWSE_BACK, 1), w), 2);
    CHECK_EQ(w[0], 0x42B06800u);
}

// A wheel event for a reading of counts ADC counts. The scan reports wheels in 1/SMK37_WHEEL_SCALE counts.
#define WHEEL_AT(id, counts) SMK37_EVENT(SMK37_EV_FADER, (id), (counts) * SMK37_WHEEL_SCALE)

static void test_smk37_map_wheels(void)
{
    smk37_map m;
    uint32_t w[2];
    smk37_map_init(&m, MU_PROTOCOL_MIDI2);

    // The first pitch reading is the rest point and sends the center of pitch bend, 0x80000000.
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(4, 300), w), 2);
    CHECK_EQ(w[0], 0x40E00000u);
    CHECK_EQ(w[1], 0x80000000u);
    // Eleven counts either way is a dead zone, and a reading that changes nothing sends nothing.
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(4, 311), w), 0);
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(4, 289), w), 0);
    // Until the wheel has been seen at its stops, 200 counts either side of rest are assumed. At 411 the wheel has
    // moved 100 past the dead zone of a 189 span: 100 * 32767 / 189 = 17337 = 0x43B9.
    smk37_map_event(&m, WHEEL_AT(4, 411), w);
    CHECK_EQ(w[1], 0xC3B9FFFFu);
    // The same distance down: 100 * 32768 / 189 = 17337.
    smk37_map_event(&m, WHEEL_AT(4, 189), w);
    CHECK_EQ(w[1], 0x3C470000u);
    // Going beyond what was assumed widens the range, and the stop itself is full scale.
    smk37_map_event(&m, WHEEL_AT(4, 700), w);
    CHECK_EQ(w[1], 0xFFFFFFFFu);
    smk37_map_event(&m, WHEEL_AT(4, 0), w);
    CHECK_EQ(w[1], 0u);

    // The modulation wheel rests at the bottom. The first real movement says which way is up: counts rising.
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(5, 40), w), 2);
    CHECK_EQ(w[0], 0x40B00100u);
    CHECK_EQ(w[1], 0u);
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(5, 30), w), 0); // below rest, wrong way: still zero
    smk37_map_event(&m, WHEEL_AT(5, 70), w); // 30 up of an assumed 200, as 16 bits: 30 * 65535 / 200 = 9830
    CHECK_EQ(w[1], mu_scale(9830, 16, 32));
    smk37_map_event(&m, WHEEL_AT(5, 300), w); // beyond 200: the range grows, so this is the top
    CHECK_EQ(w[1], 0xFFFFFFFFu);

    // Counts that fall as the wheel goes up work the same: rest at 900, 50 down is 50 * 65535 / 200 = 16383.
    smk37_map_init(&m, MU_PROTOCOL_MIDI2);
    smk37_map_event(&m, WHEEL_AT(5, 900), w);
    smk37_map_event(&m, WHEEL_AT(5, 850), w);
    CHECK_EQ(w[1], mu_scale(16383, 16, 32));

    // The two wheels can be swapped, and the MIDI 1.0 Protocol centers pitch bend at 0x2000.
    smk37_map_init(&m, MU_PROTOCOL_MIDI1);
    m.wheels_swapped = 1;
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(5, 300), w), 1);
    CHECK_EQ(w[0], 0x20E00040u);
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(4, 40), w), 1);
    CHECK_EQ(w[0], 0x20B00100u);
    // A MIDI 1.0 host gets 7 bits of modulation, so a move it can't see sends nothing. 24 counts up picks the
    // direction: 24 * 65535 / 200 = 7864, which is 15 in 7 bits. One more count is 8191, still 15.
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(4, 64), w), 1);
    CHECK_EQ(w[0], 0x20B0010Fu);
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(4, 65), w), 0);
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(4, 66), w), 1); // 8519 is 16
    CHECK_EQ(w[0], 0x20B00110u);
}

// A stock settings record with only the wheel fields filled, in the stock firmware's units.
static void stock_record(uint8_t r[SMK37_STOCK_SETTINGS_BYTES], unsigned pitch_span, unsigned mod_span,
                         unsigned center0, unsigned center1, uint8_t swapped, uint8_t falls0, uint8_t falls1)
{
    memset(r, 0xA5, SMK37_STOCK_SETTINGS_BYTES);
    r[0] = 0xA3;
    r[1] = 0x3A;
    r[94] = 0;
    r[95] = swapped;
    r[96] = (uint8_t)pitch_span;
    r[97] = (uint8_t)(pitch_span >> 8);
    r[98] = (uint8_t)mod_span;
    r[99] = (uint8_t)(mod_span >> 8);
    r[128] = (uint8_t)center0;
    r[129] = (uint8_t)(center0 >> 8);
    r[130] = (uint8_t)center1;
    r[131] = (uint8_t)(center1 >> 8);
    r[132] = falls0;
    r[133] = falls1;
}

static void test_smk37_wheel_calibration_from_stock(void)
{
    uint8_t r[SMK37_STOCK_SETTINGS_BYTES];
    smk37_wheel_calibration cal;

    // The Pro on hand: pitch span 146, modulation span 145, centers 317 and 330, modulation counts fall going up.
    // In 10-bit counts: pitch center 317 * 8 / 5 = 507, reach 234 / 2 - 15 = 102, modulation from 403 to 258 units,
    // so a bottom of 645 and a top of 413.
    stock_record(r, 146, 145, 317, 330, 0, 0, 1);
    CHECK_EQ(smk37_wheel_calibration_from_stock(r, sizeof r, &cal), 1);
    CHECK_EQ(cal.pitch_center, 507);
    CHECK_EQ(cal.pitch_reach, 102);
    CHECK_EQ(cal.mod_bottom, 645);
    CHECK_EQ(cal.mod_top, 413);
    CHECK_EQ(cal.swapped, 0);

    // The Elite on hand: 158, 152, 320, 310.
    stock_record(r, 158, 152, 320, 310, 0, 0, 1);
    CHECK_EQ(smk37_wheel_calibration_from_stock(r, sizeof r, &cal), 1);
    CHECK_EQ(cal.pitch_center, 512);
    CHECK_EQ(cal.pitch_reach, 111);
    CHECK_EQ(cal.mod_bottom, 618);
    CHECK_EQ(cal.mod_top, 374);

    // A swapped harness swaps the centers and directions: modulation is the first, and rises going up.
    stock_record(r, 146, 145, 330, 317, 1, 0, 0);
    CHECK_EQ(smk37_wheel_calibration_from_stock(r, sizeof r, &cal), 1);
    CHECK_EQ(cal.pitch_center, 507);
    CHECK_EQ(cal.mod_bottom, 413);
    CHECK_EQ(cal.mod_top, 645);
    CHECK_EQ(cal.swapped, 1);

    // Anything else is refused: a short read, another tag, a calibration under way, a bad swap or direction, spans
    // out of range, a modulation range past the top, a pitch center too near an end, and a pitch wheel that falls.
    stock_record(r, 146, 145, 317, 330, 0, 0, 1);
    CHECK_EQ(smk37_wheel_calibration_from_stock(r, sizeof r - 1, &cal), 0);
    r[1] = 0x3B;
    CHECK_EQ(smk37_wheel_calibration_from_stock(r, sizeof r, &cal), 0);
    stock_record(r, 146, 145, 317, 330, 0, 0, 1);
    r[94] = 1;
    CHECK_EQ(smk37_wheel_calibration_from_stock(r, sizeof r, &cal), 0);
    stock_record(r, 146, 145, 317, 330, 2, 0, 1);
    CHECK_EQ(smk37_wheel_calibration_from_stock(r, sizeof r, &cal), 0);
    stock_record(r, 146, 145, 317, 330, 0, 0, 2);
    CHECK_EQ(smk37_wheel_calibration_from_stock(r, sizeof r, &cal), 0);
    stock_record(r, 63, 145, 317, 330, 0, 0, 1);
    CHECK_EQ(smk37_wheel_calibration_from_stock(r, sizeof r, &cal), 0);
    stock_record(r, 146, 640, 317, 330, 0, 0, 1);
    CHECK_EQ(smk37_wheel_calibration_from_stock(r, sizeof r, &cal), 0);
    stock_record(r, 146, 145, 317, 600, 0, 0, 1);
    CHECK_EQ(smk37_wheel_calibration_from_stock(r, sizeof r, &cal), 0);
    stock_record(r, 146, 145, 47, 330, 0, 0, 1);
    CHECK_EQ(smk37_wheel_calibration_from_stock(r, sizeof r, &cal), 0);
    stock_record(r, 146, 145, 317, 330, 0, 1, 1);
    CHECK_EQ(smk37_wheel_calibration_from_stock(r, sizeof r, &cal), 0);
    CHECK_EQ(smk37_wheel_calibration_from_stock(NULL, sizeof r, &cal), 0);
}

static void test_smk37_map_calibrated_wheels(void)
{
    smk37_map m;
    uint32_t w[2];
    const smk37_wheel_calibration pro = {507, 102, 645, 413, 0};

    // Readings are in 1/32 counts. The modulation wheel can be anywhere at power-on. Its first reading, 430 counts, is
    // 6880 up a 7424 range with 320 at each end read as the stop: (6880 - 320) * 65535 / 6784 = 63371.
    smk37_map_init(&m, MU_PROTOCOL_MIDI2);
    smk37_map_set_wheel_calibration(&m, &pro);
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(5, 430), w), 2);
    CHECK_EQ(w[0], 0x40B00100u);
    CHECK_EQ(w[1], mu_scale(63371, 16, 32));
    // At its top this Pro reads 419, 6 counts short of the calibrated 413. That is full scale.
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(5, 419), w), 2);
    CHECK_EQ(w[1], 0xFFFFFFFFu);
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(5, 413), w), 0);
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(5, 600), w), 2); // 45 counts up: (1440 - 320) * 65535 / 6784 = 10819
    CHECK_EQ(w[1], mu_scale(10819, 16, 32));
    // A thirty-second of a count is a different value: 1119 * 65535 / 6784 = 10809.
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_FADER, 5, 600 * SMK37_WHEEL_SCALE + 1), w), 2);
    CHECK_EQ(w[1], mu_scale(10809, 16, 32));
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(5, 645), w), 2);
    CHECK_EQ(w[1], 0u);
    // Let go, it settles 4 or 5 counts above the calibrated bottom. That is still zero, so nothing is sent.
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(5, 641), w), 0);
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(5, 640), w), 0);
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(5, 660), w), 0); // past the bottom stop

    // Pitch: the first reading, 505, is near the calibrated center, so it is the rest point. Full bend is 102 counts
    // away, 91 past the dead zone, which is 2912 readings: 1456 past it is 1456 * 32767 / 2912 = 16383 = 0x3FFF.
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(4, 505), w), 2);
    CHECK_EQ(w[1], 0x80000000u);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_FADER, 4, 505 * SMK37_WHEEL_SCALE + 352 + 1456), w), 2);
    CHECK_EQ(w[1], 0xBFFFFFFFu);
    // A thirty-second of a count short of full bend: 2911 * 32767 / 2912 = 32755 = 0x7FF3.
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_FADER, 4, 607 * SMK37_WHEEL_SCALE - 1), w), 2);
    CHECK_EQ(w[1], 0xFFF3FFFFu);
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(4, 607), w), 2);
    CHECK_EQ(w[1], 0xFFFFFFFFu);
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(4, 403), w), 2);
    CHECK_EQ(w[1], 0u);
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(4, 507), w), 2);
    CHECK_EQ(w[1], 0x80000000u);
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(4, 503), w), 0);

    // A protocol change sends the next reading even when it is the same.
    smk37_map_set_protocol(&m, MU_PROTOCOL_MIDI1);
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(4, 503), w), 1);
    CHECK_EQ(w[0], 0x20E00040u);

    // A pitch wheel held at power-on: 600 is 93 counts from the calibrated center, so the center is the rest point.
    // 82 counts past the dead zone, 2624 readings: 2624 * 32767 / 2912 = 29526 = 0x7356.
    smk37_map_init(&m, MU_PROTOCOL_MIDI2);
    smk37_map_set_wheel_calibration(&m, &pro);
    CHECK_EQ(smk37_map_event(&m, WHEEL_AT(4, 600), w), 2);
    CHECK_EQ(w[1], 0xF356FFFFu);
}

#undef WHEEL_AT

static void test_smk37_map_pedal(void)
{
    smk37_map m;
    uint32_t w[2];
    smk37_map_init(&m, MU_PROTOCOL_MIDI2);

    // With no pedal plugged in, the jack read 33 to 66 as the pads and wheels moved. Under 128 is no pedal: sent
    // once as zero, then not at all.
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_PEDAL, 0, 33), w), 2);
    CHECK_EQ(w[0], 0x40B04000u);
    CHECK_EQ(w[1], 0u);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_PEDAL, 0, 66), w), 0);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_PEDAL, 0, 127), w), 0);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_PEDAL, 0, 128), w), 2);
    CHECK_EQ(w[1], mu_scale(128, 10, 32));
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_PEDAL, 0, 1023), w), 2);
    CHECK_EQ(w[1], 0xFFFFFFFFu);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_PEDAL, 0, 1023), w), 0);
    smk37_map_set_protocol(&m, MU_PROTOCOL_MIDI2);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_PEDAL, 0, 1023), w), 2);
}

static void test_diag_report(void)
{
    uint32_t w[6];
    // A watchdog reset, raw power reset source 0x84, system reset source 0x20, 1049 s up, USB started twice and
    // stopped once.
    smk37_diag_info info = {0x0004, 0x84, 0x20, 1049, 2, 1};
    CHECK_EQ(smk37_diag_report(&info, 0, w, 6), 6);
    CHECK_EQ(w[0], 0x30167D52u);   // start, 6 bytes: 7D 52 ...
    CHECK_EQ(w[1], 0x00000401u);   // ... reason 00 00 04, power reset source high group 01
    CHECK_EQ(w[2], 0x30260400u);   // continue, 6 bytes: power reset source low group 04, system reset source 00 ...
    CHECK_EQ(w[3], 0x20000819u);   // ... 20, uptime 00 08 19
    CHECK_EQ(w[4], 0x30340002u);   // end, 4 bytes: starts 00 02 ...
    CHECK_EQ(w[5], 0x00010000u);   // ... stops 00 01

    // Uptime and the counts are clamped, and the group goes in word 0.
    info.uptime_seconds = 0xFFFFFFFFu;
    info.usb_starts = 0xFFFF;
    info.usb_stops = 0x4000;
    CHECK_EQ(smk37_diag_report(&info, 3, w, 6), 6);
    CHECK_EQ(w[0] & 0xFF000000u, 0x33000000u);
    CHECK_EQ(w[3] & 0x00FFFFFFu, 0x007F7F7Fu);
    CHECK_EQ(w[4] & 0x0000FFFFu, 0x00007F7Fu);
    CHECK_EQ(w[5], 0x7F7F0000u);
    CHECK_EQ(smk37_diag_report(&info, 0, w, 5), 0);

    // Found after another message, not found in a different stream message or a cut-off one.
    const uint32_t replies[] = {0x40903C00u, 0xFFFF0000u, 0xF0010101u, 0x81000300u, 0u, 0u};
    CHECK_EQ(smk37_diag_has_endpoint_info(replies, 6), 1);
    CHECK_EQ(smk37_diag_has_endpoint_info(replies, 5), 0);
    const uint32_t identity[] = {0xF0020000u, 0x007D0000u, 0x01000100u, 0x00000001u};
    CHECK_EQ(smk37_diag_has_endpoint_info(identity, 4), 0);
}

static void test_smk37_map_release_all(void)
{
    smk37_map m;
    uint32_t w[2], out[8];
    smk37_map_init(&m, MU_PROTOCOL_MIDI2);
    smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, 2, 500), w);
    smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, 5, 500), w);
    smk37_map_event(&m, SMK37_EVENT(SMK37_EV_PAD, 1, 500), w);

    // With room for only two messages, the third stays down for the next call.
    CHECK_EQ(smk37_map_release_all(&m, out, 4), 4);
    CHECK_EQ(out[0], 0x40803200u); // key 2: note 50
    CHECK_EQ(out[2], 0x40803500u); // key 5: note 53
    CHECK_EQ(smk37_map_release_all(&m, out, 8), 2);
    CHECK_EQ(out[0], 0x41892500u); // pad 1: note 37, channel 9, the pads' group
    CHECK_EQ(smk37_map_release_all(&m, out, 8), 0);
}

static void test_smk37_map_set_protocol(void)
{
    smk37_map m;
    uint32_t w[2], out[8];
    smk37_map_init(&m, MU_PROTOCOL_MIDI2);
    smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, 2, 500), w);
    smk37_map_event(&m, SMK37_EVENT(SMK37_EV_PAD, 1, 500), w);

    // The host has reset itself, so nothing is sent for the notes that were down, and the new protocol applies.
    smk37_map_set_protocol(&m, MU_PROTOCOL_MIDI1);
    CHECK_EQ(smk37_map_release_all(&m, out, 8), 0);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, 2, 0), w), 0);
    CHECK_EQ(smk37_map_event(&m, SMK37_EVENT(SMK37_EV_KEY, 3, 1023), w), 1);
    CHECK_EQ(w[0], 0x2090337Fu);
}

static void test_ble_ump(void)
{
    // The UUIDs, most significant byte first.
    CHECK_EQ(mu_ble_midi_service_uuid[0], 0x03);
    CHECK_EQ(mu_ble_midi_service_uuid[15], 0x00);
    CHECK_EQ(mu_ble_midi1_characteristic_uuid[0], 0x77);
    CHECK_EQ(mu_ble_midi1_characteristic_uuid[15], 0xF3);
    CHECK_EQ(mu_ble_ump_characteristic_uuid[0], 0xC3);
    CHECK_EQ(mu_ble_ump_characteristic_uuid[15], 0xFE);

    // Words go out most significant byte first, with no framing.
    const uint32_t words[] = {0x20903C7Fu, 0x40903C00u, 0x80000000u};
    uint8_t bytes[64];
    static const uint8_t expected[] = {0x20, 0x90, 0x3C, 0x7F, 0x40, 0x90, 0x3C, 0x00, 0x80, 0x00, 0x00, 0x00};
    CHECK_EQ(mu_ble_ump_pack(words, 3, bytes), 12);
    CHECK(memcmp(bytes, expected, sizeof expected) == 0);

    // Holding while the stack's buffer drains: only with a backlog, less than a full notification waiting, and within
    // the limit.
    CHECK(mu_ble_hold(12, 12, 200, 0, 15000));
    CHECK(mu_ble_hold(490, 199, 200, 14999, 15000));
    CHECK(!mu_ble_hold(0, 12, 200, 0, 15000));       // the stack is empty: send now
    CHECK(!mu_ble_hold(12, 200, 200, 0, 15000));     // a full notification is waiting
    CHECK(!mu_ble_hold(12, 12, 200, 15000, 15000));  // held long enough
    // A 4-byte, an 8-byte and a 16-byte message back to back: a MIDI 1.0 Control Change, a MIDI 2.0 Pitch Bend at
    // center, and a Function Block Discovery for every block.
    static const uint8_t three[] = {0x22, 0xB0, 0x07, 0x7F, 0x41, 0xE3, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00,
                                    0xF0, 0x10, 0xFF, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                    0x00, 0x00, 0x00, 0x00};
    uint32_t out[16];
    int malformed = 7;
    CHECK_EQ(mu_ble_ump_unpack(three, sizeof three, out, 16, &malformed), 7);
    CHECK_EQ(malformed, 0);
    CHECK_EQ(out[0], 0x22B0077Fu);
    CHECK_EQ(out[1], 0x41E30000u);
    CHECK_EQ(out[2], 0x80000000u);
    CHECK_EQ(out[3], 0xF010FF03u);
    CHECK_EQ(out[6], 0);

    // A message cut short ends the parse: it, and anything after it, is discarded.
    static const uint8_t cut[] = {0x20, 0x90, 0x3C, 0x7F, 0x40, 0x90, 0x3C, 0x00, 0x20, 0x90, 0x3C, 0x7F};
    CHECK_EQ(mu_ble_ump_unpack(cut, 8, out, 16, &malformed), 1);
    CHECK_EQ(malformed, 1);
    // Bytes left over that cannot make a word.
    CHECK_EQ(mu_ble_ump_unpack(cut, 6, out, 16, &malformed), 1);
    CHECK_EQ(malformed, 1);
    // Running out of room in out is not the sender's fault.
    CHECK_EQ(mu_ble_ump_unpack(three, 12, out, 1, &malformed), 1);
    CHECK_EQ(malformed, 0);
    CHECK_EQ(mu_ble_ump_unpack(three, 0, out, 16, &malformed), 0);
    CHECK_EQ(malformed, 0);

    // A payload takes whole messages only. A message that does not fit waits, and later ones do not jump it.
    uint32_t storage[64];
    mu_ump_queue q;
    mu_ump_queue_init(&q, storage, 64);
    const uint32_t m1[] = {0x20903C7Fu};
    const uint32_t m2[] = {0x40903C00u, 0x80000000u};
    const uint32_t m4[] = {0xF0000101u, 0, 0, 0};
    const uint32_t m1b[] = {0x20803C00u};
    mu_ump_queue_push(&q, m1, 1);
    mu_ump_queue_push(&q, m2, 2);
    mu_ump_queue_push(&q, m4, 4);
    mu_ump_queue_push(&q, m1b, 1);

    CHECK_EQ(mu_ble_ump_take_payload(&q, 3, bytes), 0);   // no room for even the first message
    CHECK_EQ(mu_ble_ump_take_payload(&q, 20, bytes), 12); // 5 words fit: the 1-word and 2-word messages
    CHECK(memcmp(bytes, expected, sizeof expected) == 0);
    CHECK_EQ(mu_ump_queue_size(&q), 5);
    CHECK_EQ(mu_ble_ump_take_payload(&q, 20, bytes), 20); // the 4-word message, then the 1-word one
    CHECK_EQ(bytes[0], 0xF0);
    CHECK_EQ(bytes[16], 0x20);
    CHECK_EQ(bytes[17], 0x80);
    CHECK_EQ(mu_ble_ump_take_payload(&q, 20, bytes), 0);
}

static void test_ble_midi1(void)
{
    uint8_t buffer[32];
    mu_ble1_packet p;

    // Timestamp 0x1234: the high 6 bits are 0x24 (header 0xA4) and the low 7 bits are 0x34 (timestamp byte 0xB4).
    mu_ble1_packet_begin(&p, buffer, 20);
    static const uint8_t note_on[] = {0x90, 0x3C, 0x7F};
    static const uint8_t note_off[] = {0x80, 0x3C, 0x00};
    static const uint8_t controller[] = {0xB0, 0x07, 0x64};
    CHECK_EQ(mu_ble1_packet_add(&p, 0x1234, note_on, 3), 1);
    CHECK_EQ(p.length, 5);
    CHECK_EQ(buffer[0], 0xA4);
    CHECK_EQ(buffer[1], 0xB4);
    CHECK_EQ(buffer[2], 0x90);
    CHECK_EQ(buffer[4], 0x7F);

    // The same timestamp again, and one a millisecond later: each message has its own timestamp byte.
    CHECK_EQ(mu_ble1_packet_add(&p, 0x1234, note_off, 3), 1);
    CHECK_EQ(mu_ble1_packet_add(&p, 0x1235, controller, 3), 1);
    CHECK_EQ(p.length, 13);
    CHECK_EQ(buffer[5], 0xB4);
    CHECK_EQ(buffer[9], 0xB5);
    CHECK_EQ(buffer[10], 0xB0);

    // A lower timestamp would read as a wrap, and a different high part cannot be told apart: start another packet.
    CHECK_EQ(mu_ble1_packet_add(&p, 0x1233, note_on, 3), 0);
    CHECK_EQ(mu_ble1_packet_add(&p, 0x1300, note_on, 3), 0);
    CHECK_EQ(p.length, 13);

    // Only what fits: 8 bytes holds the header, one message of 3 bytes and its timestamp, and not a second.
    mu_ble1_packet_begin(&p, buffer, 8);
    CHECK_EQ(mu_ble1_packet_add(&p, 0x1234, note_on, 3), 1);
    CHECK_EQ(mu_ble1_packet_add(&p, 0x1234, note_off, 3), 0);
    CHECK_EQ(p.length, 5);

    // The timestamp is 13 bits.
    mu_ble1_packet_begin(&p, buffer, 20);
    CHECK_EQ(mu_ble1_packet_add(&p, 0x2000 + 0x0081, note_on, 3), 1);
    CHECK_EQ(buffer[0], 0x81);
    CHECK_EQ(buffer[1], 0x81);

    // Two-byte and one-byte messages, and refusals.
    mu_ble1_packet_begin(&p, buffer, 20);
    static const uint8_t program[] = {0xC0, 0x05};
    static const uint8_t clock[] = {0xF8};
    CHECK_EQ(mu_ble1_packet_add(&p, 5, program, 2), 1);
    CHECK_EQ(mu_ble1_packet_add(&p, 5, clock, 1), 1);
    CHECK_EQ(p.length, 6);
    static const uint8_t short_note[] = {0x90, 0x3C};
    static const uint8_t high_data[] = {0x90, 0x3C, 0x80};
    static const uint8_t sysex[] = {0xF0};
    CHECK_EQ(mu_ble1_packet_add(&p, 5, short_note, 2), -1);
    CHECK_EQ(mu_ble1_packet_add(&p, 5, high_data, 3), -1);
    CHECK_EQ(mu_ble1_packet_add(&p, 5, sysex, 1), -1);
    CHECK_EQ(mu_ble1_packet_add(&p, 5, note_on, 0), -1);
    CHECK_EQ(p.length, 6);

    // From UMP: the group is dropped, and only MIDI 1.0 messages convert.
    mu_ble1_packet_begin(&p, buffer, 20);
    CHECK_EQ(mu_ble1_packet_add_ump(&p, 0, mu_m1_note_on(3, 0, 60, 127)), 1);
    CHECK_EQ(mu_ble1_packet_add_ump(&p, 0, mu_m1_pitch_bend(0, 0, 0x2000)), 1);
    CHECK_EQ(p.length, 9);
    CHECK_EQ(buffer[2], 0x90);
    CHECK_EQ(buffer[3], 0x3C);
    CHECK_EQ(buffer[4], 0x7F);
    CHECK_EQ(buffer[6], 0xE0);
    CHECK_EQ(buffer[7], 0x00);
    CHECK_EQ(buffer[8], 0x40);
    CHECK_EQ(mu_ble1_packet_add_ump(&p, 0, 0x40903C00u), -1);

    // System Real Time is message type 1.
    CHECK_EQ(mu_ble1_packet_add_ump(&p, 0, 0x10F80000u), 1);
    CHECK_EQ(p.length, 11);
    CHECK_EQ(buffer[10], 0xF8);
    CHECK_EQ(mu_ble1_packet_add_ump(&p, 0, 0x20F80000u), -1);
}

// ---- GATT table -----------------------------------------------------------------------------------------------

typedef struct
{
    uint16_t flags;
    uint16_t handle;
    const uint8_t *type;   // 2 bytes, or 16 when the flags say so
    size_t type_length;
    const uint8_t *value;
    size_t value_length;
} gatt_entry;

// Walks mu_ble_gatt_profile the way the stack does, checking the sizes as it goes. Returns the number of entries.
static size_t parse_gatt_profile(gatt_entry *entries, size_t max_entries)
{
    size_t count = 0;
    size_t offset = 0;
    for (;;)
    {
        CHECK(offset + 2 <= mu_ble_gatt_profile_size);
        if (offset + 2 > mu_ble_gatt_profile_size) break;
        const uint8_t *e = mu_ble_gatt_profile + offset;
        const size_t size = (size_t)(e[0] | (e[1] << 8));
        if (size == 0)
        {
            CHECK_EQ(offset + 2, mu_ble_gatt_profile_size);
            break;
        }
        CHECK(size >= 8 && offset + size + 2 <= mu_ble_gatt_profile_size);
        if (size < 8 || offset + size + 2 > mu_ble_gatt_profile_size || count == max_entries) break;

        gatt_entry *g = &entries[count++];
        g->flags = (uint16_t)(e[2] | (e[3] << 8));
        g->handle = (uint16_t)(e[4] | (e[5] << 8));
        g->type = e + 6;
        g->type_length = (g->flags & 0x0200) ? 16 : 2;
        CHECK(6 + g->type_length <= size);
        g->value = e + 6 + g->type_length;
        g->value_length = size - 6 - g->type_length;
        offset += size;
    }
    return count;
}

// True when the little-endian bytes are the text-order UUID reversed.
static int uuid_matches(const uint8_t *little_endian, const uint8_t text_order[16])
{
    for (size_t i = 0; i < 16; i++)
    {
        if (little_endian[i] != text_order[15 - i]) return 0;
    }
    return 1;
}

static void test_ble_gatt_profile(void)
{
    gatt_entry e[16];
    const size_t n = parse_gatt_profile(e, 16);
    CHECK_EQ(n, 10);
    if (n != 10) return;

    // Handles count up from 1 with no gaps, and each entry's handle is the one the firmware names.
    for (size_t i = 0; i < n; i++) CHECK_EQ(e[i].handle, i + 1);
    CHECK_EQ(e[0].handle, MU_BLE_GATT_GAP_SERVICE);
    CHECK_EQ(e[2].handle, MU_BLE_GATT_DEVICE_NAME_VALUE);
    CHECK_EQ(e[3].handle, MU_BLE_GATT_MIDI_SERVICE);
    CHECK_EQ(e[5].handle, MU_BLE_GATT_UMP_VALUE);
    CHECK_EQ(e[6].handle, MU_BLE_GATT_UMP_CCC);
    CHECK_EQ(e[8].handle, MU_BLE_GATT_MIDI1_VALUE);
    CHECK_EQ(e[9].handle, MU_BLE_GATT_MIDI1_CCC);

    // Generic Access: service 0x1800, then the device name (0x2A00), read only and supplied by the application.
    CHECK_EQ(e[0].type_length, 2);
    CHECK_EQ(e[0].type[0] | (e[0].type[1] << 8), 0x2800);
    CHECK_EQ(e[0].value_length, 2);
    CHECK_EQ(e[0].value[0] | (e[0].value[1] << 8), 0x1800);
    CHECK_EQ(e[1].type[0] | (e[1].type[1] << 8), 0x2803);
    CHECK_EQ(e[1].value_length, 5);
    CHECK_EQ(e[1].value[0], 0x02);
    CHECK_EQ(e[1].value[1] | (e[1].value[2] << 8), MU_BLE_GATT_DEVICE_NAME_VALUE);
    CHECK_EQ(e[1].value[3] | (e[1].value[4] << 8), 0x2A00);
    CHECK_EQ(e[2].flags, 0x0102);
    CHECK_EQ(e[2].type[0] | (e[2].type[1] << 8), 0x2A00);
    CHECK_EQ(e[2].value_length, 0);

    // The MIDI Service, with its UUID.
    CHECK_EQ(e[3].type[0] | (e[3].type[1] << 8), 0x2800);
    CHECK_EQ(e[3].value_length, 16);
    CHECK(uuid_matches(e[3].value, mu_ble_midi_service_uuid));

    // Each characteristic: a declaration naming its value, a value entry with the 128-bit UUID as its type, and a
    // Client Characteristic Configuration descriptor. Properties: read, write without response, notify.
    static const struct
    {
        size_t first;
        const uint8_t *uuid;
        uint16_t value_handle;
    } characteristics[] = {
        {4, mu_ble_ump_characteristic_uuid, MU_BLE_GATT_UMP_VALUE},
        {7, mu_ble_midi1_characteristic_uuid, MU_BLE_GATT_MIDI1_VALUE},
    };
    for (size_t c = 0; c < 2; c++)
    {
        const gatt_entry *decl = &e[characteristics[c].first];
        const gatt_entry *value = decl + 1;
        const gatt_entry *ccc = decl + 2;

        CHECK_EQ(decl->type[0] | (decl->type[1] << 8), 0x2803);
        CHECK_EQ(decl->value_length, 19);
        CHECK_EQ(decl->value[0], 0x16);
        CHECK_EQ(decl->value[1] | (decl->value[2] << 8), characteristics[c].value_handle);
        CHECK(uuid_matches(decl->value + 3, characteristics[c].uuid));

        CHECK_EQ(value->handle, characteristics[c].value_handle);
        CHECK_EQ(value->type_length, 16);
        CHECK(uuid_matches(value->type, characteristics[c].uuid));
        CHECK_EQ(value->value_length, 0);
        // read | write without response | notify | application-supplied | 128-bit UUID
        CHECK_EQ(value->flags, 0x0316);

        CHECK_EQ(ccc->type[0] | (ccc->type[1] << 8), 0x2902);
        CHECK_EQ(ccc->flags, 0x010A);
        CHECK_EQ(ccc->value_length, 2);
        CHECK_EQ(ccc->value[0] | (ccc->value[1] << 8), 0);
    }
}

// ---- BLE peripheral -------------------------------------------------------------------------------------------

static void test_ump_queue_pop_one(void)
{
    uint32_t storage[8];
    mu_ump_queue q;
    mu_ump_queue_init(&q, storage, 8);
    uint32_t out[4];
    CHECK_EQ(mu_ump_queue_pop_one(&q, out), 0);

    const uint32_t words[] = {0x20903C40u, 0x40903C00u, 0xAAAA0000u, 0x20803C00u};
    CHECK_EQ(mu_ump_queue_push(&q, words, 4), 4);
    CHECK_EQ(mu_ump_queue_pop_one(&q, out), 1);
    CHECK_EQ(out[0], 0x20903C40u);
    CHECK_EQ(mu_ump_queue_pop_one(&q, out), 2);
    CHECK_EQ(out[0], 0x40903C00u);
    CHECK_EQ(out[1], 0xAAAA0000u);
    CHECK_EQ(mu_ump_queue_pop_one(&q, out), 1);
    CHECK_EQ(out[0], 0x20803C00u);
    CHECK_EQ(mu_ump_queue_pop_one(&q, out), 0);
    CHECK_EQ(mu_ump_queue_size(&q), 0);
}

static void test_ble_peripheral_subscriptions(void)
{
    mu_endpoint_config c = make_endpoint_config();
    mu_ble_peripheral p;
    mu_blep_connected(&p, &c);

    CHECK_EQ(p.payload, MU_BLE_DEFAULT_PAYLOAD);
    CHECK_EQ(mu_blep_protocol(&p), 0);
    CHECK_EQ(mu_blep_read_ccc(&p, MU_BLE_CHARACTERISTIC_UMP), 0);

    // One characteristic at a time: the second subscription is refused with ATT error 0x80 and changes nothing.
    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_UMP, 1), 0);
    CHECK_EQ(mu_blep_read_ccc(&p, MU_BLE_CHARACTERISTIC_UMP), 1);
    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_MIDI1, 1), 0x80);
    CHECK_EQ(mu_blep_read_ccc(&p, MU_BLE_CHARACTERISTIC_MIDI1), 0);
    CHECK_EQ(p.subscribed, MU_BLE_CHARACTERISTIC_UMP);

    // Subscribing again to the active one is fine. Turning off the other one does nothing.
    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_UMP, 1), 0);
    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_MIDI1, 0), 0);
    CHECK_EQ(p.subscribed, MU_BLE_CHARACTERISTIC_UMP);

    // After the first is turned off the other can be used, and then it is the first that is refused.
    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_UMP, 0), 0);
    CHECK_EQ(p.subscribed, MU_BLE_CHARACTERISTIC_NONE);
    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_MIDI1, 1), 0);
    CHECK_EQ(mu_blep_protocol(&p), MU_PROTOCOL_MIDI1);
    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_UMP, 1), 0x80);

    // Only bit 0 (notifications) subscribes. Indications alone do not.
    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_MIDI1, 2), 0);
    CHECK_EQ(p.subscribed, MU_BLE_CHARACTERISTIC_NONE);

    // A new connection starts clean.
    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_UMP, 1), 0);
    mu_blep_set_payload(&p, 100);
    CHECK_EQ(p.payload, 100);
    mu_blep_set_payload(&p, 5);
    CHECK_EQ(p.payload, MU_BLE_DEFAULT_PAYLOAD);
    mu_blep_connected(&p, &c);
    CHECK_EQ(p.subscribed, MU_BLE_CHARACTERISTIC_NONE);
    CHECK_EQ(p.payload, MU_BLE_DEFAULT_PAYLOAD);
}

static void test_ble_peripheral_ump_stream(void)
{
    mu_endpoint_config c = make_endpoint_config();
    mu_ble_peripheral p;
    mu_blep_connected(&p, &c);

    uint32_t request[4];
    uint8_t bytes[32];
    uint32_t replies[128];

    // Not subscribed: a write cannot be answered, so it is ignored.
    discovery(request, 0x1F);
    mu_ble_ump_pack(request, 4, bytes);
    CHECK_EQ(mu_blep_receive_ump(&p, bytes, 16, replies, 128), 0);
    CHECK_EQ(p.discovered, 0);

    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_UMP, 1), 0);
    CHECK_EQ(mu_blep_protocol(&p), 0);   // subscribed, but the central has not discovered the endpoint

    // Discovery is answered, and the peripheral is in the MIDI 1.0 Protocol until the central asks for MIDI 2.0.
    const size_t n = mu_blep_receive_ump(&p, bytes, 16, replies, 128);
    CHECK_EQ(n, 24);
    CHECK_EQ(replies[0], 0xF0010101u);
    CHECK_EQ(replies[20], 0xF0060100u);
    CHECK_EQ(mu_blep_protocol(&p), MU_PROTOCOL_MIDI1);

    request[0] = 0xF0050200u;   // Stream Configuration Request: MIDI 2.0 Protocol
    request[1] = request[2] = request[3] = 0;
    mu_ble_ump_pack(request, 4, bytes);
    CHECK_EQ(mu_blep_receive_ump(&p, bytes, 16, replies, 128), 4);
    CHECK_EQ(replies[0], 0xF0060200u);
    CHECK_EQ(mu_blep_protocol(&p), MU_PROTOCOL_MIDI2);

    // A write with a whole discovery, then half a message: the discovery is answered, the rest is thrown away.
    discovery(request, MU_FILTER_STREAM_CONFIG);
    mu_ble_ump_pack(request, 4, bytes);
    bytes[16] = 0xF0;
    bytes[17] = 0x05;
    CHECK_EQ(mu_blep_receive_ump(&p, bytes, 18, replies, 128), 4);

    // A write whose first message is malformed (a reserved message type of size 0 is not possible, so cut a
    // 4-word message short) is thrown away whole, and does not mark the endpoint as discovered.
    mu_blep_connected(&p, &c);
    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_UMP, 1), 0);
    discovery(request, 0x1F);
    mu_ble_ump_pack(request, 4, bytes);
    CHECK_EQ(mu_blep_receive_ump(&p, bytes, 12, replies, 128), 0);
    CHECK_EQ(p.discovered, 0);

    // Turning notifications off and on starts the stream over.
    CHECK_EQ(mu_blep_receive_ump(&p, bytes, 16, replies, 128), 24);
    CHECK_EQ(p.discovered, 1);
    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_UMP, 0), 0);
    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_UMP, 1), 0);
    CHECK_EQ(p.discovered, 0);
    CHECK_EQ(p.endpoint.protocol, MU_PROTOCOL_MIDI1);
}

static void test_ble_peripheral_notifications(void)
{
    mu_endpoint_config c = make_endpoint_config();
    mu_ble_peripheral p;
    mu_blep_connected(&p, &c);
    uint32_t storage[32];
    mu_ump_queue q;
    mu_ump_queue_init(&q, storage, 32);
    uint8_t out[64];

    // Nothing subscribed: nothing is sent, and the queue is left alone.
    const uint32_t note_on = mu_m1_note_on(0, 0, 60, 100);
    const uint32_t note_off = mu_m1_note_off(0, 0, 60, 0);
    CHECK_EQ(mu_ump_queue_push(&q, &note_on, 1), 1);
    CHECK_EQ(mu_blep_next_notification(&p, &q, 0, out, sizeof(out)), 0);
    CHECK_EQ(mu_ump_queue_size(&q), 1);

    // UMP characteristic: big-endian words, whole messages, and no more than the payload.
    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_UMP, 1), 0);
    const uint32_t two_word[2] = {0x40903C00u, 0xFFFF0000u};
    CHECK_EQ(mu_ump_queue_push(&q, &note_off, 1), 1);
    CHECK_EQ(mu_ump_queue_push(&q, two_word, 2), 2);
    mu_blep_set_payload(&p, 20);
    size_t n = mu_blep_next_notification(&p, &q, 0, out, sizeof(out));
    CHECK_EQ(n, 16);   // 3 messages = 4 words, the payload holds 5
    CHECK_EQ(out[0], 0x20);
    CHECK_EQ(out[1], 0x90);
    CHECK_EQ(out[2], 0x3C);
    CHECK_EQ(out[3], 0x64);
    CHECK_EQ(out[12], 0xFF);
    CHECK_EQ(out[13], 0xFF);
    CHECK_EQ(mu_ump_queue_size(&q), 0);
    CHECK_EQ(mu_blep_next_notification(&p, &q, 0, out, sizeof(out)), 0);

    // The caller's buffer limits it too.
    mu_ump_queue_push(&q, &note_on, 1);
    mu_ump_queue_push(&q, &note_on, 1);
    CHECK_EQ(mu_blep_next_notification(&p, &q, 0, out, 4), 4);
    CHECK_EQ(mu_ump_queue_size(&q), 1);
    mu_ump_queue_clear(&q);

    // MIDI 1.0 characteristic: a packet with a header, a timestamp for each message, and only MIDI 1.0 messages.
    mu_blep_connected(&p, &c);
    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_MIDI1, 1), 0);
    const uint32_t clock_message = 0x10F80000u;
    mu_ump_queue_push(&q, &note_on, 1);
    mu_ump_queue_push(&q, two_word, 2);   // not MIDI 1.0: dropped
    mu_ump_queue_push(&q, &clock_message, 1);
    n = mu_blep_next_notification(&p, &q, 0x1234, out, sizeof(out));
    // 0x1234 is 0x1234 & 0x1FFF = 0x1234: high 6 bits 0x24, low 7 bits 0x34.
    CHECK_EQ(n, 1 + 4 + 2);
    CHECK_EQ(out[0], 0xA4);
    CHECK_EQ(out[1], 0xB4);
    CHECK_EQ(out[2], 0x90);
    CHECK_EQ(out[3], 0x3C);
    CHECK_EQ(out[4], 0x64);
    CHECK_EQ(out[5], 0xB4);
    CHECK_EQ(out[6], 0xF8);
    CHECK_EQ(mu_ump_queue_size(&q), 0);

    // A packet that is full carries the next message over to the following one, and keeps the order.
    mu_blep_set_payload(&p, 20);
    mu_ump_queue_push(&q, &note_on, 1);
    mu_ump_queue_push(&q, &note_off, 1);
    mu_ump_queue_push(&q, &clock_message, 1);
    mu_ump_queue_push(&q, &note_on, 1);
    mu_ump_queue_push(&q, &note_off, 1);
    n = mu_blep_next_notification(&p, &q, 7, out, 10);   // header + 2 messages (4 + 4) = 9; a third needs 2 more
    CHECK_EQ(n, 9);
    CHECK_EQ(out[2], 0x90);
    CHECK_EQ(out[6], 0x80);
    n = mu_blep_next_notification(&p, &q, 8, out, sizeof(out));
    CHECK_EQ(out[0], 0x80);
    CHECK_EQ(out[1], 0x88);
    CHECK_EQ(out[2], 0xF8);   // the message that did not fit comes first, with the later timestamp
    CHECK_EQ(out[3], 0x88);
    CHECK_EQ(out[4], 0x90);
    CHECK_EQ(n, 1 + 2 + 4 + 4);
    CHECK_EQ(mu_ump_queue_size(&q), 0);
    CHECK_EQ(mu_blep_next_notification(&p, &q, 9, out, sizeof(out)), 0);

    // Protocol for the keyboard map: MIDI 1.0 on this characteristic, with no discovery needed.
    CHECK_EQ(mu_blep_protocol(&p), MU_PROTOCOL_MIDI1);
}

static void test_jr_words_and_time(void)
{
    CHECK_EQ(mu_jr_clock(0x1234), 0x00101234u);
    CHECK_EQ(mu_jr_timestamp(0xABCD), 0x0020ABCDu);
    CHECK(mu_jr_is_clock(0x00101234u));
    CHECK(!mu_jr_is_clock(0x0020ABCDu));
    CHECK(mu_jr_is_timestamp(0x0020ABCDu));
    CHECK(!mu_jr_is_timestamp(0x00000000u));   // NOOP
    CHECK(!mu_jr_is_timestamp(0x20203C40u));   // a MIDI 1.0 message whose second nibble pair looks like status 2

    // The first JR Timestamp of a notification, found message by message: a clock, then a MIDI 2.0 note on whose
    // second word looks like a timestamp, then the timestamp itself.
    {
        const uint32_t words[] = {0x00101111u, 0x40903C00u, 0x00202222u, 0x00203333u, 0x40903C00u, 0xFFFF0000u};
        uint8_t bytes[sizeof words];
        mu_ble_ump_pack(words, 6, bytes);
        uint16_t found = 0;
        CHECK(mu_jr_first_timestamp(bytes, sizeof bytes, &found));
        CHECK_EQ(found, 0x3333);
        CHECK(!mu_jr_first_timestamp(bytes, 12, &found));   // only the clock and the note
        CHECK(!mu_jr_first_timestamp(bytes, 10, &found));   // ends inside the note
        CHECK(!mu_jr_first_timestamp(bytes, 0, &found));
    }
    // 24 MHz: 768 counter ticks to a JR tick. The counter wraps in the middle, and nothing is lost to rounding.
    mu_jr_time t;
    mu_jr_time_start(&t, 24000000u, 0xFFFFFF00u);
    CHECK_EQ(mu_jr_time_now(&t, 0xFFFFFF00u), 0);
    CHECK_EQ(mu_jr_time_now(&t, 0xFFFFFF00u + 767u), 0);
    CHECK_EQ(mu_jr_time_now(&t, 0xFFFFFF00u + 768u), 1);           // past the wrap
    CHECK_EQ(mu_jr_time_now(&t, 0xFFFFFF00u + 768u * 31250u), 31250);

    // A crystal that isn't a whole number of JR ticks: 19.2 MHz is 614.4 counter ticks to one. Read in uneven steps
    // for a second, it still comes to 31250 exactly.
    mu_jr_time_start(&t, 19200000u, 5);
    uint32_t counter = 5;
    uint32_t jr = 0;
    for (int i = 0; i < 19200; i++)
    {
        counter += (i & 1) ? 333u : 1667u;   // 1000 a step on average
        const uint32_t next = mu_jr_time_now(&t, counter);
        CHECK(next >= jr);
        jr = next;
    }
    CHECK_EQ(counter - 5u, 19200000u);
    CHECK_EQ(jr, 31250);

    // No counter, no time.
    mu_jr_time_start(&t, 0, 0);
    CHECK_EQ(mu_jr_time_now(&t, 123456u), 0);
}

static void test_jr_clock_schedule(void)
{
    // The period after the burst: whole intervals and 0.618 of one, at least 75 ms and at most 100 ms.
    CHECK_EQ(mu_jr_clock_period_us(0), 97000);
    CHECK_EQ(mu_jr_clock_period_us(7500), 79635);     // 10.618 intervals
    CHECK_EQ(mu_jr_clock_period_us(11250), 85703);    // 7.618, rounded to the nearest microsecond
    CHECK_EQ(mu_jr_clock_period_us(15000), 84270);    // 5.618
    CHECK_EQ(mu_jr_clock_period_us(30000), 78540);    // 2.618
    CHECK_EQ(mu_jr_clock_period_us(90000), 55620);    // 1.618 would be over 100 ms, so 0.618
    CHECK_EQ(mu_jr_clock_period_us(150000), 92700);
    CHECK_EQ(mu_jr_clock_period_us(170000), 97000);   // even 0.618 is over 100 ms

    // 7.5 ms: 12 clocks 8.125 ms (253.9 JR ticks) apart, then every 79.635 ms (2488.6 ticks), each worked out from
    // the start.
    mu_jr_schedule s;
    mu_jr_schedule_start(&s, 1000, 7500);
    CHECK(mu_jr_schedule_is_due(&s, 1000));
    CHECK(!mu_jr_schedule_is_due(&s, 999));
    mu_jr_schedule_advance(&s, 1000);
    CHECK_EQ(mu_jr_schedule_due(&s), 1254);
    mu_jr_schedule_advance(&s, 1254);
    CHECK_EQ(mu_jr_schedule_due(&s), 1508);
    for (int i = 2; i < 11; i++)
    {
        mu_jr_schedule_advance(&s, mu_jr_schedule_due(&s));
    }
    CHECK_EQ(mu_jr_schedule_due(&s), 3793);   // the 12th: 11 x 8125 us = 2792.97 ticks
    mu_jr_schedule_advance(&s, 3793);
    CHECK_EQ(mu_jr_schedule_due(&s), 6282);   // + 2489
    mu_jr_schedule_advance(&s, 6282);
    CHECK_EQ(mu_jr_schedule_due(&s), 8771);
    mu_jr_schedule_advance(&s, 8771);
    CHECK_EQ(mu_jr_schedule_due(&s), 11259);  // 2 x 79635 us = 4977.2 ticks from 6282: no rounding builds up

    // A sender that falls more than a period behind sends one clock at once, then carries on from the grid.
    mu_jr_schedule_start(&s, 1000, 7500);
    for (int i = 0; i < 12; i++)
    {
        mu_jr_schedule_advance(&s, mu_jr_schedule_due(&s));
    }
    CHECK_EQ(mu_jr_schedule_due(&s), 6282);
    mu_jr_schedule_advance(&s, 13849);
    CHECK_EQ(mu_jr_schedule_due(&s), 13748);  // the 4th period clock: the last one not still ahead
    CHECK(mu_jr_schedule_is_due(&s, 13849));
    mu_jr_schedule_advance(&s, 13850);
    CHECK_EQ(mu_jr_schedule_due(&s), 16236);
    CHECK(!mu_jr_schedule_is_due(&s, 13850));

    // Interval unknown: 16 clocks 8 ms (250 ticks) apart, then every 97 ms.
    mu_jr_schedule_start(&s, 0, 0);
    CHECK_EQ(s.burst_count, 16);
    for (int i = 0; i < 16; i++)
    {
        CHECK_EQ(mu_jr_schedule_due(&s), (uint32_t)i * 250u);
        mu_jr_schedule_advance(&s, mu_jr_schedule_due(&s));
    }
    CHECK_EQ(mu_jr_schedule_due(&s), 3750u + 3031u);

    // An interval whose burst spacing would be over 100 ms uses the unknown-interval burst.
    mu_jr_schedule_start(&s, 0, 100000);
    CHECK_EQ(s.burst_count, 16);
    CHECK_EQ(s.period_us, 61800);

    // JR time wraps at 2^32; due times are compared by difference.
    mu_jr_schedule_start(&s, 0xFFFFFF80u, 15000);
    mu_jr_schedule_advance(&s, 0xFFFFFF80u);
    CHECK_EQ(mu_jr_schedule_due(&s), 0xFFFFFF80u + 508u);   // 16.25 ms = 507.8 ticks, past the wrap
    CHECK(!mu_jr_schedule_is_due(&s, 0xFFFFFFFFu));
    CHECK(mu_jr_schedule_is_due(&s, 0x0000017Cu));

    mu_jr_schedule_stop(&s);
    CHECK(!mu_jr_schedule_is_due(&s, 0x10000000u));
}

// Sends clocks the way the firmware does: each as soon as it's due, and when one is overdue, the next pass a tick
// later. Nothing goes during a 250 ms stall stall_after_s seconds into the connection. Counts the clocks in the 2
// seconds after the stall, and the longest time between two of them.
static void jr_run_with_stall(uint32_t interval_us, uint32_t stall_after_s, uint32_t *clocks, uint32_t *longest_gap)
{
    mu_jr_schedule s;
    mu_jr_schedule_start(&s, 0, interval_us);
    const uint32_t stall_start = stall_after_s * MU_JR_TICKS_PER_SECOND;
    const uint32_t stall_end = stall_start + MU_JR_TICKS_PER_SECOND / 4;
    const uint32_t end = stall_end + 2 * MU_JR_TICKS_PER_SECOND;
    uint32_t t = 0;
    uint32_t previous = 0;
    *clocks = 0;
    *longest_gap = 0;

    while ((int32_t)(t - end) < 0)
    {
        if ((int32_t)(t - stall_start) >= 0 && (int32_t)(t - stall_end) < 0)
        {
            t = stall_end;
            continue;
        }
        if (mu_jr_schedule_is_due(&s, t))
        {
            if ((int32_t)(t - stall_end) >= 0)
            {
                if (*clocks && t - previous > *longest_gap) *longest_gap = t - previous;
                previous = t;
                (*clocks)++;
            }
            mu_jr_schedule_advance(&s, t);
        }
        const uint32_t due = mu_jr_schedule_due(&s);
        t = (int32_t)(due - t) > 0 ? due : t + 1;
    }
}

static void test_jr_clock_schedule_after_long_stall(void)
{
    // Rounding the period to whole ticks used to drift off the grid: an hour in, a stall left 15 ms connections with
    // no clock for over half a second, and 7.5 ms connections sending a clock every tick. Now the 2 seconds after the
    // stall hold what they would anyway (up to one more than whole periods fit), plus the late clock and the one sent
    // at once after it, and no two clocks are more than 100 ms (3125 ticks) apart.
    static const uint32_t intervals[] = {7500, 15000};
    static const uint32_t stalls[] = {60, 1200, 3600};
    for (size_t i = 0; i < sizeof intervals / sizeof intervals[0]; i++)
    {
        const uint32_t period = mu_jr_clock_period_us(intervals[i]);
        for (size_t j = 0; j < sizeof stalls / sizeof stalls[0]; j++)
        {
            uint32_t clocks;
            uint32_t gap;
            jr_run_with_stall(intervals[i], stalls[j], &clocks, &gap);
            CHECK(clocks >= 2000000u / period);
            CHECK(clocks <= 2000000u / period + 3);
            CHECK(gap <= 3125);
        }
    }
}

static void test_ble_ump_timed(void)
{
    uint32_t storage[16];
    mu_ump_queue q;
    mu_ump_queue_init(&q, storage, 16);
    uint8_t out[64];

    // Two messages made at the same time share one timestamp in a payload.
    const uint32_t messages[3] = {0x40903C00u, 0xFFFF0000u, 0x20B00140u};
    CHECK_EQ(mu_ble_ump_queue_timed(&q, 0x0100, messages, 3), 3);
    CHECK_EQ(mu_ump_queue_size(&q), 5);
    CHECK_EQ(mu_ble_ump_take_timed_payload(&q, 64, 1, out), 16);
    CHECK_EQ(out[0], 0x00);
    CHECK_EQ(out[1], 0x20);
    CHECK_EQ(out[2], 0x01);
    CHECK_EQ(out[3], 0x00);
    CHECK_EQ(out[4], 0x40);
    CHECK_EQ(out[12], 0x20);
    CHECK_EQ(mu_ump_queue_size(&q), 0);

    // Different times get their own.
    CHECK_EQ(mu_ble_ump_queue_timed(&q, 0x0100, messages + 2, 1), 1);
    CHECK_EQ(mu_ble_ump_queue_timed(&q, 0x0101, messages + 2, 1), 1);
    CHECK_EQ(mu_ble_ump_take_timed_payload(&q, 64, 1, out), 16);
    CHECK_EQ(out[3], 0x00);
    CHECK_EQ(out[8], 0x00);
    CHECK_EQ(out[9], 0x20);
    CHECK_EQ(out[11], 0x01);

    // A message and its timestamp stay together, and each payload starts with a timestamp, even one the payload
    // before ended with.
    CHECK_EQ(mu_ble_ump_queue_timed(&q, 0x0200, messages, 3), 3);
    CHECK_EQ(mu_ble_ump_take_timed_payload(&q, 8, 1, out), 0);    // the first needs 12 bytes
    CHECK_EQ(mu_ble_ump_take_timed_payload(&q, 12, 1, out), 12);
    CHECK_EQ(out[2], 0x02);
    CHECK_EQ(out[4], 0x40);
    CHECK_EQ(mu_ble_ump_take_timed_payload(&q, 12, 1, out), 8);
    CHECK_EQ(out[1], 0x20);
    CHECK_EQ(out[2], 0x02);
    CHECK_EQ(out[4], 0x20);

    // Nothing goes in without room for its timestamp too, and the refused messages are counted.
    mu_ump_queue_init(&q, storage, 4);
    const uint32_t four[4] = {0xF0010101u, 0, 0, 0};
    CHECK_EQ(mu_ble_ump_queue_timed(&q, 1, four, 4), 0);   // needs 5
    CHECK_EQ(q.dropped, 1);
    const uint32_t three_notes[3] = {0x20903C40u, 0x20903E40u, 0x20904040u};
    CHECK_EQ(mu_ble_ump_queue_timed(&q, 1, three_notes, 3), 2);
    CHECK_EQ(q.dropped, 2);
    CHECK_EQ(mu_ump_queue_size(&q), 4);

    // A message queued without a timestamp goes without one.
    mu_ump_queue_init(&q, storage, 16);
    CHECK_EQ(mu_ump_queue_push(&q, messages + 2, 1), 1);
    CHECK_EQ(mu_ble_ump_queue_timed(&q, 7, messages + 2, 1), 1);
    CHECK_EQ(mu_ble_ump_take_timed_payload(&q, 64, 1, out), 12);
    CHECK_EQ(out[0], 0x20);
    CHECK_EQ(out[5], 0x20);
    CHECK_EQ(out[7], 0x07);

    // Once the stream has no timestamps, the ones still queued are left out.
    CHECK_EQ(mu_ble_ump_queue_timed(&q, 7, messages, 3), 3);
    CHECK_EQ(mu_ble_ump_take_timed_payload(&q, 64, 0, out), 12);
    CHECK_EQ(out[0], 0x40);
    CHECK_EQ(out[8], 0x20);
    CHECK_EQ(mu_ump_queue_size(&q), 0);
}

static void test_ble_peripheral_jr(void)
{
    mu_endpoint_config c = make_endpoint_config();
    c.supports_tx_jr = 1;
    mu_ble_peripheral p;
    mu_blep_connected(&p, &c);
    uint32_t storage[32];
    mu_ump_queue q;
    mu_ump_queue_init(&q, storage, 32);
    uint32_t request[4];
    uint8_t bytes[16];
    uint32_t replies[128];
    uint8_t out[64];

    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_UMP, 1), 0);
    discovery(request, 0x1F);
    mu_ble_ump_pack(request, 4, bytes);
    CHECK_EQ(mu_blep_receive_ump(&p, bytes, 16, replies, 128), 24);
    CHECK_EQ(replies[1], 0x81000301u);   // Endpoint Info: sends JR, doesn't receive it
    CHECK(!mu_blep_sends_jr(&p));

    // Until the central asks, nothing has a timestamp.
    const uint32_t note_on = mu_m1_note_on(0, 0, 60, 100);
    CHECK_EQ(mu_blep_queue(&p, &q, 0x0042, &note_on, 1), 1);
    CHECK_EQ(mu_blep_next_notification(&p, &q, 0, out, sizeof(out)), 4);

    // MIDI 2.0 with JR both ways: only sending is granted.
    request[0] = 0xF0050203u;
    request[1] = request[2] = request[3] = 0;
    mu_ble_ump_pack(request, 4, bytes);
    CHECK_EQ(mu_blep_receive_ump(&p, bytes, 16, replies, 128), 4);
    CHECK_EQ(replies[0], 0xF0060201u);
    CHECK(mu_blep_sends_jr(&p));
    CHECK_EQ(mu_blep_queue(&p, &q, 0x0042, &note_on, 1), 1);
    CHECK_EQ(mu_blep_next_notification(&p, &q, 0, out, sizeof(out)), 8);
    CHECK_EQ(out[1], 0x20);
    CHECK_EQ(out[3], 0x42);
    CHECK_EQ(out[4], 0x20);

    // Asked to stop, it stops, and a timestamp already queued is left out.
    CHECK_EQ(mu_blep_queue(&p, &q, 0x0043, &note_on, 1), 1);
    request[0] = 0xF0050200u;
    mu_ble_ump_pack(request, 4, bytes);
    CHECK_EQ(mu_blep_receive_ump(&p, bytes, 16, replies, 128), 4);
    CHECK_EQ(replies[0], 0xF0060200u);
    CHECK(!mu_blep_sends_jr(&p));
    CHECK_EQ(mu_blep_next_notification(&p, &q, 0, out, sizeof(out)), 4);
    CHECK_EQ(out[0], 0x20);

    // A new subscription starts without, and the MIDI 1.0 characteristic never has it.
    request[0] = 0xF0050201u;
    mu_ble_ump_pack(request, 4, bytes);
    CHECK_EQ(mu_blep_receive_ump(&p, bytes, 16, replies, 128), 4);
    CHECK(mu_blep_sends_jr(&p));
    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_UMP, 0), 0);
    CHECK(!mu_blep_sends_jr(&p));
    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_MIDI1, 1), 0);
    CHECK(!mu_blep_sends_jr(&p));

    // A configuration without it refuses it.
    mu_endpoint_config plain = make_endpoint_config();
    mu_blep_connected(&p, &plain);
    CHECK_EQ(mu_blep_write_ccc(&p, MU_BLE_CHARACTERISTIC_UMP, 1), 0);
    request[0] = 0xF0050201u;
    mu_ble_ump_pack(request, 4, bytes);
    CHECK_EQ(mu_blep_receive_ump(&p, bytes, 16, replies, 128), 4);
    CHECK_EQ(replies[0], 0xF0060200u);
    CHECK(!mu_blep_sends_jr(&p));
}

static void test_sysex7(void)
{
    uint32_t w[8];

    // Three bytes fit one complete packet: the noise request.
    const uint8_t request[] = {0x7D, 0x4E, 0x1E};
    CHECK_EQ(mu_sysex7_packets(0, request, sizeof request, w, 8), 2);
    CHECK_EQ(w[0], 0x30037D4Eu);
    CHECK_EQ(w[1], 0x1E000000u);

    // Eight bytes: a start packet of 6 and an end packet of 2, on group 3.
    const uint8_t eight[] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK_EQ(mu_sysex7_packets(2, eight, sizeof eight, w, 8), 4);
    CHECK_EQ(w[0], 0x32160102u);
    CHECK_EQ(w[1], 0x03040506u);
    CHECK_EQ(w[2], 0x32320708u);
    CHECK_EQ(w[3], 0u);

    // Thirteen bytes: start, continue, end with 1. Bytes are masked to 7 bits.
    const uint8_t thirteen[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0xFF};
    CHECK_EQ(mu_sysex7_words_for(sizeof thirteen), 6);
    CHECK_EQ(mu_sysex7_packets(0, thirteen, sizeof thirteen, w, 6), 6);
    CHECK_EQ(w[2], 0x30260708u);
    CHECK_EQ(w[4], 0x30317F00u);
    CHECK_EQ(mu_sysex7_packets(0, thirteen, sizeof thirteen, w, 5), 0);

    // An empty message is one complete packet with no bytes.
    CHECK_EQ(mu_sysex7_packets(1, NULL, 0, w, 2), 2);
    CHECK_EQ(w[0], 0x31000000u);

    // Reading back: only the last packet finishes the message.
    uint8_t buffer[16];
    mu_sysex7_reader r;
    mu_sysex7_reader_init(&r, buffer, sizeof buffer);
    mu_sysex7_packets(0, thirteen, sizeof thirteen, w, 6);
    CHECK_EQ(mu_sysex7_reader_add(&r, w[0], w[1]), 0);
    CHECK_EQ(mu_sysex7_reader_add(&r, w[2], w[3]), 0);
    CHECK_EQ(mu_sysex7_reader_add(&r, w[4], w[5]), 1);
    CHECK_EQ(r.length, 13);
    CHECK_EQ(buffer[0], 1);
    CHECK_EQ(buffer[11], 12);
    CHECK_EQ(buffer[12], 0x7F);
    CHECK_EQ(r.dropped, 0);

    // A message too long for the buffer is dropped whole, and the next one still reads.
    uint8_t small[8];
    mu_sysex7_reader_init(&r, small, sizeof small);
    CHECK_EQ(mu_sysex7_reader_add(&r, w[0], w[1]), 0);
    CHECK_EQ(mu_sysex7_reader_add(&r, w[2], w[3]), 0);
    CHECK_EQ(mu_sysex7_reader_add(&r, w[4], w[5]), 0);
    CHECK_EQ(r.dropped, 1);
    CHECK_EQ(mu_sysex7_reader_add(&r, 0x30037D4Eu, 0x1E000000u), 1);
    CHECK_EQ(r.length, 3);
    CHECK_EQ(small[2], 0x1E);

    // A continue with no start is dropped, and a start cuts off an unfinished message.
    mu_sysex7_reader_init(&r, buffer, sizeof buffer);
    CHECK_EQ(mu_sysex7_reader_add(&r, 0x30260708u, 0), 0);
    CHECK_EQ(r.dropped, 1);
    CHECK_EQ(mu_sysex7_reader_add(&r, 0x30160102u, 0x03040506u), 0);
    CHECK_EQ(mu_sysex7_reader_add(&r, 0x30160102u, 0x03040506u), 0);
    CHECK_EQ(r.dropped, 2);
    CHECK_EQ(mu_sysex7_reader_add(&r, 0x30320708u, 0), 1);
    CHECK_EQ(r.length, 8);
    // A packet from another group in the middle of a message is ignored.
    CHECK_EQ(mu_sysex7_reader_add(&r, 0x30160102u, 0x03040506u), 0);
    CHECK_EQ(mu_sysex7_reader_add(&r, 0x31320708u, 0), 0);
    CHECK_EQ(mu_sysex7_reader_add(&r, 0x30320708u, 0), 1);
    // Other message types are not SysEx.
    CHECK_EQ(mu_sysex7_reader_add(&r, 0x40903C00u, 0), 0);

    // A packet can't hold more than 6 bytes. One that says it does is broken, and so is its message.
    mu_sysex7_reader_init(&r, buffer, sizeof buffer);
    CHECK_EQ(mu_sysex7_reader_add(&r, 0x30070102u, 0x03040506u), 0);
    CHECK_EQ(r.dropped, 1);
    CHECK_EQ(mu_sysex7_reader_add(&r, 0x30160102u, 0x03040506u), 0);
    CHECK_EQ(mu_sysex7_reader_add(&r, 0x30390708u, 0), 0);
    CHECK_EQ(r.dropped, 2);
}

static void test_wheel_noise(void)
{
    smk37_noise_request q = {99, 9, 9, 9};

    // Requests for the wheels.
    CHECK_EQ(smk37_noise_parse_request(0x30037D4Eu, 0x1E000000u, &q), 1);
    CHECK_EQ(q.seconds, 30);
    CHECK_EQ(q.pads, 0);
    CHECK_EQ(q.first_pad, 0);
    CHECK_EQ(q.second_pad, 0);
    CHECK_EQ(smk37_noise_parse_request(0x30037D4Eu, 0x05000000u, &q), 1);
    CHECK_EQ(q.seconds, 5);
    CHECK_EQ(smk37_noise_parse_request(0x30027D4Eu, 0, &q), 1);
    CHECK_EQ(q.seconds, SMK37_NOISE_DEFAULT_SECONDS);
    CHECK_EQ(smk37_noise_parse_request(0x30037D4Eu, 0, &q), 1);
    CHECK_EQ(q.seconds, 0);
    CHECK_EQ(smk37_noise_parse_request(0x35037D4Eu, 0x0A000000u, &q), 1);   // any group
    CHECK_EQ(q.seconds, 10);
    CHECK_EQ(smk37_noise_parse_request(0x30037D52u, 0x1E000000u, &q), 0);   // the reset report's tag
    CHECK_EQ(smk37_noise_parse_request(0x30137D4Eu, 0x1E000000u, &q), 0);   // a start packet
    CHECK_EQ(smk37_noise_parse_request(0x30047D4Eu, 0x1E000000u, &q), 0);   // one pad is not a form
    CHECK_EQ(smk37_noise_parse_request(0x30067D4Eu, 0x14000800u, &q), 0);   // too long
    CHECK_EQ(smk37_noise_parse_request(0x40037D4Eu, 0x1E000000u, &q), 0);

    // Requests for two pads.
    CHECK_EQ(smk37_noise_parse_request(0x30057D4Eu, 0x14000800u, &q), 1);
    CHECK_EQ(q.seconds, 20);
    CHECK_EQ(q.pads, 1);
    CHECK_EQ(q.first_pad, 0);
    CHECK_EQ(q.second_pad, 8);
    CHECK_EQ(smk37_noise_parse_request(0x30057D4Eu, 0x0A0F0F00u, &q), 1);   // the same pad twice
    CHECK_EQ(q.first_pad, 15);
    CHECK_EQ(q.second_pad, 15);
    CHECK_EQ(smk37_noise_parse_request(0x30057D4Eu, 0x00000100u, &q), 1);   // 0 seconds stops a run here too
    CHECK_EQ(q.seconds, 0);
    q.seconds = 77;
    CHECK_EQ(smk37_noise_parse_request(0x30057D4Eu, 0x14100000u, &q), 0);   // there is no pad 16
    CHECK_EQ(smk37_noise_parse_request(0x30057D4Eu, 0x14001000u, &q), 0);
    CHECK_EQ(q.seconds, 77);   // a refused request leaves the struct alone

    // Three cycles make one Control Change per wheel: samples oldest first, then the 2-bit count.
    smk37_noise_packer p;
    uint32_t w[4];
    smk37_noise_packer_init(&p, 0);
    CHECK_EQ(smk37_noise_add(&p, 1023, 0, w), 0);
    CHECK_EQ(smk37_noise_add(&p, 0, 1023, w), 0);
    CHECK_EQ(smk37_noise_add(&p, 512, 1, w), 4);
    CHECK_EQ(w[0], 0x40BF7000u);   // channel 16, controller 112
    CHECK_EQ(w[1], 0xFFC00800u);
    CHECK_EQ(w[2], 0x40BF7100u);   // controller 113
    CHECK_EQ(w[3], 0x003FF004u);
    smk37_noise_add(&p, 1, 4, w);
    smk37_noise_add(&p, 2, 5, w);
    CHECK_EQ(smk37_noise_add(&p, 0xFFFF, 6, w), 4);   // masked to 10 bits
    CHECK_EQ(w[1], 0x00402FFDu);
    CHECK_EQ(w[3], 0x01005019u);
    for (int i = 0; i < 6; ++i) smk37_noise_add(&p, 0, 0, w);
    CHECK_EQ(w[1], 3u);
    for (int i = 0; i < 3; ++i) smk37_noise_add(&p, 0, 0, w);
    CHECK_EQ(w[1], 0u);   // the count wraps

    // The replies.
    const smk37_noise_request wheels = {30, 0, 0, 0};
    CHECK_EQ(smk37_noise_started(0, &wheels, w), 2);
    CHECK_EQ(w[0], 0x30047D4Eu);
    CHECK_EQ(w[1], 0x001E0000u);
    const smk37_noise_request pads = {20, 1, 0, 8};
    CHECK_EQ(smk37_noise_started(0, &pads, w), 2);
    CHECK_EQ(w[0], 0x30067D4Eu);   // 7D 4E 00 14 00 08: the pads follow the seconds
    CHECK_EQ(w[1], 0x00140008u);

    uint32_t report[SMK37_NOISE_REPORT_WORDS];
    const smk37_noise_summary s = {SMK37_NOISE_FINISHED, 24795, 0, 2, 30010};
    CHECK_EQ(smk37_noise_report(0, &s, report), 6);
    CHECK_EQ(report[0], 0x30167D4Eu);
    CHECK_EQ(report[1], 0x01010141u);
    CHECK_EQ(report[2], 0x30265B00u);
    CHECK_EQ(report[3], 0u);
    CHECK_EQ(report[4], 0x30340201u);
    CHECK_EQ(report[5], 0x6A3A0000u);
    const smk37_noise_summary big = {SMK37_NOISE_STOPPED, 0x300000u, 0, 0, 0};
    smk37_noise_report(0, &big, report);
    CHECK_EQ(report[1], 0x01020000u | 0x7F7Fu);   // 7D 4E 01 02 7F 7F: clamped to 21 bits
}

// ---------------------------------------------------------------------------------------------------
// The pads' lights.

#define PAD_HIT(id, velocity) SMK37_EVENT(SMK37_EV_PAD, id, velocity)
#define PAD_PRESSURE(id, value) SMK37_EVENT(SMK37_EV_PRESSURE, id, value)

static void test_pad_light_input(void)
{
    // A hit: count 1, down, the velocity.
    uint32_t in = smk37_light_input(0, PAD_HIT(3, 700));
    CHECK_EQ(in, 0x011002BCu);
    CHECK_EQ(SMK37_LIGHT_HITS(in), 1);
    CHECK_EQ(SMK37_LIGHT_DOWN(in), 1);
    CHECK_EQ(SMK37_LIGHT_VELOCITY(in), 700);
    CHECK_EQ(SMK37_LIGHT_PRESSURE(in), 0);

    // Pressure while it's down, clamped to 10 bits.
    in = smk37_light_input(in, PAD_PRESSURE(3, 500));
    CHECK_EQ(SMK37_LIGHT_PRESSURE(in), 500);
    CHECK_EQ(SMK37_LIGHT_VELOCITY(in), 700);
    in = smk37_light_input(in, PAD_PRESSURE(3, 2000));
    CHECK_EQ(SMK37_LIGHT_PRESSURE(in), 1023);

    // A second hit while it's down plays no note, so it lights nothing either.
    CHECK_EQ(smk37_light_input(in, PAD_HIT(3, 900)), in);

    // A release keeps the count and the velocity, and clears the pressure.
    in = smk37_light_input(in, PAD_HIT(3, 0));
    CHECK_EQ(in, 0x010002BCu);
    CHECK_EQ(smk37_light_input(in, PAD_PRESSURE(3, 300)), in);   // no pressure while it's up
    CHECK_EQ(smk37_light_input(in, SMK37_EVENT(SMK37_EV_KEY, 3, 600)), in);
    CHECK_EQ(smk37_light_input(in, SMK37_EVENT(SMK37_EV_FADER, 3, 600)), in);

    // The count wraps, and a velocity too big is clamped.
    CHECK_EQ(smk37_light_input(0xFF0003FFu, PAD_HIT(0, 1)), 0x00100001u);
    CHECK_EQ(smk37_light_input(0, PAD_HIT(0, 0xFFFF)), 0x011003FFu);
    CHECK_EQ(smk37_light_input_release(0x0117D2BCu), 0x010002BCu);
}

static uint32_t light_total(const smk37_lights *l)
{
    uint32_t total = 0;
    for (int i = 0; i < SMK37_LIGHT_PADS; i++)
    {
        total += ((l->rgb[i] >> 16) & 0xFFu) + ((l->rgb[i] >> 8) & 0xFFu) + (l->rgb[i] & 0xFFu);
    }
    return total;
}

// Steps the lights 10 ms at a time for ms. Returns the last step's busy flag.
static int light_steps(smk37_lights *l, const uint32_t in[SMK37_LIGHT_PADS], unsigned ms)
{
    int busy = 0;
    for (unsigned t = 0; t < ms; t += 10)
    {
        smk37_lights_step(l, in, 10000, &busy);
    }
    return busy;
}

static void test_pad_lights(void)
{
    smk37_lights l;
    uint32_t in[SMK37_LIGHT_PADS] = {0};
    int busy = 7;

    // Nothing happens: nothing changes, nothing to do.
    smk37_lights_init(&l);
    CHECK_EQ(smk37_lights_step(&l, in, 10000, &busy), 0);
    CHECK_EQ(busy, 0);

    // The hardest hit flashes red at full brightness, the softest blue at 40%, and one in the middle green.
    in[0] = smk37_light_input(in[0], PAD_HIT(0, 1023));
    in[1] = smk37_light_input(in[1], PAD_HIT(1, 1));
    in[2] = smk37_light_input(in[2], PAD_HIT(2, 512));
    CHECK_EQ(smk37_lights_step(&l, in, 10000, &busy), 1);
    CHECK_EQ(busy, 1);
    CHECK_EQ(l.rgb[0], 0x800000u);
    CHECK_EQ(l.rgb[1], 0x000033u);
    CHECK_EQ(l.rgb[2], 0x005A00u);
    CHECK_EQ(l.rgb[3], 0u);

    // Held with no pressure, each settles to a quarter of full brightness in its color.
    CHECK_EQ(light_steps(&l, in, 1000), 1);   // still busy: they're down, and the pressure may change
    CHECK_EQ(l.rgb[0], 0x200000u);
    CHECK_EQ(l.rgb[1], 0x000020u);
    CHECK_EQ(l.rgb[2], 0x002000u);
    CHECK_EQ(smk37_lights_step(&l, in, 10000, &busy), 0);

    // A firm squeeze brings the light to full brightness, and halfway is in between.
    in[0] = smk37_light_input(in[0], PAD_PRESSURE(0, 768));
    in[1] = smk37_light_input(in[1], PAD_PRESSURE(1, 384));
    light_steps(&l, in, 1000);
    CHECK_EQ(l.rgb[0], 0x800000u);
    CHECK_EQ(l.rgb[1], 0x000050u);   // 25% + 75% / 2 of 128
    in[0] = smk37_light_input(in[0], PAD_PRESSURE(0, 1023));
    CHECK_EQ(smk37_lights_step(&l, in, 10000, &busy), 0);

    // Let go, a light fades out, never getting brighter, and is dark in about half a second.
    for (int pad = 0; pad < 3; pad++)
    {
        in[pad] = smk37_light_input(in[pad], PAD_HIT(pad, 0));
    }
    uint32_t last = l.rgb[0];
    unsigned dark_ms = 0;
    for (unsigned ms = 10; ms <= 2000 && !dark_ms; ms += 10)
    {
        smk37_lights_step(&l, in, 10000, &busy);
        CHECK(l.rgb[0] <= last && (l.rgb[0] & 0x00FFFFu) == 0);
        last = l.rgb[0];
        if (!last)
        {
            dark_ms = ms;
        }
        else
        {
            CHECK_EQ(busy, 1);
        }
    }
    CHECK(dark_ms > 400 && dark_ms <= 650);
    CHECK_EQ(busy, 0);   // the other two started dimmer, so they're dark already
    CHECK_EQ(light_total(&l), 0);

    // A tap that's over before the lights look still flashes, then fades.
    in[5] = smk37_light_input(in[5], PAD_HIT(5, 1023));
    in[5] = smk37_light_input(in[5], PAD_HIT(5, 0));
    CHECK_EQ(smk37_lights_step(&l, in, 10000, &busy), 1);
    CHECK_EQ(l.rgb[5], 0x800000u);
    CHECK_EQ(busy, 1);

    // A new hit during the fade starts over, in the new hit's color.
    light_steps(&l, in, 200);
    CHECK(l.rgb[5] != 0 && l.rgb[5] < 0x800000u);
    in[5] = smk37_light_input(in[5], PAD_HIT(5, 1));
    smk37_lights_step(&l, in, 10000, &busy);
    CHECK_EQ(l.rgb[5], 0x000033u);
    in[5] = smk37_light_input(in[5], PAD_HIT(5, 0));
    CHECK_EQ(light_steps(&l, in, 1000), 0);
    CHECK_EQ(l.rgb[5], 0u);

    // All 16 pads hit at once: the colors keep their hue, and the total stays within the power limit.
    for (int pad = 0; pad < SMK37_LIGHT_PADS; pad++)
    {
        in[pad] = smk37_light_input(in[pad], PAD_HIT(pad, 767));   // yellow
    }
    smk37_lights_step(&l, in, 10000, &busy);
    CHECK(light_total(&l) <= SMK37_LIGHT_POWER);
    CHECK(light_total(&l) >= SMK37_LIGHT_POWER - 32);
    for (int pad = 0; pad < SMK37_LIGHT_PADS; pad++)
    {
        CHECK(l.rgb[pad] != 0 && (l.rgb[pad] >> 16) == ((l.rgb[pad] >> 8) & 0xFFu) && (l.rgb[pad] & 0xFFu) == 0);
    }

    // A long gap between steps counts as a second, so it can't overflow.
    smk37_lights a;
    smk37_lights b;
    uint32_t one[SMK37_LIGHT_PADS] = {0};
    smk37_lights_init(&a);
    one[7] = smk37_light_input(0, PAD_HIT(7, 1023));
    smk37_lights_step(&a, one, 10000, &busy);
    memcpy(&b, &a, sizeof a);
    smk37_lights_step(&a, one, 1000000, &busy);
    smk37_lights_step(&b, one, 0xFFFFFFFFu, &busy);
    CHECK_EQ(memcmp(&a, &b, sizeof a), 0);
    CHECK(a.rgb[7] > 0x200000u && a.rgb[7] < 0x300000u);   // most of the way to the resting glow
}

static void test_pad_lights_frame(void)
{
    uint32_t rgb[SMK37_LIGHT_PADS] = {0};
    uint8_t frame[SMK37_LIGHT_FRAME_BYTES];

    // The chain holds each pad once.
    unsigned seen = 0;
    for (int pad = 0; pad < SMK37_LIGHT_PADS; pad++)
    {
        CHECK(smk37_light_chain[pad] < SMK37_LIGHT_PADS);
        seen |= 1u << smk37_light_chain[pad];
    }
    CHECK_EQ(seen, 0xFFFFu);

    rgb[0] = 0x123456u;
    rgb[15] = 0xFF0000u;
    memset(frame, 0xAA, sizeof frame);
    CHECK_EQ(smk37_lights_frame(rgb, frame), 240 + 16 * 24);
    for (unsigned i = 0; i < SMK37_LIGHT_LEAD_BYTES; i++)
    {
        CHECK_EQ(frame[i], 0);
    }

    // Pad 0 is first on the chain: green 0x34, red 0x12, blue 0x56, most significant bit first.
    static const uint8_t pad0[24] = {
        0xC0, 0xC0, 0xF0, 0xF0, 0xC0, 0xF0, 0xC0, 0xC0,
        0xC0, 0xC0, 0xC0, 0xF0, 0xC0, 0xC0, 0xF0, 0xC0,
        0xC0, 0xF0, 0xC0, 0xF0, 0xC0, 0xF0, 0xF0, 0xC0,
    };
    CHECK_EQ(memcmp(frame + SMK37_LIGHT_LEAD_BYTES, pad0, sizeof pad0), 0);

    // Pad 15 is ninth: red only.
    for (unsigned i = 0; i < 24; i++)
    {
        CHECK_EQ(frame[SMK37_LIGHT_LEAD_BYTES + 24 * 8 + i], i >= 8 && i < 16 ? 0xF0 : 0xC0);
    }

    // Every other LED is off, down to the last byte, which is pad 1's: all the 1 bits are pad 0's 9 and pad 15's 8.
    unsigned ones = 0;
    for (unsigned i = SMK37_LIGHT_LEAD_BYTES; i < sizeof frame; i++)
    {
        CHECK(frame[i] == 0xC0 || frame[i] == 0xF0);
        ones += frame[i] == 0xF0;
    }
    CHECK_EQ(ones, 9 + 8);
    CHECK_EQ(frame[sizeof frame - 1], 0xC0);
}

static uint32_t load_value(const uint8_t *p)
{
    return ((uint32_t)p[0] << 28) | ((uint32_t)p[1] << 21) | ((uint32_t)p[2] << 14) | ((uint32_t)p[3] << 7) | p[4];
}

static void test_load_report(void)
{
    // The request, on any group, and nothing else.
    CHECK_EQ(smk37_load_parse_request(0x30027D4Cu, 0), 1);
    CHECK_EQ(smk37_load_parse_request(0x35027D4Cu, 0), 1);
    CHECK_EQ(smk37_load_parse_request(0x30027D4Eu, 0), 0);   // the noise request
    CHECK_EQ(smk37_load_parse_request(0x30037D4Cu, 0x01000000u), 0);
    CHECK_EQ(smk37_load_parse_request(0x30127D4Cu, 0), 0);   // a start packet
    CHECK_EQ(smk37_load_parse_request(0x30027E4Cu, 0), 0);
    CHECK_EQ(smk37_load_parse_request(0x40027D4Cu, 0), 0);

    // The reply carries every value whole, five 7-bit groups each.
    uint32_t values[SMK37_LOAD_FIELDS];
    for (unsigned i = 0; i < SMK37_LOAD_FIELDS; i++)
    {
        values[i] = 0x9E3779B9u * (i + 1u);
    }
    values[SMK37_LOAD_WINDOW_MS] = 0x12345678u;
    values[SMK37_LOAD_SCAN_COUNT] = 0;
    values[SMK37_LOAD_LIGHT_BIT_NS] = 0xFFFFFFFFu;

    uint32_t w[SMK37_LOAD_REPORT_WORDS + 2];
    CHECK_EQ(SMK37_LOAD_REPORT_WORDS, 58);
    CHECK_EQ(smk37_load_report(2, values, w, SMK37_LOAD_REPORT_WORDS - 1), 0);
    CHECK_EQ(smk37_load_report(2, values, w, sizeof w / sizeof w[0]), SMK37_LOAD_REPORT_WORDS);
    CHECK_EQ(w[0], 0x32167D4Cu);   // group 3, a start packet: 7D 4C 01 01 11 51
    CHECK_EQ(w[1], 0x01011151u);

    uint8_t bytes[SMK37_LOAD_REPORT_BYTES + 8];
    mu_sysex7_reader r;
    mu_sysex7_reader_init(&r, bytes, sizeof bytes);
    int complete = 0;
    for (unsigned i = 0; i < SMK37_LOAD_REPORT_WORDS; i += 2)
    {
        complete = mu_sysex7_reader_add(&r, w[i], w[i + 1]);
        CHECK_EQ(complete, i + 2 == SMK37_LOAD_REPORT_WORDS);
    }
    CHECK_EQ(r.length, 173);
    for (unsigned i = 0; i < SMK37_LOAD_FIELDS; i++)
    {
        CHECK_EQ(load_value(bytes + 3 + 5 * i), values[i]);
    }
    CHECK_EQ(bytes[3 + 5 * SMK37_LOAD_LIGHT_BIT_NS], 0x0F);
}

// ---------------------------------------------------------------------------------------------------
// The MIDI-CI program browser, against a stand-in for Windows' General MIDI Synth. The stand-in answers the way that
// synth does: Discovery Reply in the version asked, Property Exchange replies chunked to 512-byte messages with the
// header on the first chunk only, and totalCount in every ProgramList reply.

#define FAKE_MUID       0x01234567u
#define FAKE_PROGRAMS   70u

typedef struct
{
    uint32_t muid;
    unsigned programs;
    unsigned status;                // reply status; 200 for a list
    int drop_packet;                // drop this packet of the next reply, or -1
    unsigned requests;
    char json[SMK37_CI_PAGE_BYTES];
} fake_synth;

static fake_synth g_synth;
static smk37_ci_browser g_browser;

// Turns SysEx7 packets back into one message. Returns its length, or 0 when the words don't make one.
static size_t ci_bytes(const uint32_t *words, size_t count, uint8_t *out, size_t capacity)
{
    mu_sysex7_reader r;
    mu_sysex7_reader_init(&r, out, capacity);
    for (size_t i = 0; i + 1 < count; i += 2)
    {
        if (mu_sysex7_reader_add(&r, words[i], words[i + 1]) && i + 2 == count)
        {
            return r.length;
        }
    }
    return 0;
}

static uint32_t ci_read28(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 7) | ((uint32_t)p[2] << 14) | ((uint32_t)p[3] << 21);
}

static void ci_write28(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)((v >> (7 * i)) & 0x7F);
}

static size_t ci_header(uint8_t *m, uint8_t sub_id, uint32_t source, uint32_t destination)
{
    m[0] = 0x7E;
    m[1] = 0x7F;
    m[2] = 0x0D;
    m[3] = sub_id;
    m[4] = 0x02;
    ci_write28(m + 5, source);
    ci_write28(m + 9, destination);
    return 13;
}

// Feeds a whole message to the browser, one packet at a time, skipping the packet numbered drop. Returns the words
// the browser wrote in answer to the last packet.
static size_t ci_feed(const uint8_t *m, size_t length, int drop, uint32_t now, uint32_t *out)
{
    uint32_t words[2 * 100];
    const size_t count = mu_sysex7_packets(0, m, length, words, sizeof words / sizeof words[0]);
    size_t written = 0;
    for (size_t i = 0; i < count; i += 2)
    {
        if ((int)(i / 2) == drop) continue;
        written = smk37_ci_receive(&g_browser, words[i], words[i + 1], now, out, SMK37_CI_OUT_WORDS);
    }
    return written;
}

static size_t fake_discovery_reply(uint32_t to, uint8_t categories, uint32_t now, uint32_t *out)
{
    uint8_t m[32];
    size_t n = ci_header(m, 0x71, g_synth.muid, to);
    const uint8_t rest[] = {0x00, 0x00, 0x41, 11, 0, 1, 0, 1, 0, 0, 0, categories, 0x00, 0x08, 0, 0, 0, 0};
    memcpy(m + n, rest, sizeof rest);
    n += sizeof rest;
    return ci_feed(m, n, -1, now, out);
}

// The synth's answer to a Get request in request (the browser's words), as the browser sees it. Returns the words the
// browser wrote after the last chunk.
static size_t fake_get_reply(const uint32_t *request, size_t request_words, uint32_t now, uint32_t *out)
{
    uint8_t in[256];
    const size_t in_length = ci_bytes(request, request_words, in, sizeof in);
    CHECK(in_length > 22);
    CHECK_EQ(in[3], 0x34);
    CHECK_EQ(ci_read28(in + 9), g_synth.muid);
    g_synth.requests++;

    const uint8_t request_id = in[13];
    const size_t header_bytes = (size_t)in[14] | ((size_t)in[15] << 7);
    char header[128];
    CHECK(header_bytes < sizeof header && 16 + header_bytes <= in_length);
    if (header_bytes >= sizeof header || 16 + header_bytes > in_length)
    {
        return 0;
    }
    memcpy(header, in + 16, header_bytes);
    header[header_bytes] = 0;
    const char *at = strstr(header, "\"offset\":");
    const unsigned offset = at ? (unsigned)atoi(at + 9) : 0;
    at = strstr(header, "\"limit\":");
    const unsigned limit = at ? (unsigned)atoi(at + 8) : 1000;

    char reply_header[96];
    size_t json_length = 0;
    if (g_synth.status == 200)
    {
        snprintf(reply_header, sizeof reply_header, "{\"status\":200,\"cacheTime\":3600,\"totalCount\":%u}",
                 g_synth.programs);
        json_length = (size_t)snprintf(g_synth.json, sizeof g_synth.json, "[");
        for (unsigned i = offset; i < g_synth.programs && i < offset + limit; i++)
        {
            json_length += (size_t)snprintf(g_synth.json + json_length, sizeof g_synth.json - json_length,
                "%s{\"title\":\"%s %u\",\"bankPC\":[%u,0,%u],\"category\":[\"Piano\"],\"tags\":[\"GM\"]}",
                i > offset ? "," : "", i == 0 ? "Piano" : "Sound", i + 1, i / 128 * 8, i % 128);
            if (json_length >= sizeof g_synth.json)
            {
                break;
            }
        }
        if (json_length < sizeof g_synth.json)
        {
            json_length += (size_t)snprintf(g_synth.json + json_length, sizeof g_synth.json - json_length, "]");
        }
        // A page the browser asks for always fits, so a cut-off one is a test mistake. Don't send past the buffer.
        CHECK(json_length < sizeof g_synth.json);
        if (json_length >= sizeof g_synth.json)
        {
            json_length = sizeof g_synth.json - 1;
        }
    }
    else
    {
        snprintf(reply_header, sizeof reply_header, "{\"status\":%u}", g_synth.status);
    }

    // Chunked as the synth does: data in each 512-byte message after 22 bytes of fields, the header, and F0 and F7.
    const size_t header_length = strlen(reply_header);
    const size_t first = 512 - 22 - header_length - 2, later = 512 - 22 - 2;
    const size_t chunks = json_length <= first ? 1 : 1 + (json_length - first + later - 1) / later;
    size_t written = 0, sent = 0;
    for (size_t chunk = 1; chunk <= chunks; chunk++)
    {
        uint8_t m[512];
        const size_t h = chunk == 1 ? header_length : 0;
        const size_t budget = chunk == 1 ? first : later;
        const size_t data = json_length - sent < budget ? json_length - sent : budget;
        size_t n = ci_header(m, 0x35, g_synth.muid, ci_read28(in + 5));
        m[n++] = request_id;
        m[n++] = (uint8_t)(h & 0x7F);
        m[n++] = (uint8_t)(h >> 7);
        memcpy(m + n, reply_header, h);
        n += h;
        const uint8_t fields[] = {(uint8_t)(chunks & 0x7F), (uint8_t)(chunks >> 7), (uint8_t)(chunk & 0x7F),
                                  (uint8_t)(chunk >> 7), (uint8_t)(data & 0x7F), (uint8_t)(data >> 7)};
        memcpy(m + n, fields, sizeof fields);
        n += sizeof fields;
        memcpy(m + n, g_synth.json + sent, data);
        n += data;
        sent += data;
        CHECK(n + 2 <= 512);
        written = ci_feed(m, n, chunk == 1 ? g_synth.drop_packet : -1, now, out);
        if (chunk == 1) g_synth.drop_packet = -1;
    }
    return written;
}

static void fake_synth_init(unsigned programs)
{
    memset(&g_synth, 0, sizeof g_synth);
    g_synth.muid = FAKE_MUID;
    g_synth.programs = programs;
    g_synth.status = 200;
    g_synth.drop_packet = -1;
}

static void ci_init(uint8_t protocol)
{
    const smk37_ci_identity id = {{0x7D, 0, 0}, 1, 1, {0, 0, 0, 1}, 0};
    smk37_ci_init(&g_browser, 0, 0, protocol, &id, 12345u);
}

// Presses forward, answers Discovery, and serves every page. Returns the time the list was ready.
static uint32_t ci_load(uint32_t now)
{
    uint32_t out[SMK37_CI_OUT_WORDS];
    size_t count = smk37_ci_button(&g_browser, 1, 1, now, out, SMK37_CI_OUT_WORDS);
    smk37_ci_button(&g_browser, 1, 0, now, out, SMK37_CI_OUT_WORDS);
    CHECK(count > 0);
    count = fake_discovery_reply(g_browser.muid, 0x1C, now, out);
    while (count && g_browser.state == SMK37_CI_LOADING)
    {
        count = fake_get_reply(out, count, now, out);
    }
    return now;
}

static void test_ci_browser_load(void)
{
    uint32_t out[SMK37_CI_OUT_WORDS];
    uint8_t m[256];
    char status[SMK37_CI_STATUS_BYTES], title[SMK37_CI_TITLE_BYTES];

    ci_init(MU_PROTOCOL_MIDI2);
    CHECK(g_browser.muid != 0 && g_browser.muid < 0x0FFFFF00u);
    smk37_ci_describe(&g_browser, status, title);
    CHECK_EQ(status[0], 0);   // nothing to show until a button is pressed

    // The first press sends Discovery: MIDI-CI 1.2, to everyone, with Property Exchange and 512 bytes.
    size_t count = smk37_ci_button(&g_browser, 1, 1, 0, out, SMK37_CI_OUT_WORDS);
    CHECK_EQ(ci_bytes(out, count, m, sizeof m), 30);
    const uint8_t discovery[] = {0x7E, 0x7F, 0x0D, 0x70, 0x02};
    CHECK(memcmp(m, discovery, sizeof discovery) == 0);
    CHECK_EQ(ci_read28(m + 5), g_browser.muid);
    CHECK_EQ(ci_read28(m + 9), 0x0FFFFFFFu);
    const uint8_t identity[] = {0x7D, 0, 0, 1, 0, 1, 0, 0, 0, 0, 1, 0x08, 0x00, 0x04, 0, 0, 0};
    CHECK(memcmp(m + 13, identity, sizeof identity) == 0);
    smk37_ci_describe(&g_browser, status, title);
    CHECK(strcmp(status, "Finding a synth") == 0);
    CHECK_EQ(smk37_ci_button(&g_browser, 1, 1, 5, out, SMK37_CI_OUT_WORDS), 0);   // already looking

    // A device without Property Exchange is passed over; the synth gets a Get for the first page.
    CHECK_EQ(fake_discovery_reply(g_browser.muid, 0x04, 10, out), 0);
    fake_synth_init(FAKE_PROGRAMS);
    count = fake_discovery_reply(g_browser.muid, 0x1C, 10, out);
    const size_t length = ci_bytes(out, count, m, sizeof m);
    CHECK_EQ(m[3], 0x34);
    CHECK_EQ(ci_read28(m + 9), FAKE_MUID);
    const char expected[] = "{\"resource\":\"ProgramList\",\"resId\":\"melodic\",\"offset\":0,\"limit\":32}";
    CHECK_EQ(m[14] | (m[15] << 7), sizeof expected - 1);
    CHECK(memcmp(m + 16, expected, sizeof expected - 1) == 0);
    CHECK_EQ(length, 16 + sizeof expected - 1 + 6);
    CHECK_EQ(m[length - 6], 1);   // one chunk, chunk one, no body
    CHECK_EQ(m[length - 4], 1);
    CHECK_EQ(m[length - 2], 0);

    // Three pages of 32, 32 and 6. Each of the first two is more than one chunk.
    count = fake_get_reply(out, count, 20, out);
    CHECK_EQ(g_browser.count, 32);
    smk37_ci_describe(&g_browser, status, title);
    CHECK(strcmp(status, "Loading 32 of 70") == 0);
    count = fake_get_reply(out, count, 20, out);
    count = fake_get_reply(out, count, 20, out);
    CHECK_EQ(count, 0);
    CHECK_EQ(g_synth.requests, 3);
    CHECK_EQ(g_browser.state, SMK37_CI_READY);
    CHECK_EQ(g_browser.count, FAKE_PROGRAMS);
    smk37_ci_describe(&g_browser, status, title);
    CHECK(strcmp(status, "1 of 70") == 0);
    CHECK(strcmp(title, "Piano 1") == 0);
    CHECK_EQ(g_browser.programs[69].program, 69);

    // The first program is chosen at once.
    CHECK_EQ(smk37_ci_tick(&g_browser, 20, out, SMK37_CI_OUT_WORDS), 2);
    CHECK_EQ(out[0], 0x40C00001u);
    CHECK_EQ(out[1], 0x00000000u);
    CHECK_EQ(smk37_ci_tick(&g_browser, 30, out, SMK37_CI_OUT_WORDS), 0);
}

static void test_ci_browser_stepping(void)
{
    uint32_t out[SMK37_CI_OUT_WORDS];
    char status[SMK37_CI_STATUS_BYTES], title[SMK37_CI_TITLE_BYTES];

    ci_init(MU_PROTOCOL_MIDI2);
    fake_synth_init(FAKE_PROGRAMS);
    uint32_t now = ci_load(1000);
    smk37_ci_tick(&g_browser, now, out, SMK37_CI_OUT_WORDS);

    // A step changes the display at once, and the Program Change waits for a pause.
    CHECK_EQ(smk37_ci_button(&g_browser, 1, 1, now, out, SMK37_CI_OUT_WORDS), 0);
    CHECK_EQ(smk37_ci_button(&g_browser, 1, 0, now + 50, out, SMK37_CI_OUT_WORDS), 0);
    smk37_ci_describe(&g_browser, status, title);
    CHECK(strcmp(status, "2 of 70") == 0);
    CHECK(strcmp(title, "Sound 2") == 0);
    CHECK_EQ(smk37_ci_tick(&g_browser, now + SMK37_CI_CHANGE_MS - 1, out, SMK37_CI_OUT_WORDS), 0);
    CHECK_EQ(smk37_ci_tick(&g_browser, now + SMK37_CI_CHANGE_MS, out, SMK37_CI_OUT_WORDS), 2);
    CHECK_EQ(out[1], 0x01000000u);

    // Back twice wraps to the last program; only the last step's program is sent.
    now += 1000;
    smk37_ci_button(&g_browser, -1, 1, now, out, SMK37_CI_OUT_WORDS);
    smk37_ci_button(&g_browser, -1, 0, now, out, SMK37_CI_OUT_WORDS);
    smk37_ci_button(&g_browser, -1, 1, now + 100, out, SMK37_CI_OUT_WORDS);
    smk37_ci_button(&g_browser, -1, 0, now + 100, out, SMK37_CI_OUT_WORDS);
    CHECK_EQ(g_browser.position, FAKE_PROGRAMS - 1);
    CHECK_EQ(smk37_ci_tick(&g_browser, now + SMK37_CI_CHANGE_MS, out, SMK37_CI_OUT_WORDS), 0);
    CHECK_EQ(smk37_ci_tick(&g_browser, now + 100 + SMK37_CI_CHANGE_MS, out, SMK37_CI_OUT_WORDS), 2);
    CHECK_EQ(out[1], 0x45000000u);   // program 70 is 69, 0x45

    // Holding a button keeps stepping, then stops when it's let go.
    now += 1000;
    smk37_ci_button(&g_browser, 1, 1, now, out, SMK37_CI_OUT_WORDS);
    CHECK_EQ(g_browser.position, 0);
    smk37_ci_tick(&g_browser, now + SMK37_CI_REPEAT_MS - 1, out, SMK37_CI_OUT_WORDS);
    CHECK_EQ(g_browser.position, 0);
    smk37_ci_tick(&g_browser, now + SMK37_CI_REPEAT_MS, out, SMK37_CI_OUT_WORDS);
    CHECK_EQ(g_browser.position, 1);
    smk37_ci_tick(&g_browser, now + SMK37_CI_REPEAT_MS + SMK37_CI_REPEAT_EVERY_MS, out, SMK37_CI_OUT_WORDS);
    CHECK_EQ(g_browser.position, 2);
    smk37_ci_button(&g_browser, -1, 0, now + 600, out, SMK37_CI_OUT_WORDS);   // the other button's release
    smk37_ci_button(&g_browser, 1, 0, now + 600, out, SMK37_CI_OUT_WORDS);
    smk37_ci_tick(&g_browser, now + 2000, out, SMK37_CI_OUT_WORDS);
    CHECK_EQ(g_browser.position, 2);

    // In the MIDI 1.0 Protocol, the bank goes as Bank Select MSB and LSB before the Program Change.
    ci_init(MU_PROTOCOL_MIDI1);
    fake_synth_init(140);
    now = ci_load(5000);
    smk37_ci_tick(&g_browser, now, out, SMK37_CI_OUT_WORDS);
    smk37_ci_button(&g_browser, -1, 1, now, out, SMK37_CI_OUT_WORDS);
    smk37_ci_button(&g_browser, -1, 0, now, out, SMK37_CI_OUT_WORDS);
    CHECK_EQ(g_browser.position, 139);
    CHECK_EQ(smk37_ci_tick(&g_browser, now + SMK37_CI_CHANGE_MS, out, SMK37_CI_OUT_WORDS), 3);
    CHECK_EQ(out[0], 0x20B00008u);   // program 140 is in the stand-in's bank 8
    CHECK_EQ(out[1], 0x20B02000u);
    CHECK_EQ(out[2], 0x20C00B00u);   // 139 - 128 = 11
}

static void test_ci_browser_failures(void)
{
    uint32_t out[SMK37_CI_OUT_WORDS];
    char status[SMK37_CI_STATUS_BYTES], title[SMK37_CI_TITLE_BYTES];

    // Nobody answers Discovery.
    ci_init(MU_PROTOCOL_MIDI2);
    smk37_ci_button(&g_browser, 1, 1, 0, out, SMK37_CI_OUT_WORDS);
    smk37_ci_tick(&g_browser, SMK37_CI_DISCOVERY_MS - 1, out, SMK37_CI_OUT_WORDS);
    CHECK_EQ(g_browser.state, SMK37_CI_DISCOVERING);
    smk37_ci_tick(&g_browser, SMK37_CI_DISCOVERY_MS, out, SMK37_CI_OUT_WORDS);
    CHECK_EQ(g_browser.state, SMK37_CI_NO_DEVICE);
    smk37_ci_describe(&g_browser, status, title);
    CHECK(strcmp(status, "No synth answered") == 0);
    CHECK(strcmp(title, "Press < or > to try again") == 0);
    CHECK(smk37_ci_button(&g_browser, -1, 1, 3000, out, SMK37_CI_OUT_WORDS) > 0);   // tries again
    CHECK_EQ(g_browser.state, SMK37_CI_DISCOVERING);

    // A packet lost from the middle of a chunk: the lengths don't add up, the rest of the reply goes by, and the page
    // is asked for again once it's quiet.
    ci_init(MU_PROTOCOL_MIDI2);
    fake_synth_init(FAKE_PROGRAMS);
    smk37_ci_button(&g_browser, 1, 1, 0, out, SMK37_CI_OUT_WORDS);
    size_t count = fake_discovery_reply(g_browser.muid, 0x1C, 0, out);
    g_synth.drop_packet = 20;
    CHECK_EQ(fake_get_reply(out, count, 0, out), 0);
    CHECK_EQ(g_browser.bad_replies, 1);
    CHECK_EQ(g_browser.count, 0);
    CHECK_EQ(smk37_ci_tick(&g_browser, 199, out, SMK37_CI_OUT_WORDS), 0);
    count = smk37_ci_tick(&g_browser, 200, out, SMK37_CI_OUT_WORDS);
    CHECK(count > 0);
    CHECK_EQ(g_browser.retries, 1);
    while (count && g_browser.state == SMK37_CI_LOADING)
    {
        count = fake_get_reply(out, count, 300, out);
    }
    CHECK_EQ(g_browser.state, SMK37_CI_READY);
    CHECK_EQ(g_browser.count, FAKE_PROGRAMS);

    // A reply that never comes is asked for three times in all, then the browser gives up.
    ci_init(MU_PROTOCOL_MIDI2);
    smk37_ci_button(&g_browser, 1, 1, 0, out, SMK37_CI_OUT_WORDS);
    fake_discovery_reply(g_browser.muid, 0x1C, 0, out);
    CHECK(smk37_ci_tick(&g_browser, SMK37_CI_REPLY_MS, out, SMK37_CI_OUT_WORDS) > 0);
    CHECK(smk37_ci_tick(&g_browser, 2 * SMK37_CI_REPLY_MS, out, SMK37_CI_OUT_WORDS) > 0);
    CHECK_EQ(smk37_ci_tick(&g_browser, 3 * SMK37_CI_REPLY_MS, out, SMK37_CI_OUT_WORDS), 0);
    CHECK_EQ(g_browser.state, SMK37_CI_FAILED);
    smk37_ci_describe(&g_browser, status, title);
    CHECK(strcmp(status, "Program list failed") == 0);

    // A device with no program list.
    ci_init(MU_PROTOCOL_MIDI2);
    fake_synth_init(FAKE_PROGRAMS);
    g_synth.status = 404;
    smk37_ci_button(&g_browser, 1, 1, 0, out, SMK37_CI_OUT_WORDS);
    count = fake_discovery_reply(g_browser.muid, 0x1C, 0, out);
    CHECK_EQ(fake_get_reply(out, count, 0, out), 0);
    CHECK_EQ(g_browser.state, SMK37_CI_FAILED);
    smk37_ci_describe(&g_browser, status, title);
    CHECK(strcmp(status, "No program list") == 0);

    // A NAK of the request.
    ci_init(MU_PROTOCOL_MIDI2);
    smk37_ci_button(&g_browser, 1, 1, 0, out, SMK37_CI_OUT_WORDS);
    fake_discovery_reply(g_browser.muid, 0x1C, 0, out);
    uint8_t m[32];
    size_t n = ci_header(m, 0x7F, FAKE_MUID, g_browser.muid);
    const uint8_t nak[] = {0x34, 0x01, 0, 0, 0, 0, 0, 0, 0, 0};
    memcpy(m + n, nak, sizeof nak);
    ci_feed(m, n + sizeof nak, -1, 10, out);
    CHECK_EQ(g_browser.state, SMK37_CI_FAILED);

    // A reset forgets everything, and the display shows nothing for the browser.
    smk37_ci_reset(&g_browser, MU_PROTOCOL_MIDI1);
    CHECK_EQ(g_browser.state, SMK37_CI_IDLE);
    smk37_ci_describe(&g_browser, status, title);
    CHECK_EQ(status[0], 0);
}

static void test_ci_browser_responder(void)
{
    uint32_t out[SMK37_CI_OUT_WORDS];
    uint8_t m[64], reply[64];

    ci_init(MU_PROTOCOL_MIDI2);

    // Someone else's Discovery gets a 1.2 reply that offers nothing, on the output path asked, from block 0.
    size_t n = ci_header(m, 0x70, 0x00555555u, 0x0FFFFFFFu);
    const uint8_t rest[] = {0, 0, 0x41, 1, 0, 2, 0, 1, 0, 0, 0, 0x08, 0, 4, 0, 0, 5};
    memcpy(m + n, rest, sizeof rest);
    size_t count = ci_feed(m, n + sizeof rest, -1, 0, out);
    CHECK_EQ(ci_bytes(out, count, reply, sizeof reply), 31);
    CHECK_EQ(reply[3], 0x71);
    CHECK_EQ(reply[4], 0x02);
    CHECK_EQ(ci_read28(reply + 5), g_browser.muid);
    CHECK_EQ(ci_read28(reply + 9), 0x00555555u);
    CHECK_EQ(reply[13], 0x7D);
    CHECK_EQ(reply[24], 0);      // categories
    CHECK_EQ(reply[26], 0x04);   // 512 bytes
    CHECK_EQ(reply[29], 5);      // output path
    CHECK_EQ(reply[30], 0);      // function block

    // A MIDI-CI 1.1 Discovery gets the shorter 1.1 reply.
    m[4] = 0x01;
    count = ci_feed(m, n + sizeof rest - 1, -1, 0, out);
    CHECK_EQ(ci_bytes(out, count, reply, sizeof reply), 29);
    CHECK_EQ(reply[4], 0x01);

    // Our own Discovery coming back is not answered.
    n = ci_header(m, 0x70, g_browser.muid, 0x0FFFFFFFu);
    memcpy(m + n, rest, sizeof rest);
    CHECK_EQ(ci_feed(m, n + sizeof rest, -1, 0, out), 0);

    // An inquiry to us is refused with a NAK that says what it refuses; one to another device is left alone.
    n = ci_header(m, 0x30, 0x00555555u, g_browser.muid);
    m[n++] = 1;
    m[n++] = 0x02;
    m[n++] = 0x00;
    count = ci_feed(m, n, -1, 0, out);
    CHECK_EQ(ci_bytes(out, count, reply, sizeof reply), 23);
    CHECK_EQ(reply[3], 0x7F);
    CHECK_EQ(ci_read28(reply + 9), 0x00555555u);
    CHECK_EQ(reply[13], 0x30);
    CHECK_EQ(reply[14], 0x01);
    n = ci_header(m, 0x30, 0x00555555u, 0x00666666u);
    CHECK_EQ(ci_feed(m, n + 3, -1, 0, out), 0);

    // Replies and reports to us get nothing back.
    n = ci_header(m, 0x31, 0x00555555u, g_browser.muid);
    CHECK_EQ(ci_feed(m, n + 3, -1, 0, out), 0);

    // MIDI-CI on another group isn't ours.
    n = ci_header(m, 0x70, 0x00555555u, 0x0FFFFFFFu);
    memcpy(m + n, rest, sizeof rest);
    uint32_t words[16];
    count = mu_sysex7_packets(1, m, n + sizeof rest, words, 16);
    size_t written = 0;
    for (size_t i = 0; i < count; i += 2)
    {
        written += smk37_ci_receive(&g_browser, words[i], words[i + 1], 0, out, SMK37_CI_OUT_WORDS);
    }
    CHECK_EQ(written, 0);

    // Another device saying it has our MUID makes us draw a new one.
    const uint32_t old = g_browser.muid;
    n = ci_header(m, 0x7E, 0x00555555u, 0x0FFFFFFFu);
    ci_write28(m + n, old);
    ci_feed(m, n + 4, -1, 0, out);
    CHECK(g_browser.muid != old);
    CHECK(g_browser.muid != 0 && g_browser.muid < 0x0FFFFF00u);
}

static void test_ci_browser_titles(void)
{
    uint32_t out[SMK37_CI_OUT_WORDS];
    uint8_t m[400];
    char status[SMK37_CI_STATUS_BYTES], title[SMK37_CI_TITLE_BYTES];
    char line1[21], line2[21];

    // Escapes, characters the display doesn't have, entries without a bank, a title too long to keep, and numbers
    // written with a fraction or an exponent: zeros are fine, anything else can't be trusted as a program number.
    ci_init(MU_PROTOCOL_MIDI2);
    fake_synth_init(0);
    smk37_ci_button(&g_browser, 1, 1, 0, out, SMK37_CI_OUT_WORDS);
    fake_discovery_reply(g_browser.muid, 0x1C, 0, out);
    const char header[] = "{\"status\":200}";
    const char body[] =
        "[ {\"title\":\"Caf\\u00e9 \\\"Jazz\\\"\", \"bankPC\":[1,2,3]},\n"
        "  {\"title\":\"No bank\", \"extra\":{\"a\":[1,{\"b\":\"]\"}]}},\n"
        "  {\"bankPC\":[0,0,5], \"title\":\"A title that is much longer than forty characters\"},\n"
        "  {\"bankPC\":[0,0,6]},\n"
        "  {\"title\":\"Exponent\", \"bankPC\":[0,0,1e2]},\n"
        "  {\"title\":\"Zeros\", \"bankPC\":[0.0,0,8.00]} ]";
    size_t n = ci_header(m, 0x35, FAKE_MUID, g_browser.muid);
    m[n++] = g_browser.request_id;
    m[n++] = (uint8_t)(sizeof header - 1);
    m[n++] = 0;
    memcpy(m + n, header, sizeof header - 1);
    n += sizeof header - 1;
    const uint8_t fields[] = {1, 0, 1, 0, (uint8_t)((sizeof body - 1) & 0x7F), (uint8_t)((sizeof body - 1) >> 7)};
    memcpy(m + n, fields, sizeof fields);
    n += sizeof fields;
    memcpy(m + n, body, sizeof body - 1);
    n += sizeof body - 1;
    ci_feed(m, n, -1, 0, out);

    // No totalCount and fewer entries than asked for: that was the whole list.
    CHECK_EQ(g_browser.state, SMK37_CI_READY);
    CHECK_EQ(g_browser.count, 4);
    smk37_ci_describe(&g_browser, status, title);
    CHECK(strcmp(status, "1 of 4") == 0);
    CHECK(strcmp(title, "Caf? \"Jazz\"") == 0);
    CHECK_EQ(g_browser.programs[0].bank_msb, 1);
    CHECK_EQ(g_browser.programs[0].bank_lsb, 2);
    CHECK_EQ(g_browser.programs[0].program, 3);
    CHECK(strcmp(g_browser.programs[1].title, "A title that is much longer than forty c") == 0);
    CHECK(strcmp(g_browser.programs[3].title, "Zeros") == 0);
    CHECK_EQ(g_browser.programs[3].program, 8);
    smk37_ci_button(&g_browser, 1, 1, 0, out, SMK37_CI_OUT_WORDS);
    smk37_ci_button(&g_browser, 1, 1, 0, out, SMK37_CI_OUT_WORDS);
    smk37_ci_describe(&g_browser, status, title);
    CHECK(strcmp(title, "Program 7") == 0);   // no title: its program number

    // Wrapping for the display's two lines of 20.
    smk37_ci_wrap("Acoustic Grand Piano", 20, line1, line2);
    CHECK(strcmp(line1, "Acoustic Grand Piano") == 0);
    CHECK_EQ(line2[0], 0);
    smk37_ci_wrap("Electric Grand Piano Deluxe", 20, line1, line2);
    CHECK(strcmp(line1, "Electric Grand Piano") == 0);
    CHECK(strcmp(line2, "Deluxe") == 0);
    smk37_ci_wrap("Press < or > to try again", 20, line1, line2);
    CHECK(strcmp(line1, "Press < or > to try") == 0);
    CHECK(strcmp(line2, "again") == 0);
    smk37_ci_wrap("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789abcdefgh", 20, line1, line2);
    CHECK(strcmp(line1, "ABCDEFGHIJKLMNOPQRST") == 0);
    CHECK(strcmp(line2, "UVWXYZ0123456789abcd") == 0);
}

int main(void)
{
    test_scaling();
    test_message_builders();
    test_usb_packing();
    test_usb_descriptors();
    test_endpoint_discovery();
    test_stream_configuration();
    test_function_blocks();
    test_name_limits();
    test_keyboard_map();
    test_ump_queue();
    test_note_guard();
    test_usb_midi1_events();
    test_smk37_key_velocity();
    test_smk37_key_reverse_contacts();
    test_smk37_encoders();
    test_smk37_buttons();
    test_smk37_pads();
    test_smk37_faders_wheels_pedal();
    test_smk37_calibration();
    test_smk37_map_notes();
    test_smk37_map_controllers();
    test_smk37_map_wheels();
    test_smk37_wheel_calibration_from_stock();
    test_smk37_map_calibrated_wheels();
    test_smk37_map_pedal();
    test_diag_report();
    test_smk37_map_release_all();
    test_smk37_map_octave_buttons();
    test_smk37_map_browse_buttons();
    test_smk37_map_set_protocol();
    test_ble_ump();
    test_ble_midi1();
    test_ble_gatt_profile();
    test_ump_queue_pop_one();
    test_ble_peripheral_subscriptions();
    test_ble_peripheral_ump_stream();
    test_ble_peripheral_notifications();
    test_jr_words_and_time();
    test_jr_clock_schedule();
    test_jr_clock_schedule_after_long_stall();
    test_ble_ump_timed();
    test_ble_peripheral_jr();
    test_sysex7();
    test_wheel_noise();
    test_pad_light_input();
    test_pad_lights();
    test_pad_lights_frame();
    test_load_report();
    test_ci_browser_load();
    test_ci_browser_stepping();
    test_ci_browser_failures();
    test_ci_browser_responder();
    test_ci_browser_titles();

    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
