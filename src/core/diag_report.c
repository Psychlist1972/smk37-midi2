// SPDX-License-Identifier: MIT
#include "diag_report.h"

#include "ump_endpoint.h"
#include "ump_message.h"

#define SYSEX7_START    0x1u
#define SYSEX7_CONTINUE 0x2u
#define SYSEX7_END      0x3u

static uint32_t sysex7_packet(uint8_t group, uint32_t status, const uint8_t *bytes, uint32_t count, uint32_t out[2])
{
    uint8_t b[6] = {0, 0, 0, 0, 0, 0};
    for (uint32_t i = 0; i < count && i < 6; i++) {
        b[i] = bytes[i];
    }
    out[0] = ((uint32_t)MU_MT_DATA64 << 28) | ((uint32_t)(group & 0xF) << 24) | (status << 20) | (count << 16) |
             ((uint32_t)b[0] << 8) | b[1];
    out[1] = ((uint32_t)b[2] << 24) | ((uint32_t)b[3] << 16) | ((uint32_t)b[4] << 8) | b[5];
    return 2;
}

static uint16_t clamp_count(uint16_t value)
{
    return value > SMK37_DIAG_COUNT_MAX ? SMK37_DIAG_COUNT_MAX : value;
}

size_t smk37_diag_report(const smk37_diag_info *info, uint8_t group, uint32_t *out, size_t capacity)
{
    if (!info || !out || capacity < SMK37_DIAG_REPORT_WORDS) {
        return 0;
    }
    const uint32_t reason = info->reset_reason;
    const uint32_t uptime = info->uptime_seconds > SMK37_DIAG_UPTIME_MAX ? SMK37_DIAG_UPTIME_MAX : info->uptime_seconds;
    const uint16_t starts = clamp_count(info->usb_starts);
    const uint16_t stops = clamp_count(info->usb_stops);
    const uint8_t bytes[16] = {
        SMK37_DIAG_MANUFACTURER,
        SMK37_DIAG_TAG,
        (uint8_t)((reason >> 14) & 0x7F),
        (uint8_t)((reason >> 7) & 0x7F),
        (uint8_t)(reason & 0x7F),
        (uint8_t)(info->power_reset_source >> 7),
        (uint8_t)(info->power_reset_source & 0x7F),
        (uint8_t)(info->system_reset_source >> 7),
        (uint8_t)(info->system_reset_source & 0x7F),
        (uint8_t)((uptime >> 14) & 0x7F),
        (uint8_t)((uptime >> 7) & 0x7F),
        (uint8_t)(uptime & 0x7F),
        (uint8_t)(starts >> 7),
        (uint8_t)(starts & 0x7F),
        (uint8_t)(stops >> 7),
        (uint8_t)(stops & 0x7F),
    };
    sysex7_packet(group, SYSEX7_START, &bytes[0], 6, &out[0]);
    sysex7_packet(group, SYSEX7_CONTINUE, &bytes[6], 6, &out[2]);
    sysex7_packet(group, SYSEX7_END, &bytes[12], 4, &out[4]);
    return SMK37_DIAG_REPORT_WORDS;
}

int smk37_diag_has_endpoint_info(const uint32_t *words, size_t count)
{
    size_t i = 0;
    while (words && i < count) {
        const uint8_t mt = mu_ump_mt(words[i]);
        const size_t size = mu_ump_words_for_mt(mt);
        if (!size || i + size > count) {
            return 0;
        }
        if (mt == MU_MT_STREAM && mu_stream_status(words[i]) == MU_STREAM_ENDPOINT_INFO) {
            return 1;
        }
        i += size;
    }
    return 0;
}
