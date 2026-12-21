// SPDX-License-Identifier: MIT AND Apache-2.0
// SMK-37 board bring-up on the AC79 SDK: power and the USB device. Modeled on JieLi's demo_hello and demo_audio
// board files.
// Parts adapted from JieLi's AC79 AIoT SDK, Copyright (c) 2024-2026 Zhuhai Jieli Technology Co., Ltd., under the
// Apache License 2.0, and changed for this firmware in 2026. See THIRD_PARTY_NOTICES.md.
#include "app_config.h"

#include "system/includes.h"
#include "device/includes.h"
#include "asm/includes.h"
#include "otg.h"
#if SMK37_BLE
#include "wifi/wifi_connect.h"
#endif

// *INDENT-OFF*

#if SMK37_BLE
// The radio's crystal trim and power-amplifier settings. The Bluetooth libraries read these through the SDK's weak
// wifi_get_* functions, which keep a copy in the VM once one is made. These are the values from JieLi's BLE demo, and
// M-VAVE's own SMK-37 Pro and Elite firmware uses the same ones (wifi_calibration_param in engine_startup.S.o, in
// libfm1_engine.a of their open SDK: 0b 0b, then 01 07 04 07 0b 01 07, then 20 zeros).
const struct wifi_calibration_param wifi_calibration_param = {
    .xosc_l        = 0xb,
    .xosc_r        = 0xb,
    .pa_trim_data  = {1, 7, 4, 7, 11, 1, 7},
};
#endif

static const struct low_power_param power_param = {
    .config         = TCFG_LOWPOWER_LOWPOWER_SEL,
    .btosc_disable  = TCFG_LOWPOWER_BTOSC_DISABLE,
    .vddiom_lev     = TCFG_LOWPOWER_VDDIOM_LEVEL,
    .vddiow_lev     = TCFG_LOWPOWER_VDDIOW_LEVEL,
    .vdc14_dcdc     = TRUE,
    .vdc14_lev      = VDC14_VOL_SEL_LEVEL,
    .sysvdd_lev     = SYSVDD_VOL_SEL_LEVEL,
    .vlvd_enable    = TRUE,
    .vlvd_value     = VLVD_SEL_25V,
};

// Only USB0 is wired to the connector. USB1's data pins drive the LED matrix on this board.
// The SDK's offline limit is 2, and the library counts to twice the limit, in a byte, at one check per interval: so
// 100 is 200 checks, 10 seconds. At 2, the keyboard dropped off the bus three times in its first minutes of play
// while the chip kept running. The likely cause is a burst of checks run late and back to back after the USB task
// held the CPU (see write_pending in midi2_usb.c). A real unplug is still seen, 10 seconds later.
static const struct otg_dev_data otg_data = {
    .usb_dev_en = 0x01,
    .slave_online_cnt = TCFG_OTG_SLAVE_ONLINE_CNT,
    .slave_offline_cnt = 100,
    .detect_mode = OTG_SLAVE_MODE,
    .detect_time_interval = TCFG_OTG_DET_INTERVAL,
};

REGISTER_DEVICES(device_table) = {
    { "otg", &usb_dev_ops, (void *)&otg_data },
    { "rtc", &rtc_dev_ops, NULL },
};

void board_early_init()
{
    devices_init();
}

void board_init()
{
    power_init(&power_param);
}
