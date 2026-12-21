// SPDX-License-Identifier: MIT
// The GATT table for a BLE MIDI peripheral: the Generic Access service with a device name, and the MIDI Service with
// a UMP characteristic and a MIDI 1.0 characteristic. The UMP characteristic is based on a draft of the Bluetooth LE
// MIDI 2.0 specification, and will change to match the published one. Portable C99, no allocation.
//
// The table is in the byte format JieLi's Bluetooth stack reads, the same as BTstack's ATT database: one entry after
// another, each as: size (16 bits, little-endian, counting these two bytes), flags (16 bits), handle (16 bits), type
// UUID (16 or 128 bits, little-endian), then the value. Flags: 0x0002 read, 0x0004 write without response, 0x0008
// write, 0x0010 notify, 0x0100 the stack asks the application for the value instead of storing it, 0x0200 the entry's
// own UUID is 128 bits. The table ends with a size of 0. JieLi's generator writes the same format, and we do not run
// it.
#ifndef MU_BLE_GATT_H
#define MU_BLE_GATT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Attribute handles. The firmware's ATT callbacks switch on these.
enum
{
    MU_BLE_GATT_GAP_SERVICE = 0x0001,
    MU_BLE_GATT_DEVICE_NAME_DECLARATION = 0x0002,
    MU_BLE_GATT_DEVICE_NAME_VALUE = 0x0003,

    MU_BLE_GATT_MIDI_SERVICE = 0x0004,
    MU_BLE_GATT_UMP_DECLARATION = 0x0005,
    MU_BLE_GATT_UMP_VALUE = 0x0006,
    MU_BLE_GATT_UMP_CCC = 0x0007,
    MU_BLE_GATT_MIDI1_DECLARATION = 0x0008,
    MU_BLE_GATT_MIDI1_VALUE = 0x0009,
    MU_BLE_GATT_MIDI1_CCC = 0x000A,
};

extern const uint8_t mu_ble_gatt_profile[];
extern const size_t mu_ble_gatt_profile_size;

#ifdef __cplusplus
}
#endif

#endif
