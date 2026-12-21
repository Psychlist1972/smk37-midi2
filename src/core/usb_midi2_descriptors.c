// SPDX-License-Identifier: MIT
#include "usb_midi2_descriptors.h"

#include <string.h>

#define USB_DT_INTERFACE 0x04
#define USB_DT_ENDPOINT 0x05
#define USB_DT_CONFIGURATION 0x02
#define USB_DT_CS_INTERFACE 0x24
#define USB_DT_CS_ENDPOINT 0x25
#define USB_DT_CS_GR_TRM_BLOCK 0x26

#define MS_SUBTYPE_HEADER 0x01
#define MS_SUBTYPE_MIDI_IN_JACK 0x02
#define MS_SUBTYPE_MIDI_OUT_JACK 0x03
#define MS_GENERAL 0x01
#define MS_GENERAL_2_0 0x02
#define GR_TRM_BLOCK_HEADER 0x01
#define GR_TRM_BLOCK 0x02

#define JACK_EMBEDDED 0x01
#define JACK_EXTERNAL 0x02

#define GTB_HEADER_SIZE 5
#define GTB_SIZE 13

typedef struct
{
    uint8_t *data;
    size_t capacity;
    size_t length;
    int overflow;
} writer;

static void put8(writer *w, uint8_t value)
{
    if (w->length < w->capacity)
    {
        w->data[w->length] = value;
    }
    else
    {
        w->overflow = 1;
    }
    w->length++;
}

static void put16(writer *w, uint16_t value)
{
    put8(w, (uint8_t)(value & 0xFF));
    put8(w, (uint8_t)(value >> 8));
}

// Whether a block uses an endpoint: the OUT endpoint carries what blocks receive, and the IN endpoint what they send.
static int block_uses_endpoint(const mu_group_terminal_block *b, uint8_t address)
{
    return (address & 0x80) ? b->type != MU_GTB_INPUT_ONLY : b->type != MU_GTB_OUTPUT_ONLY;
}

static uint8_t blocks_on_endpoint(const mu_usb_midi2_params *p, uint8_t address)
{
    uint8_t count = 0;

    for (uint8_t i = 0; i < p->block_count; i++)
    {
        if (block_uses_endpoint(&p->blocks[i], address))
        {
            count++;
        }
    }

    return count;
}

static int params_valid(const mu_usb_midi2_params *p)
{
    if (p == NULL || p->block_count == 0 || p->block_count > MU_USB_MAX_GROUP_TERMINAL_BLOCKS)
    {
        return 0;
    }

    if (p->max_packet_size == 0 || p->max_packet_size > 1024 || (p->max_packet_size % 4) != 0)
    {
        return 0;
    }

    if ((p->out_endpoint & 0x80) != 0 || (p->in_endpoint & 0x80) == 0)
    {
        return 0;
    }

    if ((p->out_endpoint & 0x0F) == 0 || (p->in_endpoint & 0x0F) == 0)
    {
        return 0;
    }

    for (uint8_t i = 0; i < p->block_count; i++)
    {
        const mu_group_terminal_block *b = &p->blocks[i];

        if (b->id == 0 || b->type > MU_GTB_OUTPUT_ONLY || b->group_count == 0 || b->group_count > 16 ||
            b->first_group > 15 || (unsigned)b->first_group + b->group_count > 16)
        {
            return 0;
        }

        for (uint8_t j = 0; j < i; j++)
        {
            if (p->blocks[j].id == b->id)
            {
                return 0;
            }
        }
    }

    // Both endpoints are always written, so each needs a block: one that receives and one that sends.
    if (blocks_on_endpoint(p, p->out_endpoint) == 0 || blocks_on_endpoint(p, p->in_endpoint) == 0)
    {
        return 0;
    }

    return 1;
}

static void write_standard_interface(writer *w, uint8_t number, uint8_t alternate, uint8_t endpoints,
                                     uint8_t subclass, uint8_t string)
{
    put8(w, 9);
    put8(w, USB_DT_INTERFACE);
    put8(w, number);
    put8(w, alternate);
    put8(w, endpoints);
    put8(w, 0x01);  // AUDIO
    put8(w, subclass);
    put8(w, 0x00);
    put8(w, string);
}

static void write_bulk_endpoint_midi1(writer *w, uint8_t address, uint16_t max_packet, uint8_t jack_id)
{
    put8(w, 9);
    put8(w, USB_DT_ENDPOINT);
    put8(w, address);
    put8(w, 0x02);  // bulk
    put16(w, max_packet);
    put8(w, 0);  // bInterval
    put8(w, 0);  // bRefresh
    put8(w, 0);  // bSynchAddress

    put8(w, 5);
    put8(w, USB_DT_CS_ENDPOINT);
    put8(w, MS_GENERAL);
    put8(w, 1);
    put8(w, jack_id);
}

static void write_bulk_endpoint_midi2(writer *w, uint8_t address, uint16_t max_packet,
                                      const mu_usb_midi2_params *p)
{
    put8(w, 7);
    put8(w, USB_DT_ENDPOINT);
    put8(w, address);
    put8(w, 0x02);  // bulk
    put16(w, max_packet);
    put8(w, 0);  // bInterval

    const uint8_t count = blocks_on_endpoint(p, address);
    put8(w, (uint8_t)(4 + count));
    put8(w, USB_DT_CS_ENDPOINT);
    put8(w, MS_GENERAL_2_0);
    put8(w, count);

    for (uint8_t i = 0; i < p->block_count; i++)
    {
        if (block_uses_endpoint(&p->blocks[i], address))
        {
            put8(w, p->blocks[i].id);
        }
    }
}

static void write_interfaces(writer *w, const mu_usb_midi2_params *p)
{
    // AudioControl interface with only a header descriptor.
    write_standard_interface(w, p->audio_control_interface, 0, 0, 0x01, 0);
    put8(w, 9);
    put8(w, USB_DT_CS_INTERFACE);
    put8(w, MS_SUBTYPE_HEADER);
    put16(w, 0x0100);  // bcdADC
    put16(w, 9);       // wTotalLength
    put8(w, 1);        // bInCollection
    put8(w, p->midi_streaming_interface);

    // Alternate setting 0: USB MIDI 1.0, one cable. Jack 1 embedded in, 2 external in, 3 embedded out,
    // 4 external out.
    write_standard_interface(w, p->midi_streaming_interface, 0, 2, 0x03, p->interface_string);
    put8(w, 7);
    put8(w, USB_DT_CS_INTERFACE);
    put8(w, MS_SUBTYPE_HEADER);
    put16(w, 0x0100);
    put16(w, 65);

    put8(w, 6); put8(w, USB_DT_CS_INTERFACE); put8(w, MS_SUBTYPE_MIDI_IN_JACK);
    put8(w, JACK_EMBEDDED); put8(w, 1); put8(w, 0);
    put8(w, 6); put8(w, USB_DT_CS_INTERFACE); put8(w, MS_SUBTYPE_MIDI_IN_JACK);
    put8(w, JACK_EXTERNAL); put8(w, 2); put8(w, 0);
    put8(w, 9); put8(w, USB_DT_CS_INTERFACE); put8(w, MS_SUBTYPE_MIDI_OUT_JACK);
    put8(w, JACK_EMBEDDED); put8(w, 3); put8(w, 1); put8(w, 2); put8(w, 1); put8(w, 0);
    put8(w, 9); put8(w, USB_DT_CS_INTERFACE); put8(w, MS_SUBTYPE_MIDI_OUT_JACK);
    put8(w, JACK_EXTERNAL); put8(w, 4); put8(w, 1); put8(w, 1); put8(w, 1); put8(w, 0);

    write_bulk_endpoint_midi1(w, p->out_endpoint, p->max_packet_size, 1);
    write_bulk_endpoint_midi1(w, p->in_endpoint, p->max_packet_size, 3);

    // Alternate setting 1: USB MIDI 2.0.
    write_standard_interface(w, p->midi_streaming_interface, 1, 2, 0x03, p->interface_string);
    put8(w, 7);
    put8(w, USB_DT_CS_INTERFACE);
    put8(w, MS_SUBTYPE_HEADER);
    put16(w, 0x0200);  // bcdMSC
    put16(w, 7);       // wTotalLength, kept at the header length in this version
    write_bulk_endpoint_midi2(w, p->out_endpoint, p->max_packet_size, p);
    write_bulk_endpoint_midi2(w, p->in_endpoint, p->max_packet_size, p);
}

size_t mu_usb_build_interfaces(const mu_usb_midi2_params *params, uint8_t *out, size_t capacity)
{
    if (!params_valid(params) || out == NULL)
    {
        return 0;
    }

    writer w = {out, capacity, 0, 0};
    write_interfaces(&w, params);
    return w.overflow ? 0 : w.length;
}

size_t mu_usb_build_configuration(const mu_usb_midi2_params *params, uint8_t configuration_value,
                                  uint8_t attributes, uint8_t max_power, uint8_t *out, size_t capacity)
{
    if (!params_valid(params) || out == NULL)
    {
        return 0;
    }

    writer w = {out, capacity, 0, 0};
    put8(&w, 9);
    put8(&w, USB_DT_CONFIGURATION);
    put16(&w, 0);  // wTotalLength, fixed up below
    put8(&w, 2);   // bNumInterfaces
    put8(&w, configuration_value);
    put8(&w, 0);  // iConfiguration
    put8(&w, attributes);
    put8(&w, max_power);
    write_interfaces(&w, params);

    if (w.overflow || w.length > 0xFFFF)
    {
        return 0;
    }

    out[2] = (uint8_t)(w.length & 0xFF);
    out[3] = (uint8_t)(w.length >> 8);
    return w.length;
}

size_t mu_usb_group_terminal_blocks_size(const mu_usb_midi2_params *params)
{
    if (!params_valid(params))
    {
        return 0;
    }

    return GTB_HEADER_SIZE + (size_t)params->block_count * GTB_SIZE;
}

size_t mu_usb_build_group_terminal_blocks(const mu_usb_midi2_params *params, uint8_t alternate_setting,
                                          uint16_t requested_length, uint8_t *out, size_t capacity)
{
    if (!params_valid(params) || out == NULL || alternate_setting != 1)
    {
        return 0;
    }

    const size_t total = mu_usb_group_terminal_blocks_size(params);
    uint8_t scratch[GTB_HEADER_SIZE + MU_USB_MAX_GROUP_TERMINAL_BLOCKS * GTB_SIZE];
    writer w = {scratch, sizeof(scratch), 0, 0};

    put8(&w, GTB_HEADER_SIZE);
    put8(&w, USB_DT_CS_GR_TRM_BLOCK);
    put8(&w, GR_TRM_BLOCK_HEADER);
    put16(&w, (uint16_t)total);

    for (uint8_t i = 0; i < params->block_count; i++)
    {
        const mu_group_terminal_block *b = &params->blocks[i];
        put8(&w, GTB_SIZE);
        put8(&w, USB_DT_CS_GR_TRM_BLOCK);
        put8(&w, GR_TRM_BLOCK);
        put8(&w, b->id);
        put8(&w, b->type);
        put8(&w, b->first_group);
        put8(&w, b->group_count);
        put8(&w, b->name_string);
        put8(&w, b->protocol);
        put16(&w, b->max_input_bandwidth);
        put16(&w, b->max_output_bandwidth);
    }

    size_t count = total < requested_length ? total : requested_length;

    if (count > capacity)
    {
        count = capacity;
    }

    memcpy(out, scratch, count);
    return count;
}

size_t mu_usb_pack_ump(const uint32_t *words, size_t word_count, uint8_t *out)
{
    for (size_t i = 0; i < word_count; i++)
    {
        out[i * 4 + 0] = (uint8_t)(words[i] & 0xFF);
        out[i * 4 + 1] = (uint8_t)((words[i] >> 8) & 0xFF);
        out[i * 4 + 2] = (uint8_t)((words[i] >> 16) & 0xFF);
        out[i * 4 + 3] = (uint8_t)(words[i] >> 24);
    }

    return word_count * 4;
}

size_t mu_usb_unpack_ump(const uint8_t *bytes, size_t byte_count, uint32_t *out_words)
{
    const size_t count = byte_count / 4;

    for (size_t i = 0; i < count; i++)
    {
        out_words[i] = (uint32_t)bytes[i * 4 + 0] | ((uint32_t)bytes[i * 4 + 1] << 8) |
                       ((uint32_t)bytes[i * 4 + 2] << 16) | ((uint32_t)bytes[i * 4 + 3] << 24);
    }

    return count;
}
