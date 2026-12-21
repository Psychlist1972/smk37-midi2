/* SPDX-License-Identifier: MIT
 * Firmware-only. The portable scan engine includes this header when it is on the include path. The scan interrupts
 * run every few microseconds, so their code is kept in RAM, where it does not wait on the flash cache. The section
 * is the one JieLi's linker script loads into RAM at start-up. */
#ifndef SMK37_HOT_H
#define SMK37_HOT_H

#define SMK37_HOT_CODE __attribute__((section(".volatile_ram_code")))

#endif
