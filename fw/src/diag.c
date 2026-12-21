// SPDX-License-Identifier: MIT
// The SDK works out the reset reason during start-up and keeps it. The raw registers are read here as well, because
// the SDK's reading of them picks one reason when more than one bit is set.
#include "app_config.h"

#include "system/includes.h"
#include "asm/p33.h"
#include "asm/system_reset_reason.h"
#include "generic/jiffies.h"

#include "diag.h"
#include "core/diag_report.h"

static smk37_diag_info g_info;
static volatile u16 g_usb_starts;
static volatile u16 g_usb_stops;

void diag_capture(void)
{
    g_info.reset_reason = (uint16_t)system_reset_reason_get();
    g_info.power_reset_source = p33_rx_1byte(P3_RST_SRC);
    g_info.system_reset_source = (uint8_t)JL_SYSTEM->RST_SRC;
}

void diag_note_usb_start(void)
{
    g_usb_starts++;
}

void diag_note_usb_stop(void)
{
    g_usb_stops++;
}

u32 diag_report(u32 *words, u32 capacity)
{
    smk37_diag_info info = g_info;
    info.uptime_seconds = (uint32_t)((u64)jiffies * jiffies_unit / 1000);
    info.usb_starts = g_usb_starts;
    info.usb_stops = g_usb_stops;
    return (u32)smk37_diag_report(&info, 0, (uint32_t *)words, capacity);
}
