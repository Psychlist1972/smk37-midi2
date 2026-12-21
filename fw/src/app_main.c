// SPDX-License-Identifier: MIT AND Apache-2.0
// Application entry for the SMK-37 USB MIDI 2.0 firmware. The tables are from JieLi's AC79 demo_hello.
// Parts adapted from JieLi's AC79 AIoT SDK, Copyright (c) 2024-2026 Zhuhai Jieli Technology Co., Ltd., under the
// Apache License 2.0, and changed for this firmware in 2026. See THIRD_PARTY_NOTICES.md.
#include "app_config.h"
#include "system/includes.h"
#include "os/os_api.h"

#include "usb/midi2_usb.h"
#if SMK37_BLE
#include "ble/ble_midi_server.h"
#endif
#include "control.h"
#include "diag.h"
#include "midi2_identity.h"
#include "selftest.h"

// *INDENT-OFF*

const struct irq_info irq_info_table[] = {
#ifdef CONFIG_IPMASK_ENABLE
    { IRQ_SOFT5_IDX,      6,   0    },
    { IRQ_SOFT4_IDX,      6,   1    },
#endif
#if CPU_CORE_NUM == 1
    { IRQ_SOFT5_IDX,      7,   0    },
    { IRQ_SOFT4_IDX,      7,   1    },
    { -2,                -2,   -2   },
#endif
    { -1,     -1,   -1    },
};

const struct task_info task_info_table[] = {
    {"app_core",            15,     2048,     1024 },
    {"sys_event",           29,     512,      0 },
    {"systimer",            14,     256,      0 },
    {"sys_timer",            9,     512,      128 },
#if SMK37_BLE
    // The Bluetooth controller and host tasks, sized as in JieLi's BLE demo.
    {"btctrler",            19,     512,      384 },
    {"btstack",             18,     768,      384 },
#endif

    {0, 0, 0, 0, 0},
};

#if SMK37_BLE
// The SDK calls this for events no other handler took. Only the Bluetooth stack's start-up matters to us.
void app_default_event_handler(struct sys_event *event)
{
    if (event->type == SYS_BT_EVENT) {
        ble_midi_server_event(event);
    }
}
#endif

void app_main()
{
    diag_capture();
    midi2_identity_init();

#ifdef CONFIG_CXX_SUPPORT
    void cpp_run_init(void);
    cpp_run_init();
#endif

    midi2_usb_init();
#if SMK37_BLE
    ble_midi_server_init();
#endif
#if SMK37_SELFTEST
    selftest_start();
#else
    control_start();
#endif
}
