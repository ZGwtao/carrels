/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */
#pragma once

#include <stdint.h>

#define WORKLOAD_CONFIG_BASE 0x0D000000
#define WORKLOAD_PROTOCONS_PER_MONITOR 32

typedef struct {
    uint64_t duration_cycles[WORKLOAD_PROTOCONS_PER_MONITOR];
    uint64_t start_cycles[WORKLOAD_PROTOCONS_PER_MONITOR];
} workload_config_t;
