/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <stdint.h>

#include <microkit.h>
#include <uk/init.h>

#include <carrels/events.h>

#define RAMFS_GATE_MAGIC 0x52465347U

typedef struct {
    uint32_t magic;
    uint32_t channel;
} ramfs_gate_config_t;

__attribute__((section(".bench_ramfs_gate")))
static ramfs_gate_config_t gate_config;

static int wait_for_monitor(struct uk_init_ctx *ctx)
{
    (void)ctx;

    if (gate_config.magic == RAMFS_GATE_MAGIC) {
        microkit_notify(gate_config.channel);
        uk_carrels_microkit_wait_on((seL4_Word)1U << gate_config.channel);
    }

    return 0;
}

uk_early_initcall_prio(wait_for_monitor, 0, UK_PRIO_EARLIEST);
