// SPDX-License-Identifier: MIT
// A development report: why the chip last reset and how long it has run since. The firmware sends it after every
// Endpoint Info Notification, so any MIDI monitor that sees discovery also sees it.
//
// It is one System Exclusive message under the non-commercial ID 0x7D, sent as three Data 64 packets:
//   F0 7D 52 <reason: 3 bytes> <power reset source: 2 bytes> <system reset source: 2 bytes> <uptime: 3 bytes>
//   <USB starts: 2 bytes> <USB stops: 2 bytes> F7
// Every multi-byte field is split into 7-bit groups, most significant group first. A USB start is the cable check
// seeing a host; a stop is it deciding the host has gone, which takes the keyboard off the bus.
#ifndef SMK37_DIAG_REPORT_H
#define SMK37_DIAG_REPORT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SMK37_DIAG_MANUFACTURER 0x7D
#define SMK37_DIAG_TAG          0x52   // 'R', for reset report
#define SMK37_DIAG_REPORT_WORDS 6
#define SMK37_DIAG_UPTIME_MAX   0x1FFFFFu   // 21 bits of seconds, a little over 24 days
#define SMK37_DIAG_COUNT_MAX    0x3FFFu     // 14 bits

typedef struct
{
    uint16_t reset_reason;          // The JieLi SDK's reset reason bits (enum sys_reset_type)
    uint8_t power_reset_source;     // The PMU's raw reset source register
    uint8_t system_reset_source;    // The low byte of the system's raw reset source register
    uint32_t uptime_seconds;        // Clamped to SMK37_DIAG_UPTIME_MAX
    uint16_t usb_starts;            // Clamped to SMK37_DIAG_COUNT_MAX
    uint16_t usb_stops;             // Clamped to SMK37_DIAG_COUNT_MAX
} smk37_diag_info;

// Writes the report's three packets to out. Returns the word count, or 0 when capacity is too small.
size_t smk37_diag_report(const smk37_diag_info *info, uint8_t group, uint32_t *out, size_t capacity);

// 1 when words, a run of whole UMP messages, holds an Endpoint Info Notification.
int smk37_diag_has_endpoint_info(const uint32_t *words, size_t count);

#ifdef __cplusplus
}
#endif

#endif
