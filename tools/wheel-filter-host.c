/* SPDX-License-Identifier: MIT
 *
 * Feeds wheel samples through the firmware's own wheel filter (smk37_scan_wheel_sample) on a PC, so captures can be
 * replayed through the exact code that runs on the keyboard. tools\run-host-tests.ps1 builds it as
 * build\wheel-filter-host.exe, and tools\wheel-replay.py uses it when it's there.
 *
 * Input: one 10-bit sample per line on stdin. Output: "sample value" for each report, where sample counts from 0 and
 * value is in 1/SMK37_WHEEL_SCALE counts.
 *
 * The built program includes the scan engine (src/core/smk37_scan.c), which is GPL-3.0-only with the GPL-3.0 linking
 * exception, so a built copy is covered by that license as a whole.
 */
#include "../src/core/smk37_scan.h"

#include <stdio.h>

typedef struct
{
    unsigned long sample;
} host_context;

static void sink(void *context, uint32_t message)
{
    const host_context *h = (const host_context *)context;
    if (SMK37_EVENT_KIND(message) == SMK37_EV_FADER && SMK37_EVENT_ID(message) == SMK37_FADER_COUNT)
    {
        printf("%lu %u\n", h->sample, (unsigned)SMK37_EVENT_VALUE(message));
    }
}

static smk37_scan g_scan;

int main(void)
{
    host_context h = {0};
    smk37_scan_init(&g_scan, sink, &h);
    int value;
    while (scanf("%d", &value) == 1)
    {
        smk37_scan_wheel_sample(&g_scan, 0, value);
        ++h.sample;
    }
    return 0;
}
