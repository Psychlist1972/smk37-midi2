// SPDX-License-Identifier: MIT
#include "ump_endpoint.h"

#include "ump_message.h"

#include <string.h>

typedef struct
{
    uint32_t *words;
    size_t capacity;
    size_t count;
} sink;

static int sink_message(sink *s, uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3)
{
    if (s->count + 4 > s->capacity)
    {
        return 0;
    }

    s->words[s->count++] = w0;
    s->words[s->count++] = w1;
    s->words[s->count++] = w2;
    s->words[s->count++] = w3;
    return 1;
}

static uint32_t stream_word0(uint8_t form, uint16_t status)
{
    return ((uint32_t)MU_MT_STREAM << 28) | ((uint32_t)(form & 0x3) << 26) | ((uint32_t)(status & 0x3FF) << 16);
}

static uint32_t be_word(const uint8_t *bytes)
{
    return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) | ((uint32_t)bytes[2] << 8) | bytes[3];
}

static size_t text_length(const char *text, size_t max_length)
{
    if (text == NULL)
    {
        return 0;
    }

    size_t length = 0;

    while (length < max_length && text[length] != '\0')
    {
        length++;
    }

    if (length == max_length && text[length] != '\0')
    {
        // Cut at the limit: do not leave half of a UTF-8 sequence behind.
        while (length > 0 && (((uint8_t)text[length]) & 0xC0) == 0x80)
        {
            length--;
        }
    }

    return length;
}

// Sends text as a Complete, or Start, Continue and End sequence. chunk is the number of text bytes in each
// message; with a Function Block name the first payload byte is the block number.
static int emit_text(sink *s, uint16_t status, const char *text, size_t max_length, size_t chunk,
                     int function_block, uint8_t block_number)
{
    const size_t length = text_length(text, max_length);

    if (length == 0)
    {
        return 1;
    }

    size_t offset = 0;
    const size_t messages = (length + chunk - 1) / chunk;

    // Never leave a Start without its End: write the whole sequence or nothing.
    if (s->count + messages * 4 > s->capacity)
    {
        return 0;
    }

    for (size_t index = 0; index < messages; index++)
    {
        uint8_t form = 0;

        if (messages > 1)
        {
            form = (index == 0) ? 1 : (index == messages - 1 ? 3 : 2);
        }

        uint8_t bytes[16] = {0};
        bytes[0] = (uint8_t)((MU_MT_STREAM << 4) | (form << 2) | ((status >> 8) & 0x3));
        bytes[1] = (uint8_t)(status & 0xFF);

        size_t position = 2;

        if (function_block)
        {
            bytes[position++] = block_number;
        }

        for (size_t i = 0; i < chunk && offset < length; i++)
        {
            bytes[position + i] = (uint8_t)text[offset++];
        }

        if (!sink_message(s, be_word(bytes), be_word(bytes + 4), be_word(bytes + 8), be_word(bytes + 12)))
        {
            return 0;
        }
    }

    return 1;
}

static uint32_t stream_config_word0(const mu_endpoint *e)
{
    return stream_word0(0, MU_STREAM_CONFIG_NOTIFICATION) | ((uint32_t)e->protocol << 8) |
           ((uint32_t)(e->rx_jr ? 1 : 0) << 1) | (uint32_t)(e->tx_jr ? 1 : 0);
}

static int emit_endpoint_info(sink *s, const mu_endpoint_config *c)
{
    const uint32_t w0 = stream_word0(0, MU_STREAM_ENDPOINT_INFO) | (1u << 8) | 1u;  // UMP 1.1
    const uint32_t w1 = ((uint32_t)(c->static_function_blocks ? 1 : 0) << 31) |
                        ((uint32_t)(c->function_block_count & 0x7F) << 24) |
                        ((uint32_t)(c->supports_midi2 ? 1 : 0) << 9) |
                        ((uint32_t)(c->supports_midi1 ? 1 : 0) << 8) |
                        ((uint32_t)(c->supports_rx_jr ? 1 : 0) << 1) | (uint32_t)(c->supports_tx_jr ? 1 : 0);
    return sink_message(s, w0, w1, 0, 0);
}

static int emit_device_identity(sink *s, const mu_endpoint_config *c)
{
    const uint32_t w0 = stream_word0(0, MU_STREAM_DEVICE_IDENTITY);
    const uint32_t w1 = ((uint32_t)(c->manufacturer_id[0] & 0x7F) << 16) |
                        ((uint32_t)(c->manufacturer_id[1] & 0x7F) << 8) | (uint32_t)(c->manufacturer_id[2] & 0x7F);
    const uint32_t w2 = ((uint32_t)(c->device_family & 0x7F) << 24) |
                        ((uint32_t)((c->device_family >> 7) & 0x7F) << 16) |
                        ((uint32_t)(c->device_model & 0x7F) << 8) | (uint32_t)((c->device_model >> 7) & 0x7F);
    const uint32_t w3 = ((uint32_t)(c->software_revision[0] & 0x7F) << 24) |
                        ((uint32_t)(c->software_revision[1] & 0x7F) << 16) |
                        ((uint32_t)(c->software_revision[2] & 0x7F) << 8) |
                        (uint32_t)(c->software_revision[3] & 0x7F);
    return sink_message(s, w0, w1, w2, w3);
}

static int emit_function_block_info(sink *s, uint8_t number, const mu_function_block *b)
{
    const uint32_t w0 = stream_word0(0, MU_STREAM_FUNCTION_BLOCK_INFO) | ((uint32_t)(b->active ? 1 : 0) << 15) |
                        ((uint32_t)(number & 0x7F) << 8) | ((uint32_t)(b->ui_hint & 0x3) << 4) |
                        ((uint32_t)(b->midi1_port & 0x3) << 2) | (uint32_t)(b->direction & 0x3);
    const uint32_t w1 = ((uint32_t)(b->first_group & 0xF) << 24) | ((uint32_t)b->group_count << 16) |
                        ((uint32_t)b->midi_ci_version << 8) | (uint32_t)b->max_sysex8_streams;
    return sink_message(s, w0, w1, 0, 0);
}

static int answer_endpoint_discovery(mu_endpoint *e, sink *s, uint32_t w0, uint32_t w1)
{
    (void)w0;
    const uint8_t filter = (uint8_t)(w1 & 0xFF);
    const mu_endpoint_config *c = e->config;

    if ((filter & MU_FILTER_ENDPOINT_INFO) && !emit_endpoint_info(s, c))
    {
        return 0;
    }

    if ((filter & MU_FILTER_DEVICE_IDENTITY) && !emit_device_identity(s, c))
    {
        return 0;
    }

    if ((filter & MU_FILTER_ENDPOINT_NAME) &&
        !emit_text(s, MU_STREAM_ENDPOINT_NAME, c->endpoint_name, MU_ENDPOINT_NAME_MAX, 14, 0, 0))
    {
        return 0;
    }

    if ((filter & MU_FILTER_PRODUCT_INSTANCE_ID) &&
        !emit_text(s, MU_STREAM_PRODUCT_INSTANCE_ID, c->product_instance_id, MU_PRODUCT_INSTANCE_ID_MAX, 14, 0, 0))
    {
        return 0;
    }

    if ((filter & MU_FILTER_STREAM_CONFIG) && !sink_message(s, stream_config_word0(e), 0, 0, 0))
    {
        return 0;
    }

    return 1;
}

static int answer_stream_config_request(mu_endpoint *e, sink *s, uint32_t w0)
{
    const mu_endpoint_config *c = e->config;
    const uint8_t protocol = (uint8_t)((w0 >> 8) & 0xFF);

    // Change nothing unless the notification that says so can go too.
    if (s->count + 4 > s->capacity)
    {
        return 0;
    }

    if ((protocol == MU_PROTOCOL_MIDI1 && c->supports_midi1) || (protocol == MU_PROTOCOL_MIDI2 && c->supports_midi2))
    {
        e->protocol = protocol;
    }

    e->rx_jr = ((w0 >> 1) & 1) && c->supports_rx_jr;
    e->tx_jr = (w0 & 1) && c->supports_tx_jr;
    return sink_message(s, stream_config_word0(e), 0, 0, 0);
}

static int answer_function_block_discovery(mu_endpoint *e, sink *s, uint32_t w0)
{
    const mu_endpoint_config *c = e->config;
    const uint8_t number = (uint8_t)((w0 >> 8) & 0xFF);
    const uint8_t filter = (uint8_t)(w0 & 0xFF);

    for (uint8_t i = 0; i < c->function_block_count && i < MU_MAX_FUNCTION_BLOCKS; i++)
    {
        if (number != 0xFF && number != i)
        {
            continue;
        }

        const mu_function_block *b = &c->function_blocks[i];

        if ((filter & MU_FB_FILTER_INFO) && !emit_function_block_info(s, i, b))
        {
            return 0;
        }

        if ((filter & MU_FB_FILTER_NAME) &&
            !emit_text(s, MU_STREAM_FUNCTION_BLOCK_NAME, b->name, MU_FUNCTION_BLOCK_NAME_MAX, 13, 1, i))
        {
            return 0;
        }
    }

    return 1;
}

void mu_endpoint_init(mu_endpoint *endpoint, const mu_endpoint_config *config)
{
    endpoint->config = config;
    endpoint->protocol = config->supports_midi2 ? MU_PROTOCOL_MIDI2 : MU_PROTOCOL_MIDI1;
    endpoint->rx_jr = 0;
    endpoint->tx_jr = 0;
}

size_t mu_endpoint_process(mu_endpoint *endpoint, const uint32_t *in_words, size_t in_count,
                           uint32_t *out_words, size_t out_capacity)
{
    sink s = {out_words, out_capacity, 0};
    size_t position = 0;

    while (position < in_count)
    {
        const uint32_t w0 = in_words[position];
        const uint8_t size = mu_ump_words_for_mt(mu_ump_mt(w0));

        if (position + size > in_count)
        {
            break;
        }

        if (mu_ump_mt(w0) == MU_MT_STREAM)
        {
            const uint16_t status = mu_stream_status(w0);
            int fits = 1;

            switch (status)
            {
            case MU_STREAM_ENDPOINT_DISCOVERY:
                fits = answer_endpoint_discovery(endpoint, &s, w0, in_words[position + 1]);
                break;
            case MU_STREAM_CONFIG_REQUEST:
                fits = answer_stream_config_request(endpoint, &s, w0);
                break;
            case MU_STREAM_FUNCTION_BLOCK_DISCOVERY:
                fits = answer_function_block_discovery(endpoint, &s, w0);
                break;
            default:
                break;
            }

            if (!fits)
            {
                break;
            }
        }

        position += size;
    }

    return s.count;
}

size_t mu_endpoint_write_stream_config_notification(const mu_endpoint *endpoint, uint32_t out[4])
{
    out[0] = stream_config_word0(endpoint);
    out[1] = 0;
    out[2] = 0;
    out[3] = 0;
    return 4;
}
