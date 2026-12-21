// SPDX-License-Identifier: MIT
#include "wheel_noise.h"

#include "ump_message.h"
#include "ump_sysex7.h"

int smk37_noise_parse_request(uint32_t word0, uint32_t word1, smk37_noise_request *request)
{
    if (mu_ump_mt(word0) != MU_MT_DATA64 || ((word0 >> 20) & 0xF) != MU_SYSEX7_COMPLETE)
    {
        return 0;
    }
    const unsigned count = (word0 >> 16) & 0xF;
    if ((count < 2 || count > 3) && count != 5)
    {
        return 0;
    }
    if (((word0 >> 8) & 0x7F) != SMK37_NOISE_MANUFACTURER || (word0 & 0x7F) != SMK37_NOISE_TAG)
    {
        return 0;
    }
    const unsigned first = (word1 >> 16) & 0x7F;
    const unsigned second = (word1 >> 8) & 0x7F;
    const int pads = count == 5;
    if (pads && (first >= SMK37_NOISE_PADS || second >= SMK37_NOISE_PADS))
    {
        return 0;
    }
    request->seconds = count >= 3 ? (word1 >> 24) & 0x7F : SMK37_NOISE_DEFAULT_SECONDS;
    request->pads = (uint8_t)pads;
    request->first_pad = (uint8_t)(pads ? first : 0);
    request->second_pad = (uint8_t)(pads ? second : 0);
    return 1;
}

void smk37_noise_packer_init(smk37_noise_packer *p, uint8_t group)
{
    p->group = (uint8_t)(group & 0xF);
    p->filled = 0;
    p->sequence = 0;
    p->first = 0;
    p->second = 0;
}

size_t smk37_noise_add(smk37_noise_packer *p, uint16_t first, uint16_t second, uint32_t out[4])
{
    const unsigned shift = 22u - 10u * p->filled;
    p->first |= (uint32_t)(first & 0x3FF) << shift;
    p->second |= (uint32_t)(second & 0x3FF) << shift;
    if (++p->filled < 3)
    {
        return 0;
    }

    mu_m2_control_change(p->group, SMK37_NOISE_CHANNEL, SMK37_NOISE_PITCH_CC, p->first | p->sequence, &out[0]);
    mu_m2_control_change(p->group, SMK37_NOISE_CHANNEL, SMK37_NOISE_MOD_CC, p->second | p->sequence, &out[2]);
    p->sequence = (uint8_t)((p->sequence + 1) & 3);
    p->filled = 0;
    p->first = 0;
    p->second = 0;
    return 4;
}

size_t smk37_noise_started(uint8_t group, const smk37_noise_request *request,
                           uint32_t out[SMK37_NOISE_STARTED_WORDS])
{
    const uint8_t bytes[6] = {
        SMK37_NOISE_MANUFACTURER, SMK37_NOISE_TAG, 0x00,
        (uint8_t)(request->seconds > SMK37_NOISE_MAX_SECONDS ? SMK37_NOISE_MAX_SECONDS : request->seconds),
        (uint8_t)(request->first_pad & 0x7F), (uint8_t)(request->second_pad & 0x7F),
    };
    return mu_sysex7_packets(group, bytes, request->pads ? 6u : 4u, out, SMK37_NOISE_STARTED_WORDS);
}

static void put21(uint8_t *at, uint32_t value)
{
    if (value > SMK37_NOISE_COUNT_MAX)
    {
        value = SMK37_NOISE_COUNT_MAX;
    }
    at[0] = (uint8_t)((value >> 14) & 0x7F);
    at[1] = (uint8_t)((value >> 7) & 0x7F);
    at[2] = (uint8_t)(value & 0x7F);
}

size_t smk37_noise_report(uint8_t group, const smk37_noise_summary *summary, uint32_t out[SMK37_NOISE_REPORT_WORDS])
{
    uint8_t bytes[16] = {SMK37_NOISE_MANUFACTURER, SMK37_NOISE_TAG, 0x01, (uint8_t)(summary->reason & 0x7F)};
    put21(&bytes[4], summary->pairs);
    put21(&bytes[7], summary->lost);
    put21(&bytes[10], summary->unsent);
    put21(&bytes[13], summary->milliseconds);
    return mu_sysex7_packets(group, bytes, sizeof bytes, out, SMK37_NOISE_REPORT_WORDS);
}
