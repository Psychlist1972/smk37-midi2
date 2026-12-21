// SPDX-License-Identifier: MIT AND Apache-2.0
// Build configuration for the SMK-37 USB MIDI 2.0 firmware. Modeled on JieLi's AC79 demo_hello.
// Parts adapted from JieLi's AC79 AIoT SDK, Copyright (c) 2024-2026 Zhuhai Jieli Technology Co., Ltd., under the
// Apache License 2.0, and changed for this firmware in 2026. See THIRD_PARTY_NOTICES.md.
#ifndef APP_CONFIG_H
#define APP_CONFIG_H

// The application area of the SMK-37 flash image (smk37_open sdk/Package.cs: 453,921 bytes at most). The packager
// is the real check; this keeps the linker from running far past it.
#define __FLASH_SIZE__    (448 * 1024)
#define __SDRAM_SIZE__    (2 * 1024 * 1024)

// Power. The boot loader leaves the I/O supply at 3.5 V and the core at 1.26 V, as the stock firmware's boot does.
#define TCFG_LOWPOWER_BTOSC_DISABLE         0
#define TCFG_LOWPOWER_LOWPOWER_SEL          0
#define TCFG_LOWPOWER_VDDIOM_LEVEL          VDDIOM_VOL_35V
#define TCFG_LOWPOWER_VDDIOW_LEVEL          VDDIOW_VOL_21V
#define VDC14_VOL_SEL_LEVEL                 VDC14_VOL_SEL_140V
#define SYSVDD_VOL_SEL_LEVEL                SYSVDD_VOL_SEL_126V

#define CONFIG_CXX_SUPPORT

// Bluetooth Low Energy as a GATT server (a BLE=1 build). The values are the ones JieLi's demo_ble uses, so the
// prebuilt Bluetooth libraries see the configuration they were made for. TRANS_DATA_EN only makes the SDK's
// configuration header pick its data-transfer profile set: the demo's GATT server is not compiled, ours is.
#ifdef CONFIG_BT_ENABLE
#define CONFIG_BT_RX_BUFF_SIZE              0
#define CONFIG_BT_TX_BUFF_SIZE              0
#define TCFG_USER_BLE_ENABLE                1
#define TCFG_USER_BT_CLASSIC_ENABLE         0
#define TRANS_DATA_EN                       1
// 0: the keyboard does not ask the central to pair. A central that wants to pair can (Just Works).
#define TCFG_BLE_SECURITY_EN                0
#endif

// No debug UART: the pin the SDK demos use for it is a key or LED line on the SMK-37 board.
#if !defined CONFIG_DEBUG_ENABLE || defined CONFIG_LIB_DEBUG_DISABLE
#define LIB_DEBUG    0
#else
#define LIB_DEBUG    1
#endif
#define CONFIG_DEBUG_LIB(x)         (x & LIB_DEBUG)

// USB device on USB0 (the SMK-37 connector, full speed). The class is ours, not one of the SDK's.
#define MIDI2_CLASS                         0x00000100
#define TCFG_PC_ENABLE                      1
#define USB_DEVICE_CLASS_CONFIG             (MIDI2_CLASS)
#define USB_MALLOC_ENABLE                   1
#include "usb_std_class_def.h"
#include "usb_common_def.h"

#endif
