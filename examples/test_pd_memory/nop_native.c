/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <stddef.h>
#include <stdint.h>

#include <microkit.h>

uintptr_t carrels_heap_base;
size_t carrels_heap_size;

/* Each payload differs only in the size of this zero-initialised region. */
static volatile char payload_padding[PAYLOAD_BSS_SIZE];

void init(void)
{
    payload_padding[0] = 1;
    payload_padding[PAYLOAD_BSS_SIZE - 1] = 1;

    /* Generate a UserException so the passive Monitor can reply with a
     * non-zero label, return this Protocon's donated scheduling context, and
     * leave the TCB inactive after eager reclaim. */
#if defined(CONFIG_ARCH_AARCH64)
    __asm__ volatile(".inst 0x00000000");
#elif defined(CONFIG_ARCH_X86_64)
    __asm__ volatile("ud2");
#else
#error "test_pd_memory requires AArch64 or x86_64 UserException termination"
#endif
}

void notified(microkit_channel ch)
{
    (void)ch;
}
