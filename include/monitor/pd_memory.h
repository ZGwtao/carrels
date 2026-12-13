/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <monitor/config/channel.h>
#include <monitor_vm_layout.h>
#include <tsldr_vm_layout.h>

#define MONITOR_PD_MEMORY_MAGIC 0x43504d45U

typedef struct monitor_pd_memory_entry {
    uint64_t image_size;
    uint64_t program_size;
    uint64_t heap_size;
} monitor_pd_memory_entry_t;

typedef struct monitor_pd_memory_config {
    uint32_t magic;
    uint32_t count;
    monitor_pd_memory_entry_t entries[PC_CHILD_PER_MONITOR_MAX_NUM];
} monitor_pd_memory_config_t;

extern monitor_pd_memory_config_t monitor_pd_memory;

static inline bool monitor_pd_memory_entry_valid(const monitor_pd_memory_entry_t *entry)
{
    return entry->image_size != 0 && entry->program_size != 0 &&
           entry->heap_size != 0 &&
           entry->image_size <= MONITOR_VM_CONTAINER_IMAGE_SIZE &&
           entry->program_size <= TSLDR_VM_CONTAINER_PROGRAM_SIZE &&
           entry->image_size % MONITOR_VM_PAGE_SIZE == 0 &&
           entry->program_size % MONITOR_VM_PAGE_SIZE == 0 &&
           entry->heap_size % MONITOR_VM_PAGE_SIZE == 0;
}

static inline bool monitor_pd_memory_valid(uint32_t expected_count)
{
    if (monitor_pd_memory.magic != MONITOR_PD_MEMORY_MAGIC ||
        monitor_pd_memory.count != expected_count) {
        return false;
    }

    for (uint32_t cid = 0; cid < expected_count; cid++) {
        const monitor_pd_memory_entry_t *entry = &monitor_pd_memory.entries[cid];

        if (!monitor_pd_memory_entry_valid(entry)) {
            return false;
        }
    }

    return true;
}

static inline monitor_pd_memory_entry_t monitor_pd_memory_for(uint32_t cid)
{
    if (monitor_pd_memory.magic == MONITOR_PD_MEMORY_MAGIC) {
        return monitor_pd_memory.entries[cid];
    }

    return (monitor_pd_memory_entry_t){
        .image_size = MONITOR_VM_CONTAINER_IMAGE_SIZE,
        .program_size = TSLDR_VM_CONTAINER_PROGRAM_SIZE,
        .heap_size = 0,
    };
}
