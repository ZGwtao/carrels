/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include "benchmark.h"

#define RESULTS_SIZE 0x100000
#define FAST_BINS 10000
#define SLOW_BINS 990
#define LONG_BINS 290
#define OVERFLOW_BIN (FAST_BINS + SLOW_BINS + LONG_BINS)
#define BIN_COUNT (OVERFLOW_BIN + 1)

#ifndef LOAD_RATES
#define LOAD_RATES 500, 1000, 1500, 2000, 2500, 3000, 3500, 4000
#endif
#ifndef LOAD_MEASURE_MS
#define LOAD_MEASURE_MS 5000
#endif
#ifndef LOAD_WARMUP_MS
#define LOAD_WARMUP_MS 500
#endif
#ifndef LOAD_REPEATS
#define LOAD_REPEATS 3
#endif

enum metric_id {
    METRIC_ARRIVAL_LAG,
    METRIC_LOCAL_QUEUE,
    METRIC_OFFERED_QUEUE,
    METRIC_DEPLOY_OBSERVED,
    METRIC_LIFECYCLE,
    METRIC_COUNT,
};

typedef struct {
    uint64_t sum_us;
    uint32_t count;
    uint32_t max_us;
    uint32_t bins[BIN_COUNT];
} metric_t;

typedef struct {
    uint64_t start_ns;
    uint64_t finish_ns;
    uint32_t offered;
    uint32_t accepted;
    uint32_t dropped;
    uint32_t dispatched;
    uint32_t completed;
    uint32_t completed_window;
    metric_t metrics[METRIC_COUNT];
} core_result_t;

typedef struct {
    uint32_t arrived;
    uint32_t generation;
    uint64_t phase_start_ns;
    core_result_t cores[CORE_COUNT];
} shared_results_t;

/* Every issuer writes its own counters; core 0 aggregates after a barrier. */
uint32_t load_elapsed_us(uint64_t start, uint64_t finish);
void load_stats_record(core_result_t *result, enum metric_id id, uint32_t us);
void load_stats_print(const shared_results_t *results, unsigned int rate, unsigned int repeat);
