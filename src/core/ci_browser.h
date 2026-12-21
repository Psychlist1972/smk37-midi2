// SPDX-License-Identifier: MIT
// Steps through a synth's programs with two buttons, by name, using MIDI Capability Inquiry (MIDI-CI 1.2, M2-101-UM)
// and Property Exchange (M2-103-UM). The keyboard is the Initiator: it sends Discovery on its own group, picks the first
// device that answers with Property Exchange, and reads that device's ProgramList resource (M2-107-UM) a page at a time.
// The buttons then move through the list, and a Program Change with its bank goes out once they have been left alone
// for a moment, so stepping past ten programs doesn't make the synth load ten.
//
// It also answers MIDI-CI as a Responder with nothing to offer: Discovery gets a reply, and any other inquiry sent to
// this keyboard gets a NAK, so a host app never waits out a timeout on it.
//
// MIDI-CI messages here are the bytes of a SysEx7 message without F0 and F7, so the first byte is 7E.
// Portable C99, no allocation. Times are in milliseconds from any free-running clock; they may wrap.
#ifndef SMK37_CI_BROWSER_H
#define SMK37_CI_BROWSER_H

#include <stddef.h>
#include <stdint.h>

#include "ump_sysex7.h"

#ifdef __cplusplus
extern "C" {
#endif

// The largest MIDI-CI message read, and what Discovery says this keyboard can receive. Windows' General MIDI Synth
// sends Property Exchange replies in chunks of this size whatever an Initiator declares.
#define SMK37_CI_SYSEX_BYTES    512u
#define SMK37_CI_MAX_PROGRAMS   256u
// A title is kept to 40 characters: two lines of the display.
#define SMK37_CI_TITLE_BYTES    41u
#define SMK37_CI_STATUS_BYTES   21u
// Programs asked for in one Property Exchange request, and room for the reply's body, whatever its chunks.
#define SMK37_CI_PAGE_ENTRIES   32u
#define SMK37_CI_PAGE_BYTES     16384u
// The most words any one call writes.
#define SMK37_CI_OUT_WORDS      48u

// How long to wait, in milliseconds.
#define SMK37_CI_DISCOVERY_MS   2000u   // for a device with Property Exchange to answer Discovery
#define SMK37_CI_REPLY_MS       3000u   // for each chunk of a reply
#define SMK37_CI_ATTEMPTS       3u      // tries at each page before giving up
#define SMK37_CI_CHANGE_MS      400u    // after the last step, before the Program Change goes out
#define SMK37_CI_REPEAT_MS      450u    // a button held this long starts stepping by itself
#define SMK37_CI_REPEAT_EVERY_MS 90u

typedef enum
{
    SMK37_CI_IDLE = 0,      // Nothing asked yet. The display shows nothing for the browser.
    SMK37_CI_DISCOVERING,   // Discovery sent; waiting for a device with Property Exchange.
    SMK37_CI_LOADING,       // Reading the program list.
    SMK37_CI_READY,         // The buttons step through the list.
    SMK37_CI_NO_DEVICE,     // No device with Property Exchange answered.
    SMK37_CI_FAILED,        // A device answered, but its program list couldn't be read.
} smk37_ci_state;

// What this keyboard says it is in Discovery and in its Discovery Reply. The same as its UMP Device Identity.
typedef struct
{
    uint8_t manufacturer[3];
    uint16_t family;
    uint16_t model;
    uint8_t version[4];
    uint8_t function_block;
} smk37_ci_identity;

typedef struct
{
    char title[SMK37_CI_TITLE_BYTES];
    uint8_t bank_msb;
    uint8_t bank_lsb;
    uint8_t program;
} smk37_ci_program;

typedef struct
{
    // Configuration.
    uint8_t group;          // The keyboard's group: MIDI-CI goes out and comes back here, and so do Program Changes.
    uint8_t channel;        // Program Changes go to this channel.
    uint8_t protocol;       // MU_PROTOCOL_MIDI1 or MU_PROTOCOL_MIDI2, for the Program Change.
    smk37_ci_identity identity;
    uint32_t muid;          // This keyboard's MUID. A new one is drawn if another device takes it.
    uint32_t random;

    // The conversation.
    uint8_t state;
    uint8_t request_id;
    uint8_t attempts;
    uint8_t total_known;
    uint8_t discarding;     // 1 while the rest of a damaged reply goes by, before the page is asked for again.
    uint16_t reply_status;  // The status the device's reply header gave, for the display when it isn't 200.
    uint32_t device_muid;
    uint32_t deadline_ms;
    uint16_t total;         // totalCount from the device, when it gave one.
    uint16_t offset;        // Where the page being read starts.
    uint16_t pages;
    uint16_t next_chunk;
    size_t body_length;
    mu_sysex7_reader reader;
    uint8_t message[SMK37_CI_SYSEX_BYTES];
    char body[SMK37_CI_PAGE_BYTES];

    // The list.
    smk37_ci_program programs[SMK37_CI_MAX_PROGRAMS];
    uint16_t count;
    uint16_t position;
    int8_t held;            // -1 or +1 while a button is held in the ready state.
    uint8_t change_due;
    uint32_t repeat_ms;
    uint32_t change_ms;

    // Changes whenever smk37_ci_describe would say something different.
    uint32_t revision;

    // For a debugger.
    uint32_t retries;
    uint32_t bad_replies;
} smk37_ci_browser;

// seed picks the first MUID. Any value works; one that differs from one power-on to the next is best, as MIDI-CI asks
// for a new MUID each time.
void smk37_ci_init(smk37_ci_browser *b, uint8_t group, uint8_t channel, uint8_t protocol,
                   const smk37_ci_identity *identity, uint32_t seed);

// The host went away or changed protocol: forget the device and its list, and start over at the next press.
void smk37_ci_reset(smk37_ci_browser *b, uint8_t protocol);

// A UMP from the host. Only SysEx7 on the browser's group is read; anything else is ignored. Returns the words of a
// reply or of the next request, to send on.
size_t smk37_ci_receive(smk37_ci_browser *b, uint32_t word0, uint32_t word1, uint32_t now_ms,
                        uint32_t *out, size_t capacity);

// A browse button went down or up. direction is -1 for back and +1 for forward. A press before the list is ready
// starts reading it; once it's ready, a press steps through it, and holding the button keeps stepping.
size_t smk37_ci_button(smk37_ci_browser *b, int direction, int down, uint32_t now_ms, uint32_t *out, size_t capacity);

// Call often, every 10 ms or so: timeouts, retries, a held button, and the Program Change after a pause.
size_t smk37_ci_tick(smk37_ci_browser *b, uint32_t now_ms, uint32_t *out, size_t capacity);

// What the display shows: a status line such as "12 of 226", and the program's title. Both are empty in the idle
// state, and the title is empty until the list is ready.
void smk37_ci_describe(const smk37_ci_browser *b, char status[SMK37_CI_STATUS_BYTES], char title[SMK37_CI_TITLE_BYTES]);

// Splits text into two lines of at most width characters, at a space when there is one. What doesn't fit is dropped.
// line1 and line2 need width + 1 bytes each.
void smk37_ci_wrap(const char *text, size_t width, char *line1, char *line2);

#ifdef __cplusplus
}
#endif

#endif
