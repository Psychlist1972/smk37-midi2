// SPDX-License-Identifier: MIT
#include "ble_gatt.h"

// Little-endian bytes of a 16-bit value.
#define LE16(v) (uint8_t)((v) & 0xFF), (uint8_t)(((v) >> 8) & 0xFF)

// The UUIDs of ble_midi.c, most significant byte last (the order the stack wants).
#define MIDI_SERVICE_UUID_LE \
    0x00, 0xC7, 0xC4, 0x4E, 0xE3, 0x6C, 0x51, 0xA7, 0x33, 0x4B, 0xE8, 0xED, 0x5A, 0x0E, 0xB8, 0x03
#define MIDI1_CHARACTERISTIC_UUID_LE \
    0xF3, 0x6B, 0x10, 0x9D, 0x66, 0xF2, 0xA9, 0xA1, 0x12, 0x41, 0x68, 0x38, 0xDB, 0xE5, 0x72, 0x77
#define UMP_CHARACTERISTIC_UUID_LE \
    0xFE, 0xBA, 0x1F, 0xC9, 0xD2, 0x8A, 0xFA, 0xBF, 0x7D, 0x4F, 0xF5, 0x88, 0xCF, 0x0E, 0xB1, 0xC3

#define FLAGS_READ 0x0002
#define FLAGS_WRITE_WITHOUT_RESPONSE 0x0004
#define FLAGS_NOTIFY 0x0010
#define FLAGS_DYNAMIC 0x0100
#define FLAGS_UUID128 0x0200

#define PROPERTY_READ 0x02
#define PROPERTY_WRITE_WITHOUT_RESPONSE 0x04
#define PROPERTY_NOTIFY 0x10

// Primary Service with a 16-bit or 128-bit service UUID. The type is 0x2800.
#define SERVICE16(handle, uuid) 0x0A, 0x00, LE16(FLAGS_READ), LE16(handle), 0x00, 0x28, LE16(uuid)
#define SERVICE128(handle, ...) 0x18, 0x00, LE16(FLAGS_READ), LE16(handle), 0x00, 0x28, __VA_ARGS__

// Characteristic Declaration (type 0x2803): properties, the value's handle, the characteristic UUID.
#define DECLARATION16(handle, properties, value_handle, uuid) \
    0x0D, 0x00, LE16(FLAGS_READ), LE16(handle), 0x03, 0x28, (properties), LE16(value_handle), LE16(uuid)
#define DECLARATION128(handle, properties, value_handle, ...) \
    0x1B, 0x00, LE16(FLAGS_READ), LE16(handle), 0x03, 0x28, (properties), LE16(value_handle), __VA_ARGS__

// Characteristic value: the type is the characteristic UUID, and the value comes from the application.
#define VALUE16(handle, flags, uuid) 0x08, 0x00, LE16(flags), LE16(handle), LE16(uuid)
#define VALUE128(handle, flags, ...) 0x16, 0x00, LE16((flags) | FLAGS_UUID128), LE16(handle), __VA_ARGS__

// Client Characteristic Configuration (type 0x2902), read and written through the application, initially 0.
#define CCC(handle) 0x0A, 0x00, LE16(FLAGS_READ | 0x0008 | FLAGS_DYNAMIC), LE16(handle), 0x02, 0x29, 0x00, 0x00

#define MIDI_PROPERTIES (PROPERTY_READ | PROPERTY_WRITE_WITHOUT_RESPONSE | PROPERTY_NOTIFY)
#define MIDI_VALUE_FLAGS (FLAGS_READ | FLAGS_WRITE_WITHOUT_RESPONSE | FLAGS_NOTIFY | FLAGS_DYNAMIC)

const uint8_t mu_ble_gatt_profile[] = {
    // Generic Access: the device name, read only.
    SERVICE16(MU_BLE_GATT_GAP_SERVICE, 0x1800),
    DECLARATION16(MU_BLE_GATT_DEVICE_NAME_DECLARATION, PROPERTY_READ, MU_BLE_GATT_DEVICE_NAME_VALUE, 0x2A00),
    VALUE16(MU_BLE_GATT_DEVICE_NAME_VALUE, FLAGS_READ | FLAGS_DYNAMIC, 0x2A00),

    // The MIDI Service. Both characteristics read (with no payload), accept writes without response and notify.
    SERVICE128(MU_BLE_GATT_MIDI_SERVICE, MIDI_SERVICE_UUID_LE),
    DECLARATION128(MU_BLE_GATT_UMP_DECLARATION, MIDI_PROPERTIES, MU_BLE_GATT_UMP_VALUE, UMP_CHARACTERISTIC_UUID_LE),
    VALUE128(MU_BLE_GATT_UMP_VALUE, MIDI_VALUE_FLAGS, UMP_CHARACTERISTIC_UUID_LE),
    CCC(MU_BLE_GATT_UMP_CCC),
    DECLARATION128(MU_BLE_GATT_MIDI1_DECLARATION, MIDI_PROPERTIES, MU_BLE_GATT_MIDI1_VALUE,
                   MIDI1_CHARACTERISTIC_UUID_LE),
    VALUE128(MU_BLE_GATT_MIDI1_VALUE, MIDI_VALUE_FLAGS, MIDI1_CHARACTERISTIC_UUID_LE),
    CCC(MU_BLE_GATT_MIDI1_CCC),

    // End of table.
    0x00, 0x00,
};

const size_t mu_ble_gatt_profile_size = sizeof(mu_ble_gatt_profile);
