/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <microkit.h>
#include <libmicrokitco.h>
#include <sddf/serial/config.h>
#include <sddf/serial/queue.h>
#include <sddf/timer/config.h>
#include <sddf/timer/client.h>
#include <sddf/util/printf.h>

#include <carrels-user.h>
#include <pcmcall/error.h>
#include "trace_events.h"
#include "workload_config.h"

#define COMPLETION_CHANNEL 32
#define PAYLOAD_VADDR UINT64_C(0x100000000)
#define PAYLOAD_STRIDE UINT64_C(0x800000)
#define RESULTS_VADDR 0x0C000000
#define RESULTS_SIZE 0x200000
#define COTHREAD_STACK_SIZE 0x10000
#define QUEUE_DEPTH 2048
#define FAST_BINS 10000
#define SLOW_BINS 990
#define LONG_BINS 290
#define OVERFLOW_BIN (FAST_BINS + SLOW_BINS + LONG_BINS)
#define BIN_COUNT (OVERFLOW_BIN + 1)
#define DRAIN_TIMEOUT_NS UINT64_C(240000000000)
#define TIMER_MIN_DELAY_NS UINT64_C(100000)
#define TIMER_MAX_DELAY_NS UINT64_C(100000000)

#ifndef MONITOR_COUNT
#define MONITOR_COUNT 8
#endif
#ifndef CORE_ID
#define CORE_ID 0
#endif
#ifndef CORE_COUNT
#define CORE_COUNT 1
#endif

#ifndef TRACE_WINDOW_MS
#define TRACE_WINDOW_MS 60000
#endif
#define MEASURE_MS TRACE_WINDOW_MS

enum metric_id {
    METRIC_ARRIVAL_LAG,
    METRIC_LOCAL_QUEUE,
    METRIC_OFFERED_QUEUE,
    METRIC_DEPLOY_OBSERVED,
    METRIC_EXEC_OBSERVED,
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
    uint32_t monitor_offered[MONITOR_COUNT];
    uint64_t monitor_work_ms[MONITOR_COUNT];
    uint32_t monitor_peak_active[MONITOR_COUNT];
    uint32_t startup_us[TRACE_EVENT_COUNT];
    uint32_t startup_count;
    metric_t metrics[METRIC_COUNT];
} core_result_t;

typedef struct {
    uint32_t arrived;
    uint32_t generation;
    uint64_t phase_start_ns;
    core_result_t cores[CORE_COUNT];
} shared_results_t;

typedef struct {
    uint64_t scheduled_ns;
    uint64_t arrived_ns;
    uint32_t duration_ms;
    uint32_t event_index;
} arrival_t;

typedef struct {
    arrival_t entries[QUEUE_DEPTH];
    unsigned int head;
    unsigned int tail;
    unsigned int count;
} arrival_queue_t;

typedef struct {
    arrival_t arrival;
    uint64_t dispatch_ns;
    uint64_t dispatch_cycles;
    uint64_t deploy_observed_ns;
    uint32_t mask;
    bool pending;
    bool result_known;
    bool startup_recorded;
} active_request_t;

_Static_assert(sizeof(shared_results_t) <= RESULTS_SIZE,
               "load results exceed their shared memory region");

__attribute__((section(".serial_client_config"))) serial_client_config_t serial_config;
__attribute__((section(".timer_client_config"))) timer_client_config_t timer_config;
extern char benchmark_payload_start[];
extern char benchmark_payload_end[];

static serial_queue_handle_t serial_tx_queue;
static co_control_t cothread_control;
static char cothread_stacks[2][COTHREAD_STACK_SIZE];
static arrival_queue_t queues[MONITOR_COUNT];
static active_request_t active[MONITOR_COUNT][WORKLOAD_PROTOCONS_PER_MONITOR];
static uint32_t active_count[MONITOR_COUNT];
static uint32_t deploy_pending_slot[MONITOR_COUNT];
static uint32_t next_slot[MONITOR_COUNT];
static uint32_t combined_bins[BIN_COUNT];
static volatile uint32_t completion_events;
static shared_results_t *const shared = (shared_results_t *)RESULTS_VADDR;
static uint64_t cycles_per_ms;

static void fail(const char *reason)
{
    sddf_printf("TRACE_DEPLOY|ERROR|core=%u|reason=%s\n", CORE_ID, reason);
    microkit_internal_crash(-1);
}

static uint64_t time_now(void)
{
    return sddf_timer_time_now(timer_config.driver_id);
}

static uint64_t read_cycles(void)
{
    unsigned int low;
    unsigned int high;

    __asm__ volatile("rdtsc" : "=a"(low), "=d"(high));
    return ((uint64_t)high << 32) | low;
}

static void calibrate_cycles(void)
{
    uint64_t start_ns = time_now();
    uint64_t start_cycles = read_cycles();
    uint64_t elapsed_ns;

    do {
        elapsed_ns = time_now() - start_ns;
    } while (elapsed_ns < UINT64_C(20000000));

    cycles_per_ms = (read_cycles() - start_cycles) * UINT64_C(1000000) /
                    elapsed_ns;
    if (cycles_per_ms == 0) {
        fail("tsc-calibration");
    }
}

static uint32_t elapsed_us(uint64_t start, uint64_t finish)
{
    uint64_t us = (finish - start) / 1000;

    return us > UINT32_MAX ? UINT32_MAX : (uint32_t)us;
}

static uint32_t elapsed_cycles_us(uint64_t start, uint64_t finish)
{
    uint64_t us;

    if (finish < start) {
        fail("startup-clock-order");
    }
    us = (finish - start) * 1000 / cycles_per_ms;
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

static void metric_record(core_result_t *result, enum metric_id id, uint32_t us)
{
    metric_t *metric = &result->metrics[id];

    metric->sum_us += us;
    metric->count++;
    metric->bins[metric_bin(us)]++;

    if (us > metric->max_us) {
        metric->max_us = us;
    }
}

static microkit_msginfo call_monitor(unsigned int monitor, seL4_Word operation)
{
    microkit_mr_set(0, operation);
    return microkit_ppcall(monitor, microkit_msginfo_new(0, 1));
}

static void wait_for_monitors(void)
{
    microkit_msginfo info;
    pc_monitor_status_t status;

    for (unsigned int monitor = 0; monitor < MONITOR_COUNT; monitor++) {
        do {
            info = call_monitor(monitor, PC_MONITOR_CALL_QUERY_STATUS);

            if (microkit_msginfo_get_label(info) != MON_NO_ERROR) {
                fail("monitor-status");
            }

            status = (pc_monitor_status_t)microkit_mr_get(0);

            if (status == PC_MONITOR_STATUS_BOOTING) {
                seL4_Yield();
            }
        } while (status == PC_MONITOR_STATUS_BOOTING);

        if (status != PC_MONITOR_STATUS_READY) {
            fail("monitor-not-ready");
        }
    }
}

static void load_payload(void)
{
    size_t size = benchmark_payload_end - benchmark_payload_start;

    if (size > 0x80000) {
        fail("payload-too-large");
    }

    for (unsigned int monitor = 0; monitor < MONITOR_COUNT; monitor++) {
        uintptr_t address = PAYLOAD_VADDR + monitor * PAYLOAD_STRIDE;
        memcpy((void *)address, benchmark_payload_start, size);
    }
}

static void prewarm_monitor(unsigned int monitor)
{
    microkit_msginfo info;
    uint32_t mask = 0;
    seL4_Word error;

    microkit_mr_set(0, PC_MONITOR_CALL_DEPLOY);
    microkit_mr_set(1, 1);
    info = microkit_ppcall(monitor, microkit_msginfo_new(0, 2));
    error = microkit_msginfo_get_label(info);

    if (error != MON_NO_ERROR && error != MON_DEPLOY_IN_PROGRESS) {
        fail("prewarm-submit");
    }

    for (;;) {
        info = call_monitor(monitor, PC_MONITOR_CALL_DEPLOY_RESULT);
        error = microkit_msginfo_get_label(info);

        if (error == MON_DEPLOY_IN_PROGRESS) {
            seL4_Yield();
            continue;
        }

        if (error != MON_NO_ERROR ||
            microkit_mr_get(PC_DEPLOY_RESULT_DEPLOYED_COUNT) != 1) {
            fail("prewarm-result");
        }

        mask = (uint32_t)microkit_mr_get(PC_DEPLOY_RESULT_PROTOCON_MASK);
        break;
    }

    for (;;) {
        info = call_monitor(monitor, PC_MONITOR_CALL_QUERY_PROTOCONS);

        if (microkit_msginfo_get_label(info) != MON_NO_ERROR) {
            fail("prewarm-query");
        }

        if (((uint32_t)microkit_mr_get(0) & mask) == 0) {
            break;
        }

        seL4_Yield();
    }
}

static uint64_t phase_barrier(void)
{
    uint32_t generation;
    uint32_t arrived;

    generation = __atomic_load_n(&shared->generation, __ATOMIC_ACQUIRE);
    arrived = __atomic_add_fetch(&shared->arrived, 1, __ATOMIC_ACQ_REL);

    if (arrived == CORE_COUNT) {
        shared->phase_start_ns = time_now() + UINT64_C(100000000);
        __atomic_store_n(&shared->arrived, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&shared->generation, generation + 1, __ATOMIC_RELEASE);
    } else {
        while (__atomic_load_n(&shared->generation, __ATOMIC_ACQUIRE) == generation) {
            seL4_Yield();
        }
    }

    return shared->phase_start_ns;
}

static bool queues_empty(void)
{
    for (unsigned int monitor = 0; monitor < MONITOR_COUNT; monitor++) {
        if (queues[monitor].count != 0 || active_count[monitor] != 0) {
            return false;
        }
    }

    return true;
}

static void enqueue_arrivals(core_result_t *result, uint64_t now,
                             uint64_t start, unsigned int *sequence)
{
    arrival_queue_t *queue;
    unsigned int monitor;
    uint64_t scheduled;

    while (*sequence < TRACE_EVENT_COUNT &&
           start + trace_events[*sequence].offset_ns <= now) {
        unsigned int event_index = *sequence;
        unsigned int issuer_core = trace_events[event_index].issuer_core;
        uint32_t duration_ms = trace_events[event_index].duration_ms;
        monitor = trace_events[event_index].monitor;
        scheduled = start + trace_events[event_index].offset_ns;
        (*sequence)++;

        if (issuer_core != CORE_ID) {
            continue;
        }

        if (monitor >= MONITOR_COUNT) {
            fail("invalid-monitor-assignment");
        }

        queue = &queues[monitor];
        result->offered++;
        result->monitor_offered[monitor]++;
        result->monitor_work_ms[monitor] += duration_ms;

        if (queue->count == QUEUE_DEPTH) {
            result->dropped++;
        } else {
            queue->entries[queue->tail] = (arrival_t){
                scheduled, now, duration_ms, event_index
            };
            queue->tail = (queue->tail + 1) % QUEUE_DEPTH;
            queue->count++;
            result->accepted++;
            metric_record(result, METRIC_ARRIVAL_LAG,
                          elapsed_us(scheduled, now));
        }

    }
}

static void record_deploy_result(active_request_t *request,
                                 microkit_msginfo info, unsigned int slot)
{
    seL4_Word error = microkit_msginfo_get_label(info);

    if (error != MON_NO_ERROR ||
        microkit_mr_get(PC_DEPLOY_RESULT_DEPLOYED_COUNT) != 1) {
        fail("deploy-result");
    }

    request->mask = (uint32_t)microkit_mr_get(PC_DEPLOY_RESULT_PROTOCON_MASK);

    if (request->mask != (UINT32_C(1) << slot)) {
        fail("wrong-deploy-mask");
    }

    request->deploy_observed_ns = time_now();
    request->result_known = true;
}

static void submit_one(core_result_t *result, unsigned int monitor,
                       unsigned int slot)
{
    arrival_queue_t *queue = &queues[monitor];
    active_request_t *request = &active[monitor][slot];
    workload_config_t *config;
    microkit_msginfo info;
    seL4_Word error;

    request->arrival = queue->entries[queue->head];
    queue->head = (queue->head + 1) % QUEUE_DEPTH;
    queue->count--;
    request->dispatch_ns = time_now();
    request->result_known = false;
    request->startup_recorded = false;
    request->pending = true;
    active_count[monitor]++;
    if (active_count[monitor] > result->monitor_peak_active[monitor]) {
        result->monitor_peak_active[monitor] = active_count[monitor];
    }

    metric_record(result, METRIC_LOCAL_QUEUE,
                  elapsed_us(request->arrival.arrived_ns, request->dispatch_ns));
    metric_record(result, METRIC_OFFERED_QUEUE,
                  elapsed_us(request->arrival.scheduled_ns, request->dispatch_ns));
    result->dispatched++;

    config = (workload_config_t *)(WORKLOAD_CONFIG_BASE + monitor * 0x1000);
    __atomic_store_n(&config->duration_cycles[slot],
                     cycles_per_ms * request->arrival.duration_ms,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&config->start_cycles[slot], 0, __ATOMIC_RELEASE);

    request->dispatch_cycles = read_cycles();
    microkit_mr_set(0, PC_MONITOR_CALL_DEPLOY_TO_PROTOCON);
    microkit_mr_set(1, slot);
    microkit_mr_set(2, 0);
    microkit_mr_set(3, 0);
    info = microkit_ppcall(monitor, microkit_msginfo_new(0, 4));
    error = microkit_msginfo_get_label(info);

    if (error == MON_NO_ERROR) {
        record_deploy_result(request, info, slot);
    } else if (error == MON_DEPLOY_IN_PROGRESS) {
        deploy_pending_slot[monitor] = slot;
    } else {
        fail("deploy-submit");
    }
}

static void inspect_pending(core_result_t *result, uint64_t window_end)
{
    microkit_msginfo info;
    uint32_t running_mask;

    for (unsigned int monitor = 0; monitor < MONITOR_COUNT; monitor++) {
        unsigned int slot = deploy_pending_slot[monitor];
        if (slot != UINT32_MAX) {
            info = call_monitor(monitor, PC_MONITOR_CALL_DEPLOY_RESULT);
            if (microkit_msginfo_get_label(info) != MON_DEPLOY_IN_PROGRESS) {
                record_deploy_result(&active[monitor][slot], info, slot);
                deploy_pending_slot[monitor] = UINT32_MAX;
            }
        }

        if (active_count[monitor] == 0) {
            continue;
        }

        info = call_monitor(monitor, PC_MONITOR_CALL_QUERY_PROTOCONS);
        if (microkit_msginfo_get_label(info) != MON_NO_ERROR) {
            fail("query-protocons");
        }
        running_mask = (uint32_t)microkit_mr_get(0);

        for (slot = 0; slot < WORKLOAD_PROTOCONS_PER_MONITOR; slot++) {
            active_request_t *request = &active[monitor][slot];
            workload_config_t *config;
            uint64_t start_cycles;
            uint64_t completed_ns;

            if (!request->pending) {
                continue;
            }
            config = (workload_config_t *)(WORKLOAD_CONFIG_BASE + monitor * 0x1000);
            start_cycles = __atomic_load_n(&config->start_cycles[slot],
                                           __ATOMIC_ACQUIRE);
            if (!request->startup_recorded && start_cycles != 0) {
                uint32_t event_index = request->arrival.event_index;

                result->startup_us[event_index] =
                    elapsed_cycles_us(request->dispatch_cycles, start_cycles);
                request->startup_recorded = true;
                result->startup_count++;
            }

            if (!request->result_known ||
                (running_mask & request->mask) != 0) {
                continue;
            }

            if (!request->startup_recorded) {
                fail("missing-startup-marker");
            }

            completed_ns = time_now();
            metric_record(result, METRIC_DEPLOY_OBSERVED,
                          elapsed_us(request->dispatch_ns,
                                     request->deploy_observed_ns));
            metric_record(result, METRIC_EXEC_OBSERVED,
                          elapsed_us(request->deploy_observed_ns,
                                     completed_ns));
            metric_record(result, METRIC_LIFECYCLE,
                          elapsed_us(request->arrival.scheduled_ns,
                                     completed_ns));
            result->completed++;
            if (completed_ns < window_end) {
                result->completed_window++;
            }
            request->pending = false;
            active_count[monitor]--;
        }
    }
}

static void dispatch_ready(core_result_t *result)
{
    for (unsigned int monitor = 0; monitor < MONITOR_COUNT; monitor++) {
        while (queues[monitor].count != 0 &&
               active_count[monitor] < WORKLOAD_PROTOCONS_PER_MONITOR &&
               deploy_pending_slot[monitor] == UINT32_MAX) {
            unsigned int slot = next_slot[monitor];
            while (active[monitor][slot].pending) {
                slot = (slot + 1) % WORKLOAD_PROTOCONS_PER_MONITOR;
            }
            next_slot[monitor] = (slot + 1) % WORKLOAD_PROTOCONS_PER_MONITOR;
            submit_one(result, monitor, slot);

            if (deploy_pending_slot[monitor] != UINT32_MAX) {
                break;
            }
        }
    }
}

static void wait_until_event(uint64_t deadline, uint64_t now)
{
    uint64_t delay = deadline > now ? deadline - now : 1;

    if (delay > TIMER_MAX_DELAY_NS) {
        delay = TIMER_MAX_DELAY_NS;
    }

    if (delay < TIMER_MIN_DELAY_NS) {
        delay = TIMER_MIN_DELAY_NS;
    }

    sddf_timer_set_timeout(timer_config.driver_id, delay);
    microkit_cothread_wait_on_channel(COMPLETION_CHANNEL);
}

static void run_phase(core_result_t *result, uint64_t start)
{
    uint64_t end = start + (uint64_t)MEASURE_MS * 1000000;
    unsigned int sequence = 0;
    uint64_t next;
    uint64_t deadline;
    uint64_t now;

    result->start_ns = start;
    memset(queues, 0, sizeof(queues));
    memset(active, 0, sizeof(active));
    memset(active_count, 0, sizeof(active_count));
    memset(next_slot, 0, sizeof(next_slot));
    for (unsigned int monitor = 0; monitor < MONITOR_COUNT; monitor++) {
        deploy_pending_slot[monitor] = UINT32_MAX;
    }

    for (;;) {
        now = time_now();
        enqueue_arrivals(result, now, start, &sequence);

        inspect_pending(result, end);

        dispatch_ready(result);
        now = time_now();

        if (sequence == TRACE_EVENT_COUNT && queues_empty()) {
            result->finish_ns = now;
            return;
        }

        if (now > end + DRAIN_TIMEOUT_NS) {
            fail("drain-timeout");
        }

        next = sequence < TRACE_EVENT_COUNT
                   ? start + trace_events[sequence].offset_ns
                   : (now < end ? end : end + DRAIN_TIMEOUT_NS);
        deadline = next;
        wait_until_event(deadline, now);
    }
}

static uint32_t percentile(enum metric_id id, uint32_t rank, uint32_t *overflow)
{
    uint32_t count = 0;

    memset(combined_bins, 0, sizeof(combined_bins));

    for (unsigned int core = 0; core < CORE_COUNT; core++) {
        const metric_t *metric = &shared->cores[core].metrics[id];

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

static void print_metric(enum metric_id id, const char *name,
                         unsigned int load, unsigned int repeat)
{
    uint64_t sum = 0;
    uint32_t count = 0;
    uint32_t max = 0;
    uint32_t overflow;
    uint32_t p50;
    uint32_t p99;

    for (unsigned int core = 0; core < CORE_COUNT; core++) {
        const metric_t *metric = &shared->cores[core].metrics[id];

        sum += metric->sum_us;
        count += metric->count;

        if (metric->max_us > max) {
            max = metric->max_us;
        }
    }

    if (count == 0) {
        fail("empty-metric");
    }

    p50 = percentile(id, (count + 1) / 2, &overflow);
    p99 = percentile(id, (count * 99 + 99) / 100, &overflow);

    sddf_printf("TRACE_DEPLOY|LATENCY|load=%u|repeat=%u|metric=%s|count=%u"
                "|mean_us=%lu|p50_us=%u|p99_us=%u|max_us=%u|overflow=%u\n",
                load, repeat, name, count, sum / count, p50, p99, max,
                overflow);
}

static bool all_trace_requests_completed(uint32_t offered, uint32_t dropped,
                                         uint32_t accepted, uint32_t dispatched,
                                         uint32_t completed)
{
    return offered == TRACE_EVENT_COUNT && dropped == 0 &&
           accepted == dispatched && dispatched == completed;
}

static void print_results(unsigned int load, unsigned int repeat)
{
    uint32_t offered = 0;
    uint32_t accepted = 0;
    uint32_t dropped = 0;
    uint32_t dispatched = 0;
    uint32_t completed = 0;
    uint32_t completed_window = 0;
    uint32_t startup_count = 0;
    uint64_t latest_finish = 0;
    uint64_t start = shared->cores[0].start_ns;
    uint64_t duration_ns = (uint64_t)MEASURE_MS * 1000000;
    uint64_t drain_ms;

    for (unsigned int core = 0; core < CORE_COUNT; core++) {
        const core_result_t *result = &shared->cores[core];

        offered += result->offered;
        accepted += result->accepted;
        dropped += result->dropped;
        dispatched += result->dispatched;
        completed += result->completed;
        completed_window += result->completed_window;
        startup_count += result->startup_count;

        if (result->finish_ns > latest_finish) {
            latest_finish = result->finish_ns;
        }

        sddf_printf("TRACE_DEPLOY|CORE|load=%u|repeat=%u|core=%u|offered=%u"
                    "|accepted=%u|completed_window=%u|completed=%u"
                    "|dropped=%u\n", load, repeat, core, result->offered,
                    result->accepted, result->completed_window,
                    result->completed, result->dropped);
        for (unsigned int monitor = 0; monitor < MONITOR_COUNT; monitor++) {
            sddf_printf("TRACE_DEPLOY|MONITOR|core=%u|monitor=%u|offered=%u"
                        "|work_ms=%lu|peak_active=%u\n", core, monitor,
                        result->monitor_offered[monitor],
                        result->monitor_work_ms[monitor],
                        result->monitor_peak_active[monitor]);
        }
    }

    if (!all_trace_requests_completed(offered, dropped, accepted,
                                      dispatched, completed) ||
        startup_count != completed) {
        fail("count-mismatch");
    }

    drain_ms = latest_finish > start + duration_ns
                   ? (latest_finish - (start + duration_ns)) / 1000000
                   : 0;

    sddf_printf("TRACE_DEPLOY|RESULT|load=%u|repeat=%u|cores=%u|monitors=%u"
                "|offered=%u|accepted=%u|completed_window=%u|completed=%u"
                "|dropped=%u|throughput=%lu|drain_ms=%lu\n",
                load, repeat, CORE_COUNT, MONITOR_COUNT, offered, accepted,
                completed_window, completed, dropped,
                (uint64_t)completed_window * UINT64_C(1000000000) / duration_ns,
                drain_ms);

    print_metric(METRIC_ARRIVAL_LAG, "arrival_lag", load, repeat);
    print_metric(METRIC_LOCAL_QUEUE, "local_queue", load, repeat);
    print_metric(METRIC_OFFERED_QUEUE, "offered_queue", load, repeat);
    print_metric(METRIC_DEPLOY_OBSERVED, "deploy_observed", load, repeat);
    print_metric(METRIC_EXEC_OBSERVED, "execution_observed", load, repeat);
    print_metric(METRIC_LIFECYCLE, "lifecycle", load, repeat);
    for (unsigned int event = 0; event < TRACE_EVENT_COUNT; event++) {
        unsigned int core = trace_events[event].issuer_core;
        uint32_t startup_us = shared->cores[core].startup_us[event];

        if (startup_us == 0) {
            fail("missing-startup-sample");
        }
        sddf_printf("TRACE_DEPLOY|STARTUP|event=%u|us=%u\n",
                    event, startup_us);
    }
}

static void benchmark(void)
{
    core_result_t *result = &shared->cores[CORE_ID];
    uint64_t start;

    wait_for_monitors();
    load_payload();

    for (unsigned int monitor = 0; monitor < MONITOR_COUNT; monitor++) {
        prewarm_monitor(monitor);
    }

    calibrate_cycles();

    sddf_printf("TRACE_DEPLOY|PHASE|core=%u|stage=measure_begin\n", CORE_ID);
    memset(result, 0, sizeof(*result));
    start = phase_barrier();
    run_phase(result, start);
    sddf_printf("TRACE_DEPLOY|PHASE|core=%u|stage=measure_end\n", CORE_ID);
    (void)phase_barrier();

    if (CORE_ID == 0) {
        print_results(TRACE_EVENT_COUNT, 0);
        sddf_printf("TRACE_DEPLOY|TRACE|events=%u|functions=%u\n",
                    TRACE_EVENT_COUNT, TRACE_FUNCTION_COUNT);
    }

    if (CORE_ID == 0) {
        sddf_printf("TRACE_DEPLOY|ALL_PASS\n");
    }
}

void init(void)
{
    stack_ptrs_arg_array_t stacks = {
        (uintptr_t)cothread_stacks[0],
        (uintptr_t)cothread_stacks[1],
    };

    serial_queue_init(&serial_tx_queue, serial_config.tx.queue.vaddr,
                      serial_config.tx.data.size, serial_config.tx.data.vaddr);
    serial_putchar_init(serial_config.tx.id, &serial_tx_queue);
    microkit_cothread_init(&cothread_control, COTHREAD_STACK_SIZE, stacks);

    if (microkit_cothread_spawn(benchmark, NULL) == LIBMICROKITCO_NULL_HANDLE) {
        fail("spawn");
    }

    microkit_cothread_yield();
}

void notified(microkit_channel ch)
{
    if (ch == COMPLETION_CHANNEL) {
        completion_events++;
    }

    if (ch == COMPLETION_CHANNEL || ch == timer_config.driver_id) {
        microkit_cothread_recv_ntfn(COMPLETION_CHANNEL);
    }
}
