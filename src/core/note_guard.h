// SPDX-License-Identifier: MIT
// Keeps Note Offs from being lost when a transport's send queue is full. Messages go to the transport one at a time.
// A Note Off it refuses is owed, and goes out as soon as there's room, before any later Note On for the same note.
// Anything else it refuses is dropped. Portable C99, no allocation. Not thread safe: the caller locks.
#ifndef MU_NOTE_GUARD_H
#define MU_NOTE_GUARD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Queues a whole message for the transport. Returns count when it took the message, and 0 when it didn't.
typedef size_t (*mu_note_guard_sink)(void *context, const uint32_t *words, size_t count);

// How many group, channel and protocol combinations can have Note Offs owed at once. The keyboard uses two.
#define MU_NOTE_GUARD_SLOTS 4

typedef struct
{
    uint8_t used;
    uint8_t message_type;   // MU_MT_MIDI1_CV or MU_MT_MIDI2_CV
    uint8_t group;
    uint8_t channel;
    uint8_t owed[16];       // a bit for each note
} mu_note_guard_slot;

typedef struct
{
    mu_note_guard_slot slots[MU_NOTE_GUARD_SLOTS];
    uint32_t dropped;       // messages dropped: refused ones that aren't Note Offs, and Note Ons that had to wait
} mu_note_guard;

void mu_note_guard_init(mu_note_guard *g);

// Sends the whole messages in words, in order. Returns the number of those words the transport took.
size_t mu_note_guard_send(mu_note_guard *g, const uint32_t *words, size_t count, mu_note_guard_sink sink,
                          void *context);

// Sends owed Note Offs until the transport refuses one. Returns the number still owed.
size_t mu_note_guard_flush(mu_note_guard *g, mu_note_guard_sink sink, void *context);

size_t mu_note_guard_owed(const mu_note_guard *g);

// Forgets every owed Note Off, for when the host they were owed to is gone.
void mu_note_guard_clear(mu_note_guard *g);

#ifdef __cplusplus
}
#endif

#endif
