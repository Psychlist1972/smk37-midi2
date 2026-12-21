// SPDX-License-Identifier: MIT
// The load report: how much processor time the keyboard's own interrupts and tasks take, how often the scan runs,
// and the clocks the firmware found at start-up, including what it measured for the pad lights. It is for
// development. The host asks, and the keyboard answers on the keyboard's group.
//
// The request is one System Exclusive message under the non-commercial ID 0x7D:
//   F0 7D 4C F7
// As one UMP packet on group 1: 0x30027D4C 0x00000000.
//
// The reply, also under 0x7D 0x4C:
//   F0 7D 4C 01 <value: 5> ... F7
// with SMK37_LOAD_FIELDS values in the order of the enum below. Each is 32 bits, sent as five 7-bit groups, most
// significant first, so the first group holds only the top 4 bits. Times and counts cover the window since the
// previous report, or since power-on for the first. A peak is the longest single run in that window. Totals are in
// microseconds and peaks in nanoseconds; a value too big for 32 bits is sent as 0xFFFFFFFF. Interrupt time is
// measured from entry to exit, so the soft interrupt's time includes the scan and ADC interrupts that interrupted
// it; that part is also counted on its own, as nested time. A task's time runs from each wake to its next wait, so
// it includes any interrupts that ran meanwhile on its core.
#ifndef SMK37_LOAD_REPORT_H
#define SMK37_LOAD_REPORT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SMK37_LOAD_MANUFACTURER 0x7D
#define SMK37_LOAD_TAG          0x4C   // 'L', for load

enum
{
    SMK37_LOAD_WINDOW_MS,
    SMK37_LOAD_SCAN_US,            // the scan interrupt: one per scan line, 16 per pass of the key matrix
    SMK37_LOAD_SCAN_PEAK_NS,
    SMK37_LOAD_SCAN_COUNT,
    SMK37_LOAD_ADC_US,             // the ADC interrupt: one per pad, wheel, fader or pedal reading
    SMK37_LOAD_ADC_PEAK_NS,
    SMK37_LOAD_ADC_COUNT,
    SMK37_LOAD_SOFT_US,            // the soft interrupt: one per pass of the key matrix
    SMK37_LOAD_SOFT_PEAK_NS,
    SMK37_LOAD_SOFT_COUNT,
    SMK37_LOAD_NESTED_US,          // scan and ADC interrupt time inside the soft interrupt
    SMK37_LOAD_CONTROL_US,         // the control task, which turns the scan's events into MIDI
    SMK37_LOAD_CONTROL_PEAK_NS,
    SMK37_LOAD_DISPLAY_US,         // the display task, which also drives the pad lights
    SMK37_LOAD_DISPLAY_PEAK_NS,
    SMK37_LOAD_LIGHT_FRAMES,       // frames sent to the pad lights
    SMK37_LOAD_SYS_KHZ,            // the processor's clock
    SMK37_LOAD_TIMER_KHZ,          // the clock the times are counted in; 0 when the timer couldn't be had, and then
                                   // the times mean nothing
    SMK37_LOAD_SPI_MEASURED_KHZ,   // the SPI port's clock as measured against the timer at start-up
    SMK37_LOAD_SPI_KHZ,            // the SPI port's clock the pad lights were set up for: the measured one, or the
                                   // SDK clock it matched
    SMK37_LOAD_LIGHT_BAUD,         // the SPI port's divider for the pad lights
    SMK37_LOAD_LIGHT_BIT_NS,       // one SPI bit at that divider; 0 when the pad lights are off because no divider fit
    // Bluetooth sending, in the window. All 0 in an image without Bluetooth, or when nothing was sent.
    SMK37_LOAD_BLE_NOTIFICATIONS,  // notifications handed to the Bluetooth stack
    SMK37_LOAD_BLE_CLOCKS,         // of those, the ones that started with a JR Clock
    SMK37_LOAD_BLE_STAMPED,        // of those, the ones that carried a message with a JR Timestamp
    SMK37_LOAD_BLE_WAIT_US,        // for each stamped one, from its oldest message's JR Timestamp to the hand-over
    SMK37_LOAD_BLE_WAIT_PEAK_US,
    SMK37_LOAD_BLE_BLOCKED,        // times the stack turned a notification away as full or busy (it is offered again)
    SMK37_LOAD_BLE_BACKLOG_PEAK,   // the most bytes already waiting in the stack's buffer at a hand-over
    SMK37_LOAD_BLE_INTERVAL_US,    // the connection interval at the report; 0 when not connected
    SMK37_LOAD_BLE_HELD,           // notifications held back while the stack's buffer drained, so messages could gather
    SMK37_LOAD_BLE_PAYLOAD,        // the most bytes one notification carries, as negotiated; 0 when not connected
    SMK37_LOAD_BLE_TX_LEVEL,       // LE transmit power level in use, 0 to 11
    SMK37_LOAD_BLE_TX_CONFIGURED,  // the level the keyboard's configuration gives; all ones when it gives none
    SMK37_LOAD_FIELDS
};

#define SMK37_LOAD_REPORT_BYTES (3u + 5u * SMK37_LOAD_FIELDS)
#define SMK37_LOAD_REPORT_WORDS (2u * ((SMK37_LOAD_REPORT_BYTES + 5u) / 6u))

// Returns 1 when one SysEx7 packet is the request.
int smk37_load_parse_request(uint32_t word0, uint32_t word1);

// Writes the reply on group. Returns the word count, SMK37_LOAD_REPORT_WORDS, or 0 when out is too small.
size_t smk37_load_report(uint8_t group, const uint32_t values[SMK37_LOAD_FIELDS], uint32_t *out, size_t capacity);

#ifdef __cplusplus
}
#endif

#endif
