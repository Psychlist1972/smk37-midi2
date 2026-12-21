// SPDX-License-Identifier: MIT
#include "ble_peripheral.h"

#include "ble_midi.h"
#include "ump_message.h"

#define MAX_RECEIVE_WORDS 128u  // An ATT payload of up to 512 bytes.

static void reset_stream(mu_ble_peripheral *p)
{
    mu_endpoint_init(&p->endpoint, p->endpoint.config);
    // The central asks for MIDI 2.0 when it wants it. Until then the peripheral speaks MIDI 1.0.
    if (p->endpoint.config->supports_midi1)
    {
        p->endpoint.protocol = MU_PROTOCOL_MIDI1;
    }
    p->discovered = 0;
    p->carry_valid = 0;
}

void mu_blep_connected(mu_ble_peripheral *p, const mu_endpoint_config *config)
{
    p->endpoint.config = config;
    p->payload = MU_BLE_DEFAULT_PAYLOAD;
    p->subscribed = MU_BLE_CHARACTERISTIC_NONE;
    reset_stream(p);
}

void mu_blep_set_payload(mu_ble_peripheral *p, size_t payload)
{
    if (payload < MU_BLE_DEFAULT_PAYLOAD) payload = MU_BLE_DEFAULT_PAYLOAD;
    if (payload > 0xFFFF) payload = 0xFFFF;
    p->payload = (uint16_t)payload;
}

int mu_blep_write_ccc(mu_ble_peripheral *p, mu_ble_characteristic which, uint16_t value)
{
    if (value & 1)
    {
        if (p->subscribed != MU_BLE_CHARACTERISTIC_NONE && p->subscribed != which)
        {
            return MU_BLE_ATT_APPLICATION_ERROR;
        }
        if (p->subscribed == MU_BLE_CHARACTERISTIC_NONE)
        {
            p->subscribed = (uint8_t)which;
            reset_stream(p);
        }
    }
    else if (p->subscribed == which)
    {
        p->subscribed = MU_BLE_CHARACTERISTIC_NONE;
        reset_stream(p);
    }
    return 0;
}

uint16_t mu_blep_read_ccc(const mu_ble_peripheral *p, mu_ble_characteristic which)
{
    return p->subscribed == which ? 1u : 0u;
}

size_t mu_blep_receive_ump(mu_ble_peripheral *p, const uint8_t *bytes, size_t count, uint32_t *replies,
                           size_t replies_capacity)
{
    if (p->subscribed != MU_BLE_CHARACTERISTIC_UMP) return 0;

    uint32_t words[MAX_RECEIVE_WORDS];
    const size_t n = mu_ble_ump_unpack(bytes, count, words, MAX_RECEIVE_WORDS, NULL);

    for (size_t i = 0; i < n;)
    {
        const size_t size = mu_ump_words_for_mt(mu_ump_mt(words[i]));
        if (size == 0) break;
        if (mu_ump_mt(words[i]) == MU_MT_STREAM && mu_stream_status(words[i]) == MU_STREAM_ENDPOINT_DISCOVERY)
        {
            p->discovered = 1;
        }
        i += size;
    }

    return mu_endpoint_process(&p->endpoint, words, n, replies, replies_capacity);
}

uint8_t mu_blep_protocol(const mu_ble_peripheral *p)
{
    if (p->subscribed == MU_BLE_CHARACTERISTIC_MIDI1) return MU_PROTOCOL_MIDI1;
    if (p->subscribed == MU_BLE_CHARACTERISTIC_UMP && p->discovered) return p->endpoint.protocol;
    return 0;
}

int mu_blep_sends_jr(const mu_ble_peripheral *p)
{
    return p->subscribed == MU_BLE_CHARACTERISTIC_UMP && p->endpoint.tx_jr;
}

size_t mu_blep_queue(const mu_ble_peripheral *p, mu_ump_queue *queue, uint16_t jr_time, const uint32_t *words,
                     size_t count)
{
    return mu_blep_sends_jr(p) ? mu_ble_ump_queue_timed(queue, jr_time, words, count)
                               : mu_ump_queue_push(queue, words, count);
}

size_t mu_blep_next_notification(mu_ble_peripheral *p, mu_ump_queue *queue, uint16_t timestamp_ms, uint8_t *out,
                                 size_t out_capacity)
{
    const size_t size = p->payload < out_capacity ? p->payload : out_capacity;

    if (p->subscribed == MU_BLE_CHARACTERISTIC_UMP)
    {
        return mu_ble_ump_take_timed_payload(queue, size, mu_blep_sends_jr(p), out);
    }
    if (p->subscribed != MU_BLE_CHARACTERISTIC_MIDI1)
    {
        return 0;
    }

    mu_ble1_packet packet;
    mu_ble1_packet_begin(&packet, out, size);
    for (;;)
    {
        uint32_t message[4];
        size_t words = 1;
        if (p->carry_valid)
        {
            message[0] = p->carry;
        }
        else
        {
            words = mu_ump_queue_pop_one(queue, message);
            if (words == 0) break;
        }

        const int added = words == 1 ? mu_ble1_packet_add_ump(&packet, timestamp_ms, message[0]) : -1;
        if (added == 0)
        {
            if (packet.length == 0)
            {
                // It cannot fit even alone, so it never will.
                p->carry_valid = 0;
                continue;
            }
            p->carry = message[0];
            p->carry_valid = 1;
            break;
        }
        // Added, or not a MIDI 1.0 message (dropped).
        p->carry_valid = 0;
    }
    return packet.length;
}
