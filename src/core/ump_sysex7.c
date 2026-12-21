// SPDX-License-Identifier: MIT
#include "ump_sysex7.h"

#include "ump_message.h"

size_t mu_sysex7_words_for(size_t length)
{
    return length == 0 ? 2 : 2 * ((length + 5) / 6);
}

size_t mu_sysex7_packets(uint8_t group, const uint8_t *data, size_t length, uint32_t *out, size_t capacity)
{
    const size_t words = mu_sysex7_words_for(length);
    if (!out || capacity < words || (length && !data))
    {
        return 0;
    }

    size_t offset = 0;
    for (size_t w = 0; w < words; w += 2)
    {
        const size_t count = length - offset < 6 ? length - offset : 6;
        uint32_t status;
        if (words == 2)
        {
            status = MU_SYSEX7_COMPLETE;
        }
        else if (w == 0)
        {
            status = MU_SYSEX7_START;
        }
        else if (w + 2 == words)
        {
            status = MU_SYSEX7_END;
        }
        else
        {
            status = MU_SYSEX7_CONTINUE;
        }

        uint8_t b[6] = {0, 0, 0, 0, 0, 0};
        for (size_t i = 0; i < count; i++)
        {
            b[i] = (uint8_t)(data[offset + i] & 0x7F);
        }
        out[w] = ((uint32_t)MU_MT_DATA64 << 28) | ((uint32_t)(group & 0xF) << 24) | (status << 20) |
                 ((uint32_t)count << 16) | ((uint32_t)b[0] << 8) | b[1];
        out[w + 1] = ((uint32_t)b[2] << 24) | ((uint32_t)b[3] << 16) | ((uint32_t)b[4] << 8) | b[5];
        offset += count;
    }
    return words;
}

void mu_sysex7_reader_init(mu_sysex7_reader *r, uint8_t *buffer, size_t capacity)
{
    r->buffer = buffer;
    r->capacity = capacity;
    r->length = 0;
    r->group = 0;
    r->active = 0;
    r->skipping = 0;
    r->dropped = 0;
}

static void append(mu_sysex7_reader *r, uint32_t word0, uint32_t word1, unsigned count)
{
    const uint8_t b[6] = {
        (uint8_t)(word0 >> 8), (uint8_t)word0,
        (uint8_t)(word1 >> 24), (uint8_t)(word1 >> 16), (uint8_t)(word1 >> 8), (uint8_t)word1,
    };
    // A packet holds at most 6 bytes. One that says it holds more is broken, and so is its message.
    if (count > 6 || r->length + count > r->capacity)
    {
        r->skipping = 1;
        return;
    }
    for (unsigned i = 0; i < count; i++)
    {
        r->buffer[r->length++] = (uint8_t)(b[i] & 0x7F);
    }
}

int mu_sysex7_reader_add(mu_sysex7_reader *r, uint32_t word0, uint32_t word1)
{
    if (mu_ump_mt(word0) != MU_MT_DATA64)
    {
        return 0;
    }
    const unsigned status = (word0 >> 20) & 0xF;
    const unsigned count = (word0 >> 16) & 0xF;

    switch (status)
    {
    case MU_SYSEX7_COMPLETE:
    case MU_SYSEX7_START:
        if (r->active)
        {
            r->dropped++;   // the message before this one never ended
        }
        r->active = 1;
        r->skipping = 0;
        r->length = 0;
        r->group = mu_ump_group(word0);
        append(r, word0, word1, count);
        if (status == MU_SYSEX7_START)
        {
            return 0;
        }
        break;

    case MU_SYSEX7_CONTINUE:
    case MU_SYSEX7_END:
        if (!r->active || mu_ump_group(word0) != r->group)
        {
            r->dropped++;
            return 0;
        }
        if (!r->skipping)
        {
            append(r, word0, word1, count);
        }
        if (status == MU_SYSEX7_CONTINUE)
        {
            return 0;
        }
        break;

    default:
        return 0;
    }

    r->active = 0;
    if (r->skipping)
    {
        r->skipping = 0;
        r->length = 0;
        r->dropped++;
        return 0;
    }
    return 1;
}
