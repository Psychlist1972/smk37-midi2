// SPDX-License-Identifier: MIT
// Bit scaling between sensor resolution and MIDI value resolution. Portable C99, no allocation.
#ifndef MU_VALUE_SCALE_H
#define MU_VALUE_SCALE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Min-Center-Max upscaling from M2-104-UM appendix D.1.3. Requires 1 < src_bits < dst_bits <= 32.
// Values up to the center are shifted; values above the center repeat the lower bits so the maximum
// input lands exactly on the maximum output.
uint32_t mu_scale_up(uint32_t src_value, uint8_t src_bits, uint8_t dst_bits);

// Plain right shift to a lower resolution. Requires dst_bits < src_bits.
uint32_t mu_scale_down(uint32_t src_value, uint8_t src_bits, uint8_t dst_bits);

// Scales between any two widths: up uses mu_scale_up, down uses mu_scale_down, equal returns the input.
uint32_t mu_scale(uint32_t src_value, uint8_t src_bits, uint8_t dst_bits);

// Same as mu_scale_down for MIDI 1.0 data bytes, but never returns 0, which a MIDI 1.0 Note On would
// read as a Note Off.
uint8_t mu_velocity_to_7_nonzero(uint32_t src_value, uint8_t src_bits);

#ifdef __cplusplus
}
#endif

#endif
