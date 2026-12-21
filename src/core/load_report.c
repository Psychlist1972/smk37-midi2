// SPDX-License-Identifier: MIT
#include "load_report.h"

#include "ump_message.h"
#include "ump_sysex7.h"

int smk37_load_parse_request(uint32_t word0, uint32_t word1)
{
    (void)word1;
    return mu_ump_mt(word0) == MU_MT_DATA64 && ((word0 >> 20) & 0xF) == MU_SYSEX7_COMPLETE &&
           ((word0 >> 16) & 0xF) == 2 && ((word0 >> 8) & 0x7F) == SMK37_LOAD_MANUFACTURER &&
           (word0 & 0x7F) == SMK37_LOAD_TAG;
}

size_t smk37_load_report(uint8_t group, const uint32_t values[SMK37_LOAD_FIELDS], uint32_t *out, size_t capacity)
{
    uint8_t bytes[SMK37_LOAD_REPORT_BYTES] = {SMK37_LOAD_MANUFACTURER, SMK37_LOAD_TAG, 0x01};
    uint8_t *at = &bytes[3];

    for (unsigned i = 0; i < SMK37_LOAD_FIELDS; i++)
    {
        const uint32_t value = values[i];
        *at++ = (uint8_t)(value >> 28);
        *at++ = (uint8_t)((value >> 21) & 0x7F);
        *at++ = (uint8_t)((value >> 14) & 0x7F);
        *at++ = (uint8_t)((value >> 7) & 0x7F);
        *at++ = (uint8_t)(value & 0x7F);
    }
    return mu_sysex7_packets(group, bytes, sizeof bytes, out, capacity);
}
