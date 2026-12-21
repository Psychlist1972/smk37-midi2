// SPDX-License-Identifier: MIT
// A first-in, first-out queue of whole UMP messages, stored in a buffer the caller supplies. Messages are never
// split: a message goes in whole or not at all, and comes out whole. Not thread safe: the caller locks.
// Portable C99, no allocation.
#ifndef MU_UMP_QUEUE_H
#define MU_UMP_QUEUE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
    uint32_t *words;      // storage, capacity words
    size_t capacity;
    size_t head;          // index of the oldest word
    size_t count;         // words stored
    uint32_t dropped;     // messages refused (queue full, or not a whole message)
} mu_ump_queue;

void mu_ump_queue_init(mu_ump_queue *q, uint32_t *storage, size_t capacity);

// Adds the messages in words, in order. Stops at the first message that is incomplete, has an unknown size, or does
// not fit, and counts it and every message after it in dropped, so the order of what is kept never changes.
// Returns the number of words accepted.
size_t mu_ump_queue_push(mu_ump_queue *q, const uint32_t *words, size_t count);

// Copies whole messages from the front into out, as many as fit in max_words. Returns the number of words copied.
size_t mu_ump_queue_pop(mu_ump_queue *q, uint32_t *out, size_t max_words);

// Copies the first message (1 to 4 words) into out and removes it. Returns its word count, or 0 when the queue is empty.
size_t mu_ump_queue_pop_one(mu_ump_queue *q, uint32_t out[4]);

size_t mu_ump_queue_size(const mu_ump_queue *q);

void mu_ump_queue_clear(mu_ump_queue *q);

#ifdef __cplusplus
}
#endif

#endif
