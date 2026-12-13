/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <assert.h>
#include <stddef.h>
#include <stdint.h>

#include <microkit.h>

#include <carrels-user.h>
#include "workload_config.h"

uintptr_t carrels_heap_base;
size_t carrels_heap_size;

void init(void)
{
    workload_config_t *config = (void *)WORKLOAD_CONFIG_BASE;
    unsigned int pc_id = 0;
    const char *name = microkit_name;
    uint64_t target_cycles;
    uint32_t low;
    uint32_t high;
    uint64_t start;
    uint64_t now;
    uint64_t state = 1;

    while (*name && (*name < '0' || *name > '9')) {
        name++;
    }
    while (*name >= '0' && *name <= '9') {
        pc_id = pc_id * 10 + (unsigned int)(*name - '0');
        name++;
    }
    pc_id %= WORKLOAD_PROTOCONS_PER_MONITOR;
    target_cycles = __atomic_load_n(&config->duration_cycles[pc_id],
                                    __ATOMIC_ACQUIRE);

    __asm__ volatile("rdtsc" : "=a"(low), "=d"(high));
    start = ((uint64_t)high << 32) | low;
    __atomic_store_n(&config->start_cycles[pc_id], start, __ATOMIC_RELEASE);
    do {
        for (unsigned int iteration = 0; iteration < 256; iteration++) {
            __asm__ volatile("imulq $1664525, %0" : "+r"(state));
        }
        __asm__ volatile("rdtsc" : "=a"(low), "=d"(high));
        now = ((uint64_t)high << 32) | low;
    } while (now - start < target_cycles);

    if (state == 0) {
        __asm__ volatile("nop");
    }

    /* Generate a UserException so the passive Monitor can reply with a
     * non-zero label, return this Protocon's donated scheduling context, and
     * leave the TCB inactive after eager reclaim. */
#if defined(CONFIG_ARCH_AARCH64)
    __asm__ volatile(".inst 0x00000000");
#elif defined(CONFIG_ARCH_X86_64)
    __asm__ volatile("ud2");
#else
#error "bench_monitor_scaling requires AArch64 or x86_64 UserException termination"
#endif
}

void notified(microkit_channel ch)
{
    (void)ch;
}
