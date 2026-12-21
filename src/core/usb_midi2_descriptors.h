// SPDX-License-Identifier: MIT
// USB MIDI 2.0 class descriptors (USB Device Class Definition for MIDI Devices v2.0, appendix B).
// The MIDIStreaming interface has two alternate settings: 0 is USB MIDI 1.0 (one cable) and 1 is USB MIDI 2.0
// (UMP, with Group Terminal Blocks served by a class GET_DESCRIPTOR request). Portable C99, no allocation.
#ifndef MU_USB_MIDI2_DESCRIPTORS_H
#define MU_USB_MIDI2_DESCRIPTORS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// bGrpTrmBlkType. As for function blocks, the direction is the block's own: an input-only block receives messages and
// an output-only block sends them. Each endpoint lists the blocks that use it.
enum
{
    MU_GTB_BIDIRECTIONAL = 0x00,
    MU_GTB_INPUT_ONLY = 0x01,   // the block receives: host to device, listed on the OUT endpoint only
    MU_GTB_OUTPUT_ONLY = 0x02,  // the block sends: device to host, listed on the IN endpoint only
};

// bMIDIProtocol (default protocol of the block)
enum
{
    MU_GTB_PROTOCOL_UNKNOWN = 0x00,
    MU_GTB_PROTOCOL_MIDI1_UMP64 = 0x01,
    MU_GTB_PROTOCOL_MIDI1_UMP64_JR = 0x02,
    MU_GTB_PROTOCOL_MIDI1_UMP128 = 0x03,
    MU_GTB_PROTOCOL_MIDI1_UMP128_JR = 0x04,
    MU_GTB_PROTOCOL_MIDI2 = 0x11,
    MU_GTB_PROTOCOL_MIDI2_JR = 0x12,
};

#define MU_USB_MAX_GROUP_TERMINAL_BLOCKS 8

typedef struct
{
    uint8_t id;            // bGrpTrmBlkID, 1 to 255
    uint8_t type;          // MU_GTB_*
    uint8_t first_group;   // nGroupTrm: 0 to 15 (UMP Group 1 to 16)
    uint8_t group_count;   // nNumGroupTrm: 1 to 16
    uint8_t name_string;   // iBlockItem, 0 for none
    uint8_t protocol;      // MU_GTB_PROTOCOL_*
    uint16_t max_input_bandwidth;   // units of 4 KB per second, 0 for unknown
    uint16_t max_output_bandwidth;  // units of 4 KB per second, 0 for unknown
} mu_group_terminal_block;

typedef struct
{
    uint8_t audio_control_interface;  // interface number of the AudioControl interface, usually 0
    uint8_t midi_streaming_interface; // interface number of the MIDIStreaming interface, usually 1
    uint8_t interface_string;         // iInterface for both alternate settings, 0 for none
    uint8_t out_endpoint;             // bEndpointAddress, host to device, for example 0x01
    uint8_t in_endpoint;              // bEndpointAddress, device to host, for example 0x81
    uint16_t max_packet_size;         // 64 at full speed, 512 at high speed
    uint8_t block_count;
    mu_group_terminal_block blocks[MU_USB_MAX_GROUP_TERMINAL_BLOCKS];
} mu_usb_midi2_params;

// Writes the AudioControl interface (only a header), then MIDIStreaming alternate setting 0 (USB MIDI 1.0)
// and alternate setting 1 (USB MIDI 2.0). These bytes follow a configuration descriptor. Returns the byte
// count, or 0 if the parameters are invalid or the buffer is too small.
size_t mu_usb_build_interfaces(const mu_usb_midi2_params *params, uint8_t *out, size_t capacity);

// Writes a 9-byte configuration descriptor followed by the interfaces above, with wTotalLength filled in.
// attributes is bmAttributes (0x80 bus powered, 0xC0 self powered); max_power is in units of 2 mA.
size_t mu_usb_build_configuration(const mu_usb_midi2_params *params, uint8_t configuration_value,
                                  uint8_t attributes, uint8_t max_power, uint8_t *out, size_t capacity);

// Writes the Group Terminal Block header descriptor and all block descriptors for the alternate setting
// (the data returned for GET_DESCRIPTOR with type 0x26). The result is cut to requested_length bytes, as a
// host asks for the 5-byte header first to learn the total. Returns the byte count written, or 0 for an
// unknown alternate setting (only alternate setting 1 has blocks) or invalid parameters.
size_t mu_usb_build_group_terminal_blocks(const mu_usb_midi2_params *params, uint8_t alternate_setting,
                                          uint16_t requested_length, uint8_t *out, size_t capacity);

// Full size of the Group Terminal Block set (header plus blocks), or 0 for invalid parameters.
size_t mu_usb_group_terminal_blocks_size(const mu_usb_midi2_params *params);

// Splits UMP words into the 4-byte-per-word, least significant byte first form used on the USB bulk
// endpoints. Returns the byte count.
size_t mu_usb_pack_ump(const uint32_t *words, size_t word_count, uint8_t *out);

// The reverse. byte_count must be a multiple of 4. Returns the word count.
size_t mu_usb_unpack_ump(const uint8_t *bytes, size_t byte_count, uint32_t *out_words);

#ifdef __cplusplus
}
#endif

#endif
