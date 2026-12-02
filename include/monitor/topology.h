/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <carrels-monitor.h>

#define MONITOR_TOPOLOGY_MAGIC 0x4350544fU

typedef struct {
    uint32_t magic;
    uint32_t protocon_count;
    uint32_t core_count;
    uint8_t core_ids[PC_CHILD_PER_MONITOR_MAX_NUM];
} monitor_topology_config_t;

extern monitor_topology_config_t monitor_topology;

static inline bool monitor_topology_valid(uint32_t expected_protocon_count)
{
    if (monitor_topology.magic != MONITOR_TOPOLOGY_MAGIC ||
        monitor_topology.protocon_count != expected_protocon_count ||
        monitor_topology.protocon_count > PC_CHILD_PER_MONITOR_MAX_NUM ||
        monitor_topology.core_count == 0) {
        return false;
    }

    for (uint32_t pc_id = 0; pc_id < monitor_topology.protocon_count; pc_id++) {
        if (monitor_topology.core_ids[pc_id] >= monitor_topology.core_count) {
            return false;
        }
    }

    return true;
}
