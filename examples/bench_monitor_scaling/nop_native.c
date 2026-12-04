/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <assert.h>
#include <stddef.h>
#include <stdint.h>

#include <microkit.h>

#include <sddf/serial/config.h>
#include <sddf/timer/config.h>

#include <carrels-user.h>

#ifndef BENCH_PAYLOAD_SPIN_ITERATIONS
#define BENCH_PAYLOAD_SPIN_ITERATIONS 0
#endif

__attribute__((section(".serial_client_config"))) serial_client_config_t serial_config;
__attribute__((section(".timer_client_config"))) timer_client_config_t timer_config;

uintptr_t carrels_heap_base;
size_t carrels_heap_size;

void init(void)
{
    assert(serial_config_check_magic(&serial_config));
    assert(timer_config_check_magic(&timer_config));

    /* Keep the Protocon on its core while other issuers call the Monitor. */
    for (uint32_t iteration = 0; iteration < BENCH_PAYLOAD_SPIN_ITERATIONS;
         iteration++) {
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
