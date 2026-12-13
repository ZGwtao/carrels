/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <libmicrokitco.h>
#include <sddf/util/printf.h>

#include "benchmark.h"

/* These counters share the first page of the issuer results region. */
typedef struct {
    unsigned int finished;
    unsigned int reported;
} issuer_barrier_t;

typedef struct {
    uint64_t start_ns;
    uint64_t finish_ns;
    unsigned int min_completed;
    unsigned int max_completed;
} window_result_t;

static issuer_barrier_t *const barrier = (issuer_barrier_t *)RESULTS_VADDR;
static unsigned int completed_by_monitor[MONITOR_COUNT];

static void wait_for_issuers(unsigned int *counter)
{
    __atomic_fetch_add(counter, 1, __ATOMIC_ACQ_REL);
    while (__atomic_load_n(counter, __ATOMIC_ACQUIRE) < CORE_COUNT) {
        seL4_Yield();
    }
}

static void run_round(unsigned int first_monitor, unsigned int width, bool measure)
{
    bool completed[FANOUT_WINDOW] = {false};
    uint32_t masks[FANOUT_WINDOW] = {0};
    unsigned int remaining = width;

    for (unsigned int slot = 0; slot < width; slot++) {
        unsigned int monitor = (first_monitor + slot) % MONITOR_COUNT;
        benchmark_submit(monitor);
    }

    while (remaining != 0) {
        bool progress = false;

        for (unsigned int slot = 0; slot < width; slot++) {
            unsigned int monitor = (first_monitor + slot) % MONITOR_COUNT;
            bool is_reclaimed;

            if (completed[slot]) {
                continue;
            }

            if (masks[slot] == 0) {
                progress |= benchmark_collect(monitor, &masks[slot]);
            }

            if (masks[slot] == 0) {
                continue;
            }

            is_reclaimed = benchmark_reclaimed(monitor, masks[slot]);
            if (!is_reclaimed) {
                continue;
            }

            completed[slot] = true;
            remaining--;
            progress = true;
            if (measure) {
                completed_by_monitor[monitor]++;
            }
        }

        if (!progress && remaining != 0) {
            microkit_cothread_wait_on_channel(COMPLETION_CHANNEL);
        }
    }
}

static void run_rounds(unsigned int count, bool measure)
{
    for (unsigned int round = 0; round < count; round++) {
        unsigned int first_monitor = round * FANOUT_WINDOW;
        run_round(first_monitor, FANOUT_WINDOW, measure);
    }
}

static window_result_t measure_window(void)
{
    window_result_t result = {.min_completed = UINT32_MAX};

    result.start_ns = benchmark_time_now();
    run_rounds(SAMPLE_ROUNDS, true);
    result.finish_ns = benchmark_time_now();

    for (unsigned int monitor = 0; monitor < MONITOR_COUNT; monitor++) {
        unsigned int count = completed_by_monitor[monitor];
        if (count < result.min_completed) {
            result.min_completed = count;
        }

        if (count > result.max_completed) {
            result.max_completed = count;
        }
    }

    return result;
}

static void print_result(const window_result_t *result)
{
    uint64_t elapsed = result->finish_ns - result->start_ns;
    uint64_t instances = (uint64_t)SAMPLE_ROUNDS * FANOUT_WINDOW;
    uint64_t throughput = instances * UINT64_C(1000000000) / elapsed;

    sddf_printf("MONITOR_FANOUT|RESULT|core=%u|monitors=%u|window=%u|instances=%lu"
                "|start_ns=%lu|finish_ns=%lu|makespan_ns=%lu|throughput=%lu"
                "|min_monitor=%u|max_monitor=%u\n",
                CORE_ID,
                MONITOR_COUNT,
                FANOUT_WINDOW,
                instances,
                result->start_ns,
                result->finish_ns,
                elapsed,
                throughput,
                result->min_completed,
                result->max_completed);
    sddf_printf("MONITOR_FANOUT|PASS|core=%u\n", CORE_ID);
}

void run_benchmark(void)
{
    window_result_t result;
    uint64_t flush_deadline;

    benchmark_wait_for_monitors();
    benchmark_load_payloads();
    for (unsigned int monitor = 0; monitor < MONITOR_COUNT; monitor++) {
        run_round(monitor, 1, false);
    }

    run_rounds(WARMUP_ROUNDS, false);
    result = measure_window();
    wait_for_issuers(&barrier->finished);
    print_result(&result);
    wait_for_issuers(&barrier->reported);
    if (CORE_ID == 0) {
        flush_deadline = benchmark_time_now() + UINT64_C(500000000);
        while (benchmark_time_now() < flush_deadline) {
            seL4_Yield();
        }

        sddf_printf("MONITOR_FANOUT|ALL_PASS\n");
    }
}
