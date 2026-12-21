// SPDX-License-Identifier: MIT
#include "value_scale.h"

uint32_t mu_scale_up(uint32_t src_value, uint8_t src_bits, uint8_t dst_bits)
{
    if (src_bits < 2 || dst_bits > 32 || src_bits >= dst_bits)
    {
        return src_value;
    }

    const uint8_t scale_bits = (uint8_t)(dst_bits - src_bits);
    const uint32_t src_center = (uint32_t)1 << (src_bits - 1);
    const uint32_t bit_shifted = src_value << scale_bits;

    if (src_value <= src_center)
    {
        return bit_shifted;
    }

    const uint8_t repeat_bits = (uint8_t)(src_bits - 1);
    const uint32_t repeat_mask = ((uint32_t)1 << repeat_bits) - 1;
    uint32_t repeat_value = src_value & repeat_mask;
    uint32_t result = bit_shifted;

    if (scale_bits > repeat_bits)
    {
        repeat_value <<= (scale_bits - repeat_bits);
    }
    else
    {
        repeat_value >>= (repeat_bits - scale_bits);
    }

    while (repeat_value != 0)
    {
        result |= repeat_value;
        repeat_value >>= repeat_bits;
    }

    return result;
}

uint32_t mu_scale_down(uint32_t src_value, uint8_t src_bits, uint8_t dst_bits)
{
    if (dst_bits >= src_bits || src_bits > 32)
    {
        return src_value;
    }

    return src_value >> (src_bits - dst_bits);
}

uint32_t mu_scale(uint32_t src_value, uint8_t src_bits, uint8_t dst_bits)
{
    if (src_bits == dst_bits)
    {
        return src_value;
    }

    return (src_bits < dst_bits) ? mu_scale_up(src_value, src_bits, dst_bits)
                                 : mu_scale_down(src_value, src_bits, dst_bits);
}

uint8_t mu_velocity_to_7_nonzero(uint32_t src_value, uint8_t src_bits)
{
    const uint32_t v = mu_scale(src_value, src_bits, 7);
    return (uint8_t)(v == 0 ? 1 : v);
}
