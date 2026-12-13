/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <string.h>
#include <sddf/util/printf.h>

#include "load_stats.h"

/* Bin boundaries match the historical Skylake experiment. */
static uint32_t combined_bins[BIN_COUNT];

uint32_t load_elapsed_us(uint64_t start, uint64_t finish)
{
    uint64_t us = (finish - start) / 1000;

    return us > UINT32_MAX ? UINT32_MAX : (uint32_t)us;
}

static unsigned int metric_bin(uint32_t us)
{
    if (us < FAST_BINS) {
        return us;
    }

    if (us < 1000000) {
        return FAST_BINS + (us - FAST_BINS) / 1000;
    }

    if (us < 30000000) {
        return FAST_BINS + SLOW_BINS + (us - 1000000) / 100000;
    }

    return OVERFLOW_BIN;
}

static uint32_t bin_value(unsigned int bin)
{
    if (bin < FAST_BINS) {
        return bin;
    }

    if (bin < FAST_BINS + SLOW_BINS) {
        return FAST_BINS + (bin - FAST_BINS) * 1000 + 500;
    }

    if (bin < OVERFLOW_BIN) {
        return 1000000 + (bin - FAST_BINS - SLOW_BINS) * 100000 + 50000;
    }

    return 30000000;
}

void load_stats_record(core_result_t *result, enum metric_id id, uint32_t us)
{
    metric_t *metric = &result->metrics[id];

    metric->sum_us += us;
    metric->count++;
    metric->bins[metric_bin(us)]++;

    if (us > metric->max_us) {
        metric->max_us = us;
    }
}

static uint32_t
percentile(const shared_results_t *results, enum metric_id id, uint32_t rank, uint32_t *overflow)
{
    uint32_t count = 0;

    memset(combined_bins, 0, sizeof(combined_bins));

    for (unsigned int core = 0; core < CORE_COUNT; core++) {
        const metric_t *metric = &results->cores[core].metrics[id];

        for (unsigned int bin = 0; bin < BIN_COUNT; bin++) {
            combined_bins[bin] += metric->bins[bin];
        }
    }

    *overflow = combined_bins[OVERFLOW_BIN];

    for (unsigned int bin = 0; bin < BIN_COUNT; bin++) {
        count += combined_bins[bin];

        if (count >= rank) {
            return bin_value(bin);
        }
    }

    return 0;
}

static void print_metric(const shared_results_t *results,
                         enum metric_id id,
                         const char *name,
                         unsigned int load,
                         unsigned int repeat)
{
    uint64_t sum = 0;
    uint32_t count = 0;
    uint32_t max = 0;
    uint32_t overflow;
    uint32_t p50;
    uint32_t p99;

    for (unsigned int core = 0; core < CORE_COUNT; core++) {
        const metric_t *metric = &results->cores[core].metrics[id];

        sum += metric->sum_us;
        count += metric->count;

        if (metric->max_us > max) {
            max = metric->max_us;
        }
    }

    if (count == 0) {
        benchmark_fail("empty-metric");
    }

    p50 = percentile(results, id, (count + 1) / 2, &overflow);
    p99 = percentile(results, id, (count * 99 + 99) / 100, &overflow);

    sddf_printf("FANOUT_LOAD|LATENCY|load=%u|repeat=%u|metric=%s|count=%u"
                "|mean_us=%lu|p50_us=%u|p99_us=%u|max_us=%u|overflow=%u\n",
                load,
                repeat,
                name,
                count,
                sum / count,
                p50,
                p99,
                max,
                overflow);
}

void load_stats_print(const shared_results_t *results, unsigned int load, unsigned int repeat)
{
    uint32_t offered = 0;
    uint32_t accepted = 0;
    uint32_t dropped = 0;
    uint32_t dispatched = 0;
    uint32_t completed = 0;
    uint32_t completed_window = 0;
    uint64_t latest_finish = 0;
    uint64_t start = results->cores[0].start_ns;
    uint64_t duration_ns = (uint64_t)LOAD_MEASURE_MS * UINT64_C(1000000);
    uint64_t throughput;
    uint64_t window_end;
    uint64_t drain_ms;

    for (unsigned int core = 0; core < CORE_COUNT; core++) {
        const core_result_t *result = &results->cores[core];

        offered += result->offered;
        accepted += result->accepted;
        dropped += result->dropped;
        dispatched += result->dispatched;
        completed += result->completed;
        completed_window += result->completed_window;

        if (result->finish_ns > latest_finish) {
            latest_finish = result->finish_ns;
        }

        sddf_printf("FANOUT_LOAD|CORE|load=%u|repeat=%u|core=%u|offered=%u"
                    "|accepted=%u|completed_window=%u|completed=%u"
                    "|dropped=%u\n",
                    load,
                    repeat,
                    core,
                    result->offered,
                    result->accepted,
                    result->completed_window,
                    result->completed,
                    result->dropped);
    }

    if (accepted != completed || accepted != dispatched) {
        benchmark_fail("count-mismatch");
    }

    throughput = (uint64_t)completed_window * UINT64_C(1000000000) / duration_ns;
    window_end = start + duration_ns;
    drain_ms = (latest_finish - window_end) / UINT64_C(1000000);

    sddf_printf("FANOUT_LOAD|RESULT|load=%u|repeat=%u|cores=%u|monitors=%u"
                "|offered=%u|accepted=%u|completed_window=%u|completed=%u"
                "|dropped=%u|throughput=%lu|drain_ms=%lu\n",
                load,
                repeat,
                CORE_COUNT,
                MONITOR_COUNT,
                offered,
                accepted,
                completed_window,
                completed,
                dropped,
                throughput,
                drain_ms);

    print_metric(results, METRIC_ARRIVAL_LAG, "arrival_lag", load, repeat);
    print_metric(results, METRIC_LOCAL_QUEUE, "local_queue", load, repeat);
    print_metric(results, METRIC_OFFERED_QUEUE, "offered_queue", load, repeat);
    print_metric(results, METRIC_DEPLOY_OBSERVED, "deploy_observed", load, repeat);
    print_metric(results, METRIC_LIFECYCLE, "lifecycle", load, repeat);
}
