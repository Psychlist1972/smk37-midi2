// SPDX-License-Identifier: MIT
// The raw sample stream, for measuring noise: the two wheels, or any two pads. It is off until the host asks for it,
// then runs for a set number of seconds alongside the normal mapping.
//
// The request is one System Exclusive message under the non-commercial ID 0x7D:
//   F0 7D 4E [seconds] F7              the wheels. seconds 1 to 127 starts a run (30 when left out); 0 stops a run.
//   F0 7D 4E seconds pad pad F7        two pads instead, numbered 0 to 15: pad n plays note 36 + n. They may be the
//                                      same pad.
// As one UMP packet on group 1: 0x30037D4E 0x1E000000 asks for 30 seconds of the wheels, and 0x30057D4E 0x14000800
// for 20 seconds of pads 0 and 8.
//
// While it runs, every three samples go out as one MIDI 2.0 Control Change on channel 16: controller 112 for the pitch
// wheel or the first pad, and 113 for the modulation wheel or the second pad. The value holds the three 10-bit
// samples, oldest first, in bits 31..22, 21..12 and 11..2, and a 2-bit count in bits 1..0 that steps by one per
// message, so a lost message shows. Each 112 message is followed by the 113 message for the same three ADC cycles.
//
// Replies, also under 0x7D 0x4E:
//   F0 7D 4E 00 <seconds> [pad pad] F7                                the run has started; the pads when it streams pads
//   F0 7D 4E 01 <reason> <pairs: 3> <lost: 3> <unsent: 3> <ms: 3> F7  the run has ended
// pairs is the ADC cycles sampled, lost the cycles that did not fit in the firmware's buffer, unsent the messages the
// USB queue refused, and ms the run's length. Each count is 21 bits, sent as 7-bit groups, most significant first.
#ifndef SMK37_WHEEL_NOISE_H
#define SMK37_WHEEL_NOISE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SMK37_NOISE_MANUFACTURER    0x7D
#define SMK37_NOISE_TAG             0x4E   // 'N', for noise
#define SMK37_NOISE_CHANNEL         15     // channel 16
#define SMK37_NOISE_PITCH_CC        112    // the pitch wheel, or the first pad
#define SMK37_NOISE_MOD_CC          113    // the modulation wheel, or the second pad
#define SMK37_NOISE_PADS            16     // pads 0 to 15
#define SMK37_NOISE_DEFAULT_SECONDS 30
#define SMK37_NOISE_MAX_SECONDS     127
#define SMK37_NOISE_COUNT_MAX       0x1FFFFFu
#define SMK37_NOISE_STARTED_WORDS   2
#define SMK37_NOISE_REPORT_WORDS    6

// Why a run ended.
enum
{
    SMK37_NOISE_FINISHED = 1,   // the seconds asked for have passed
    SMK37_NOISE_STOPPED = 2,    // the host asked it to stop
    SMK37_NOISE_HOST_GONE = 3,  // the host went away, or chose the MIDI 1.0 Protocol, during the run
    SMK37_NOISE_REFUSED = 4,    // the host uses the MIDI 1.0 Protocol, which has no 32-bit controllers
};

// What a request asks for.
typedef struct
{
    unsigned seconds;       // 0 stops a run
    uint8_t pads;           // 1 when the run streams two pads rather than the wheels
    uint8_t first_pad;      // 0 to 15 when pads is 1, otherwise 0
    uint8_t second_pad;
} smk37_noise_request;

// Reads a request from one SysEx7 packet. Returns 1 and fills *request when it is one; 0 otherwise, including a
// request for a pad that doesn't exist.
int smk37_noise_parse_request(uint32_t word0, uint32_t word1, smk37_noise_request *request);

typedef struct
{
    uint8_t group;
    uint8_t filled;     // samples of each source held, 0 to 2
    uint8_t sequence;   // the 2-bit count for the next message
    uint32_t first;     // the pitch wheel or the first pad
    uint32_t second;    // the modulation wheel or the second pad
} smk37_noise_packer;

void smk37_noise_packer_init(smk37_noise_packer *p, uint8_t group);

// Adds one ADC cycle's samples. Every third call writes the two Control Changes (4 words) and returns 4; the others
// return 0. Samples are masked to 10 bits.
size_t smk37_noise_add(smk37_noise_packer *p, uint16_t first, uint16_t second, uint32_t out[4]);

typedef struct
{
    uint8_t reason;           // SMK37_NOISE_FINISHED and so on
    uint32_t pairs;
    uint32_t lost;
    uint32_t unsent;
    uint32_t milliseconds;
} smk37_noise_summary;

size_t smk37_noise_started(uint8_t group, const smk37_noise_request *request,
                           uint32_t out[SMK37_NOISE_STARTED_WORDS]);
size_t smk37_noise_report(uint8_t group, const smk37_noise_summary *summary, uint32_t out[SMK37_NOISE_REPORT_WORDS]);

#ifdef __cplusplus
}
#endif

#endif
