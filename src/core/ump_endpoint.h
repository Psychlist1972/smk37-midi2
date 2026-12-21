// SPDX-License-Identifier: MIT
// UMP Endpoint: answers UMP Stream messages (Endpoint Discovery, Stream Configuration Request and Function
// Block Discovery) as described in M2-104-UM v1.1.2 section 7.1. Portable C99, no allocation.
// Words in and out are UMP words in bit order; the transport handles byte order.
#ifndef MU_UMP_ENDPOINT_H
#define MU_UMP_ENDPOINT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MU_MAX_FUNCTION_BLOCKS 4
#define MU_ENDPOINT_NAME_MAX 98
#define MU_PRODUCT_INSTANCE_ID_MAX 42
#define MU_FUNCTION_BLOCK_NAME_MAX 91

// Stream message status values (message type 0xF).
enum
{
    MU_STREAM_ENDPOINT_DISCOVERY = 0x00,
    MU_STREAM_ENDPOINT_INFO = 0x01,
    MU_STREAM_DEVICE_IDENTITY = 0x02,
    MU_STREAM_ENDPOINT_NAME = 0x03,
    MU_STREAM_PRODUCT_INSTANCE_ID = 0x04,
    MU_STREAM_CONFIG_REQUEST = 0x05,
    MU_STREAM_CONFIG_NOTIFICATION = 0x06,
    MU_STREAM_FUNCTION_BLOCK_DISCOVERY = 0x10,
    MU_STREAM_FUNCTION_BLOCK_INFO = 0x11,
    MU_STREAM_FUNCTION_BLOCK_NAME = 0x12,
};

// Endpoint Discovery filter bits.
enum
{
    MU_FILTER_ENDPOINT_INFO = 0x01,
    MU_FILTER_DEVICE_IDENTITY = 0x02,
    MU_FILTER_ENDPOINT_NAME = 0x04,
    MU_FILTER_PRODUCT_INSTANCE_ID = 0x08,
    MU_FILTER_STREAM_CONFIG = 0x10,
};

// Function Block Discovery filter bits.
enum
{
    MU_FB_FILTER_INFO = 0x01,
    MU_FB_FILTER_NAME = 0x02,
};

// Function Block direction field.
enum
{
    MU_FB_DIRECTION_INPUT = 0x1,
    MU_FB_DIRECTION_OUTPUT = 0x2,
    MU_FB_DIRECTION_BIDIRECTIONAL = 0x3,
};

// Function Block user interface hint field.
enum
{
    MU_FB_HINT_UNKNOWN = 0x0,
    MU_FB_HINT_RECEIVER = 0x1,
    MU_FB_HINT_SENDER = 0x2,
    MU_FB_HINT_BOTH = 0x3,
};

enum
{
    MU_PROTOCOL_MIDI1 = 0x01,
    MU_PROTOCOL_MIDI2 = 0x02,
};

typedef struct
{
    uint8_t active;              // 1 for a usable block
    uint8_t direction;           // MU_FB_DIRECTION_*
    uint8_t ui_hint;             // MU_FB_HINT_*
    uint8_t midi1_port;          // 0 not a MIDI 1.0 port, 1 yes, 2 yes with 31.25 kbps limit
    uint8_t first_group;         // 0 to 15
    uint8_t group_count;         // 1 to 16
    uint8_t midi_ci_version;     // 0 for none or unknown
    uint8_t max_sysex8_streams;  // 0 for no System Exclusive 8 support
    const char *name;            // UTF-8, at most MU_FUNCTION_BLOCK_NAME_MAX bytes, may be NULL
} mu_function_block;

typedef struct
{
    const char *endpoint_name;        // UTF-8, at most MU_ENDPOINT_NAME_MAX bytes, may be NULL
    const char *product_instance_id;  // ASCII 32 to 126, at most MU_PRODUCT_INSTANCE_ID_MAX, may be NULL
    uint8_t manufacturer_id[3];       // 7-bit System Exclusive ID bytes, 7D 00 00 for non-commercial use
    uint16_t device_family;           // 14 bits, sent least significant 7 bits first
    uint16_t device_model;            // 14 bits
    uint8_t software_revision[4];     // 7-bit bytes
    uint8_t supports_midi1;           // Endpoint can use the MIDI 1.0 Protocol
    uint8_t supports_midi2;           // Endpoint can use the MIDI 2.0 Protocol
    uint8_t supports_rx_jr;           // Jitter Reduction timestamps accepted
    uint8_t supports_tx_jr;           // Jitter Reduction timestamps sent
    uint8_t static_function_blocks;   // 1 if the blocks never change
    uint8_t function_block_count;     // 0 to MU_MAX_FUNCTION_BLOCKS
    mu_function_block function_blocks[MU_MAX_FUNCTION_BLOCKS];
} mu_endpoint_config;

typedef struct
{
    const mu_endpoint_config *config;
    uint8_t protocol;  // MU_PROTOCOL_MIDI1 or MU_PROTOCOL_MIDI2, current stream setting
    uint8_t rx_jr;
    uint8_t tx_jr;
} mu_endpoint;

// The Endpoint starts in the MIDI 2.0 Protocol when it supports it, otherwise MIDI 1.0, without timestamps.
void mu_endpoint_init(mu_endpoint *endpoint, const mu_endpoint_config *config);

// Reads UMPs from in_words. UMP Stream messages are answered into out_words (whole 4-word messages only),
// every other message is skipped by its size. Returns the number of reply words written, which never
// exceeds out_capacity. If the replies would not fit, the ones that do fit are written.
size_t mu_endpoint_process(mu_endpoint *endpoint, const uint32_t *in_words, size_t in_count,
                           uint32_t *out_words, size_t out_capacity);

// Unsolicited Stream Configuration Notification, for example after the host switches protocol by another
// path. Returns 4 words.
size_t mu_endpoint_write_stream_config_notification(const mu_endpoint *endpoint, uint32_t out[4]);

#ifdef __cplusplus
}
#endif

#endif
