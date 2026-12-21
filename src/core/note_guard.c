// SPDX-License-Identifier: MIT
#include "note_guard.h"

#include <string.h>

#include "ump_message.h"

// What the keyboard map sends as a release velocity, mid-scale, because the keyboard doesn't measure one.
#define MIDI1_RELEASE_VELOCITY 64u
#define MIDI2_RELEASE_VELOCITY 0x8000u

enum
{
    NOT_A_NOTE,
    NOTE_ON,
    NOTE_OFF,
};

// A MIDI 1.0 Note On with velocity 0 is a Note Off. In the MIDI 2.0 Protocol it's a Note On.
static int note_kind(uint32_t word0)
{
    const uint8_t mt = mu_ump_mt(word0);
    const uint8_t status = (uint8_t)((word0 >> 20) & 0xF);

    if ((mt != MU_MT_MIDI1_CV && mt != MU_MT_MIDI2_CV) || (status != 0x8 && status != 0x9))
    {
        return NOT_A_NOTE;
    }
    if (status == 0x8 || (mt == MU_MT_MIDI1_CV && (word0 & 0x7F) == 0))
    {
        return NOTE_OFF;
    }
    return NOTE_ON;
}

static uint8_t note_of(uint32_t word0)
{
    return (uint8_t)((word0 >> 8) & 0x7F);
}

static mu_note_guard_slot *find_slot(mu_note_guard *g, uint32_t word0, int add)
{
    const uint8_t mt = mu_ump_mt(word0);
    const uint8_t group = mu_ump_group(word0);
    const uint8_t channel = (uint8_t)((word0 >> 16) & 0xF);
    mu_note_guard_slot *unused = NULL;

    for (size_t i = 0; i < MU_NOTE_GUARD_SLOTS; i++)
    {
        mu_note_guard_slot *s = &g->slots[i];
        if (s->used && s->message_type == mt && s->group == group && s->channel == channel)
        {
            return s;
        }
        if (!s->used && !unused)
        {
            unused = s;
        }
    }
    if (!add || !unused)
    {
        return NULL;
    }

    memset(unused, 0, sizeof *unused);
    unused->used = 1;
    unused->message_type = mt;
    unused->group = group;
    unused->channel = channel;
    return unused;
}

static int is_owed(const mu_note_guard_slot *s, uint8_t note)
{
    return s && s->used && ((s->owed[note >> 3] >> (note & 7)) & 1);
}

static void set_owed(mu_note_guard_slot *s, uint8_t note)
{
    s->owed[note >> 3] = (uint8_t)(s->owed[note >> 3] | (1u << (note & 7)));
}

// The slot is free again once nothing is owed on it.
static void clear_owed(mu_note_guard_slot *s, uint8_t note)
{
    s->owed[note >> 3] = (uint8_t)(s->owed[note >> 3] & ~(1u << (note & 7)));
    for (size_t i = 0; i < sizeof s->owed; i++)
    {
        if (s->owed[i])
        {
            return;
        }
    }
    s->used = 0;
}

// Sends the Note Off owed for a note. Returns nonzero when the transport took it.
static int send_owed(mu_note_guard_slot *s, uint8_t note, mu_note_guard_sink sink, void *context)
{
    uint32_t words[2];
    size_t count = 1;

    if (s->message_type == MU_MT_MIDI2_CV)
    {
        mu_m2_note_off(s->group, s->channel, note, MIDI2_RELEASE_VELOCITY, 0, 0, words);
        count = 2;
    }
    else
    {
        words[0] = mu_m1_note_off(s->group, s->channel, note, MIDI1_RELEASE_VELOCITY);
    }
    if (sink(context, words, count) != count)
    {
        return 0;
    }
    clear_owed(s, note);
    return 1;
}

void mu_note_guard_init(mu_note_guard *g)
{
    memset(g, 0, sizeof *g);
}

void mu_note_guard_clear(mu_note_guard *g)
{
    memset(g->slots, 0, sizeof g->slots);
}

size_t mu_note_guard_send(mu_note_guard *g, const uint32_t *words, size_t count, mu_note_guard_sink sink,
                          void *context)
{
    size_t offset = 0;
    size_t taken = 0;

    while (offset < count)
    {
        const size_t n = mu_ump_words_for_mt(mu_ump_mt(words[offset]));
        if (n == 0 || offset + n > count)
        {
            g->dropped++;   // Not a whole message, so nothing after it can be split into messages either.
            break;
        }

        const uint32_t word0 = words[offset];
        const int kind = note_kind(word0);
        const uint8_t note = note_of(word0);
        mu_note_guard_slot *slot = kind == NOT_A_NOTE ? NULL : find_slot(g, word0, 0);

        if (kind == NOTE_ON && is_owed(slot, note) && !send_owed(slot, note, sink, context))
        {
            // The note's owed Note Off has to go first, and there's no room for it.
            g->dropped++;
        }
        else if (sink(context, words + offset, n) == n)
        {
            taken += n;
            if (kind == NOTE_OFF && is_owed(slot, note))
            {
                clear_owed(slot, note);
            }
        }
        else if (kind == NOTE_OFF && (slot || (slot = find_slot(g, word0, 1)) != NULL))
        {
            set_owed(slot, note);
        }
        else
        {
            g->dropped++;
        }
        offset += n;
    }

    return taken;
}

size_t mu_note_guard_flush(mu_note_guard *g, mu_note_guard_sink sink, void *context)
{
    for (size_t i = 0; i < MU_NOTE_GUARD_SLOTS; i++)
    {
        mu_note_guard_slot *s = &g->slots[i];
        for (uint8_t note = 0; s->used && note < 128; note++)
        {
            if (is_owed(s, note) && !send_owed(s, note, sink, context))
            {
                return mu_note_guard_owed(g);
            }
        }
    }
    return 0;
}

size_t mu_note_guard_owed(const mu_note_guard *g)
{
    size_t owed = 0;

    for (size_t i = 0; i < MU_NOTE_GUARD_SLOTS; i++)
    {
        if (!g->slots[i].used)
        {
            continue;
        }
        for (size_t b = 0; b < sizeof g->slots[i].owed; b++)
        {
            for (uint8_t bits = g->slots[i].owed[b]; bits; bits = (uint8_t)(bits & (bits - 1)))
            {
                owed++;
            }
        }
    }
    return owed;
}
