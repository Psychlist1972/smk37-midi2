// SPDX-License-Identifier: MIT
#include "usb_midi1_events.h"

size_t mu_usb_midi1_event_from_ump(uint32_t word0, uint8_t out[4])
{
    // Message Type 0x2 carries MIDI 1.0 Channel Voice messages. Message Type 0x1 carries System Common and System
    // Real Time messages (M2-104 Appendix F).
    const uint32_t message_type = word0 >> 28;
    if (message_type != 0x1u && message_type != 0x2u)
    {
        return 0;
    }

    const uint8_t cable = (uint8_t)((word0 >> 24) & 0xFu);
    const uint8_t status = (uint8_t)((word0 >> 16) & 0xFFu);
    const uint8_t data1 = (uint8_t)((word0 >> 8) & 0x7Fu);
    const uint8_t data2 = (uint8_t)(word0 & 0x7Fu);
    uint8_t code;
    uint8_t second = data1;
    uint8_t third = data2;

    if (status < 0x80u || (message_type == 0x2u) != (status < 0xF0u))
    {
        return 0;
    }

    if (status < 0xF0u)
    {
        // Channel Voice: the code index number is the status nibble. Program Change and Channel Pressure have one
        // data byte.
        code = (uint8_t)(status >> 4);
        if (code == 0xCu || code == 0xDu)
        {
            third = 0;
        }
    }
    else
    {
        switch (status)
        {
        case 0xF1u:  // MIDI Time Code Quarter Frame
        case 0xF3u:  // Song Select
            code = 0x2u;
            third = 0;
            break;
        case 0xF2u:  // Song Position Pointer
            code = 0x3u;
            break;
        case 0xF6u:  // Tune Request
            code = 0x5u;
            second = 0;
            third = 0;
            break;
        case 0xF8u:  // Timing Clock
        case 0xFAu:  // Start
        case 0xFBu:  // Continue
        case 0xFCu:  // Stop
        case 0xFEu:  // Active Sensing
        case 0xFFu:  // Reset
            code = 0xFu;
            second = 0;
            third = 0;
            break;
        default:
            return 0;
        }
    }

    out[0] = (uint8_t)((cable << 4) | code);
    out[1] = status;
    out[2] = second;
    out[3] = third;
    return 4;
}
