// SPDX-License-Identifier: MIT
#include "ump_queue.h"

#include "ump_message.h"

void mu_ump_queue_init(mu_ump_queue *q, uint32_t *storage, size_t capacity)
{
    q->words = storage;
    q->capacity = capacity;
    q->head = 0;
    q->count = 0;
    q->dropped = 0;
}

void mu_ump_queue_clear(mu_ump_queue *q)
{
    q->head = 0;
    q->count = 0;
}

size_t mu_ump_queue_size(const mu_ump_queue *q)
{
    return q->count;
}

size_t mu_ump_queue_push(mu_ump_queue *q, const uint32_t *words, size_t count)
{
    size_t accepted = 0;

    while (accepted < count)
    {
        size_t n = mu_ump_words_for_mt(mu_ump_mt(words[accepted]));
        if (n == 0 || accepted + n > count || q->capacity - q->count < n)
        {
            // Everything from here on is refused, so what is kept stays in order.
            uint32_t refused = 0;
            size_t i = accepted;
            while (i < count)
            {
                size_t step = mu_ump_words_for_mt(mu_ump_mt(words[i]));
                i += step == 0 ? 1 : step;
                refused++;
            }
            q->dropped += refused;
            return accepted;
        }

        for (size_t i = 0; i < n; i++)
        {
            q->words[(q->head + q->count + i) % q->capacity] = words[accepted + i];
        }
        q->count += n;
        accepted += n;
    }

    return accepted;
}

size_t mu_ump_queue_pop(mu_ump_queue *q, uint32_t *out, size_t max_words)
{
    size_t copied = 0;

    while (q->count > 0)
    {
        size_t n = mu_ump_words_for_mt(mu_ump_mt(q->words[q->head]));
        if (n == 0 || n > q->count)
        {
            // Cannot happen for what push accepted. Drop the rest rather than loop on it.
            q->head = 0;
            q->count = 0;
            q->dropped++;
            break;
        }
        if (copied + n > max_words)
        {
            break;
        }

        for (size_t i = 0; i < n; i++)
        {
            out[copied + i] = q->words[(q->head + i) % q->capacity];
        }
        q->head = (q->head + n) % q->capacity;
        q->count -= n;
        copied += n;
    }

    return copied;
}

size_t mu_ump_queue_pop_one(mu_ump_queue *q, uint32_t out[4])
{
    if (q->count == 0)
    {
        return 0;
    }

    const size_t n = mu_ump_words_for_mt(mu_ump_mt(q->words[q->head]));
    if (n == 0 || n > q->count)
    {
        q->head = 0;
        q->count = 0;
        q->dropped++;
        return 0;
    }

    for (size_t i = 0; i < n; i++)
    {
        out[i] = q->words[(q->head + i) % q->capacity];
    }
    q->head = (q->head + n) % q->capacity;
    q->count -= n;
    return n;
}
