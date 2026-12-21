// SPDX-License-Identifier: MIT
#include "ble_midi.h"

#include <string.h>

#include "ble_jr.h"
#include "ump_message.h"
#include "usb_midi1_events.h"

#define MAX_PAYLOAD_BYTES 512u

const uint8_t mu_ble_midi_service_uuid[16] = {0x03, 0xB8, 0x0E, 0x5A, 0xED, 0xE8, 0x4B, 0x33,
                                              0xA7, 0x51, 0x6C, 0xE3, 0x4E, 0xC4, 0xC7, 0x00};
const uint8_t mu_ble_midi1_characteristic_uuid[16] = {0x77, 0x72, 0xE5, 0xDB, 0x38, 0x68, 0x41, 0x12,
                                                      0xA1, 0xA9, 0xF2, 0x66, 0x9D, 0x10, 0x6B, 0xF3};
const uint8_t mu_ble_ump_characteristic_uuid[16] = {0xC3, 0xB1, 0x0E, 0xCF, 0x88, 0xF5, 0x4F, 0x7D,
                                                    0xBF, 0xFA, 0x8A, 0xD2, 0xC9, 0x1F, 0xBA, 0xFE};

// ---- UMP characteristic -------------------------------------------------------------------------------------------

size_t mu_ble_ump_pack(const uint32_t *words, size_t word_count, uint8_t *out)
{
    for (size_t i = 0; i < word_count; ++i)
    {
        out[4 * i + 0] = (uint8_t)(words[i] >> 24);
        out[4 * i + 1] = (uint8_t)(words[i] >> 16);
        out[4 * i + 2] = (uint8_t)(words[i] >> 8);
        out[4 * i + 3] = (uint8_t)words[i];
    }
    return word_count * 4;
}

size_t mu_ble_ump_take_payload(mu_ump_queue *queue, size_t payload_size, uint8_t *out)
{
    uint32_t words[MAX_PAYLOAD_BYTES / 4];
    if (payload_size > MAX_PAYLOAD_BYTES) payload_size = MAX_PAYLOAD_BYTES;
    const size_t taken = mu_ump_queue_pop(queue, words, payload_size / 4);
    return mu_ble_ump_pack(words, taken, out);
}

size_t mu_ble_ump_queue_timed(mu_ump_queue *queue, uint16_t jr_time, const uint32_t *words, size_t count)
{
    const uint32_t timestamp = mu_jr_timestamp(jr_time);
    size_t accepted = 0;

    while (accepted < count)
    {
        const size_t n = mu_ump_words_for_mt(mu_ump_mt(words[accepted]));
        if (n == 0 || accepted + n > count || queue->capacity - queue->count < n + 1)
        {
            // Everything from here on is refused, so what is kept stays in order.
            uint32_t refused = 0;
            size_t i = accepted;
            while (i < count)
            {
                const size_t step = mu_ump_words_for_mt(mu_ump_mt(words[i]));
                i += step == 0 ? 1 : step;
                refused++;
            }
            queue->dropped += refused;
            return accepted;
        }

        mu_ump_queue_push(queue, &timestamp, 1);
        mu_ump_queue_push(queue, words + accepted, n);
        accepted += n;
    }

    return accepted;
}

// A word some way from the front of the queue, which must hold at least index + 1 words.
static uint32_t queue_word(const mu_ump_queue *q, size_t index)
{
    return q->words[(q->head + index) % q->capacity];
}

size_t mu_ble_ump_take_timed_payload(mu_ump_queue *queue, size_t payload_size, int with_timestamps, uint8_t *out)
{
    size_t length = 0;
    int have_timestamp = 0;
    uint16_t last_time = 0;
    uint32_t message[4];

    while (mu_ump_queue_size(queue) > 0)
    {
        const uint32_t first = queue_word(queue, 0);
        const size_t lead = mu_jr_is_timestamp(first) ? 1 : 0;
        const size_t words =
            mu_ump_queue_size(queue) > lead ? mu_ump_words_for_mt(mu_ump_mt(queue_word(queue, lead))) : 0;
        if (words == 0 || lead + words > mu_ump_queue_size(queue))
        {
            // Cannot happen for what mu_ble_ump_queue_timed accepted. Drop the rest rather than loop on it.
            mu_ump_queue_clear(queue);
            queue->dropped++;
            break;
        }

        const uint16_t time = (uint16_t)first;
        const int stamp = with_timestamps && lead && (!have_timestamp || time != last_time);
        if (length + (words + (stamp ? 1u : 0u)) * 4 > payload_size)
        {
            break;
        }

        if (lead)
        {
            mu_ump_queue_pop_one(queue, message);
        }
        mu_ump_queue_pop_one(queue, message);
        if (stamp)
        {
            const uint32_t timestamp = mu_jr_timestamp(time);
            length += mu_ble_ump_pack(&timestamp, 1, out + length);
            have_timestamp = 1;
            last_time = time;
        }
        length += mu_ble_ump_pack(message, words, out + length);
    }

    return length;
}

size_t mu_ble_ump_unpack(const uint8_t *bytes, size_t byte_count, uint32_t *out, size_t max_words, int *malformed)
{
    size_t at = 0, written = 0;
    if (malformed) *malformed = 0;

    while (at < byte_count)
    {
        if (byte_count - at < 4)
        {
            if (malformed) *malformed = 1;
            break;
        }
        const uint32_t first = ((uint32_t)bytes[at] << 24) | ((uint32_t)bytes[at + 1] << 16) |
                               ((uint32_t)bytes[at + 2] << 8) | bytes[at + 3];
        const size_t words = mu_ump_words_for_mt(mu_ump_mt(first));
        if (words == 0 || byte_count - at < words * 4)
        {
            if (malformed) *malformed = 1;
            break;
        }
        if (max_words - written < words) break;

        for (size_t i = 0; i < words; ++i)
        {
            const size_t b = at + 4 * i;
            out[written + i] = ((uint32_t)bytes[b] << 24) | ((uint32_t)bytes[b + 1] << 16) |
                               ((uint32_t)bytes[b + 2] << 8) | bytes[b + 3];
        }
        written += words;
        at += words * 4;
    }
    return written;
}

// ---- MIDI 1.0 characteristic --------------------------------------------------------------------------------------

// The number of bytes a MIDI 1.0 message with this status byte has, or 0 for System Exclusive and the status bytes
// with no meaning.
static size_t message_length(uint8_t status)
{
    if (status >= 0x80 && status <= 0xEF) return (status >> 4 == 0xC || status >> 4 == 0xD) ? 2 : 3;
    switch (status)
    {
    case 0xF1: case 0xF3: return 2;
    case 0xF2: return 3;
    case 0xF6: case 0xF8: case 0xFA: case 0xFB: case 0xFC: case 0xFE: case 0xFF: return 1;
    default: return 0;
    }
}

void mu_ble1_packet_begin(mu_ble1_packet *p, uint8_t *buffer, size_t capacity)
{
    p->buffer = buffer;
    p->capacity = capacity;
    p->length = 0;
    p->timestamp = 0;
    p->last_low = 0;
}

int mu_ble1_packet_add(mu_ble1_packet *p, uint16_t timestamp_ms, const uint8_t *message, size_t length)
{
    if (length == 0 || length > 3 || message_length(message[0]) != length) return -1;
    for (size_t i = 1; i < length; ++i)
    {
        if (message[i] & 0x80) return -1;
    }

    const uint16_t timestamp = (uint16_t)(timestamp_ms & 0x1FFF);
    const uint8_t low = (uint8_t)(timestamp & 0x7F);
    const size_t header = p->length == 0 ? 1 : 0;

    if (p->length != 0 && ((timestamp >> 7) != (p->timestamp >> 7) || low < p->last_low)) return 0;
    if (p->length + header + 1 + length > p->capacity) return 0;

    if (header)
    {
        p->timestamp = timestamp;
        p->buffer[0] = (uint8_t)(0x80 | (timestamp >> 7));
        p->length = 1;
    }
    p->buffer[p->length++] = (uint8_t)(0x80 | low);
    memcpy(p->buffer + p->length, message, length);
    p->length += length;
    p->last_low = low;
    return 1;
}

int mu_ble1_packet_add_ump(mu_ble1_packet *p, uint16_t timestamp_ms, uint32_t word0)
{
    uint8_t event[4];
    if (mu_usb_midi1_event_from_ump(word0, event) == 0) return -1;
    return mu_ble1_packet_add(p, timestamp_ms, event + 1, message_length(event[1]));
}

int mu_ble_hold(size_t stack_backlog, size_t pending_bytes, size_t payload, uint32_t held_us, uint32_t hold_limit_us)
{
    return stack_backlog > 0 && pending_bytes < payload && held_us < hold_limit_us;
}
