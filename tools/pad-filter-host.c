/* SPDX-License-Identifier: MIT
 *
 * Feeds pad samples through the firmware's own pad code (smk37_scan_pad_sample) on a PC, so a capture of the raw pad
 * stream (src/core/wheel_noise.h) can be replayed through the exact code that runs on the keyboard.
 * tools\run-host-tests.ps1 builds it as build\pad-filter-host.exe, and tools\pad-analyze.py uses it.
 *
 * Usage: pad-filter-host [FIRST_PAD SECOND_PAD]   pads 0 to 15, 0 and 8 when left out
 * Input: one ADC cycle per line on stdin, "first second": the two pads' 10-bit samples.
 * Output: "cycle note pad velocity" for each hit and release (velocity 0), and "cycle pressure pad value" for each
 * pressure report, where cycle counts from 0 and values are the engine's 1 to 1023.
 *
 * The built program includes the scan engine (src/core/smk37_scan.c), which is GPL-3.0-only with the GPL-3.0 linking
 * exception, so a built copy is covered by that license as a whole.
 */
#include "../src/core/smk37_scan.h"

#include <stdio.h>
#include <stdlib.h>

typedef struct
{
    unsigned long cycle;
} host_context;

static void sink(void *context, uint32_t message)
{
    const host_context *h = (const host_context *)context;
    const unsigned kind = SMK37_EVENT_KIND(message);
    if (kind == SMK37_EV_PAD)
    {
        printf("%lu note %u %u\n", h->cycle, (unsigned)SMK37_EVENT_ID(message), (unsigned)SMK37_EVENT_VALUE(message));
    }
    else if (kind == SMK37_EV_PRESSURE)
    {
        printf("%lu pressure %u %u\n", h->cycle, (unsigned)SMK37_EVENT_ID(message),
               (unsigned)SMK37_EVENT_VALUE(message));
    }
}

static smk37_scan g_scan;

int main(int argc, char **argv)
{
    unsigned first = 0, second = 8;
    if (argc == 3)
    {
        first = (unsigned)strtoul(argv[1], NULL, 10);
        second = (unsigned)strtoul(argv[2], NULL, 10);
    }
    if ((argc != 1 && argc != 3) || first >= SMK37_PAD_COUNT || second >= SMK37_PAD_COUNT)
    {
        fprintf(stderr, "usage: pad-filter-host [FIRST_PAD SECOND_PAD], pads 0 to %d\n", SMK37_PAD_COUNT - 1);
        return 2;
    }

    host_context h = {0};
    smk37_scan_init(&g_scan, sink, &h);
    int a, b;
    while (scanf("%d %d", &a, &b) == 2)
    {
        smk37_scan_pad_sample(&g_scan, first, a);
        if (second != first)
        {
            smk37_scan_pad_sample(&g_scan, second, b);
        }
        ++h.cycle;
    }
    return 0;
}
