/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <string.h>
#include <libmicrokitco.h>
#include <sddf/util/printf.h>
#include <carrels-user.h>
#include <pcmcall/error.h>

#include "benchmark.h"
#include "load_stats.h"

#define QUEUE_DEPTH 2048
#define DRAIN_TIMEOUT_NS UINT64_C(30000000000)
#define TIMER_MIN_DELAY_NS UINT64_C(100000)

static const uint32_t offered_rates[] = {LOAD_RATES};

typedef struct {
    uint64_t scheduled_ns;
    uint64_t arrived_ns;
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
    uint64_t deploy_observed_ns;
    uint32_t mask;
    bool pending;
    bool result_known;
} active_request_t;

_Static_assert(sizeof(shared_results_t) <= RESULTS_SIZE,
               "load results exceed their shared memory region");

/* Absolute arrivals are interleaved across Monitors, independently of completions. */
typedef struct {
    uint64_t start_ns;
    uint64_t end_ns;
    uint64_t interval_ns;
    uint64_t sequence;
} arrival_schedule_t;

static arrival_queue_t queues[MONITOR_COUNT];
static active_request_t active[MONITOR_COUNT];
static shared_results_t *const shared = (shared_results_t *)RESULTS_VADDR;

static uint64_t phase_barrier(void)
{
    uint32_t generation;
    uint32_t arrived;

    generation = __atomic_load_n(&shared->generation, __ATOMIC_ACQUIRE);
    arrived = __atomic_add_fetch(&shared->arrived, 1, __ATOMIC_ACQ_REL);

    if (arrived == CORE_COUNT) {
        shared->phase_start_ns = benchmark_time_now() + UINT64_C(100000000);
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
        if (queues[monitor].count != 0 || active[monitor].pending) {
            return false;
        }
    }

    return true;
}

static void enqueue_arrivals(core_result_t *result, uint64_t now, arrival_schedule_t *schedule)
{
    arrival_queue_t *queue;
    unsigned int monitor;
    uint64_t scheduled;

    scheduled = schedule->start_ns + schedule->sequence * schedule->interval_ns;

    while (scheduled <= now && scheduled < schedule->end_ns) {
        monitor = (unsigned int)(schedule->sequence % MONITOR_COUNT);
        queue = &queues[monitor];
        result->offered++;

        if (queue->count == QUEUE_DEPTH) {
            result->dropped++;
        } else {
            queue->entries[queue->tail] = (arrival_t){scheduled, now};
            queue->tail = (queue->tail + 1) % QUEUE_DEPTH;
            queue->count++;
            result->accepted++;
            load_stats_record(result, METRIC_ARRIVAL_LAG, load_elapsed_us(scheduled, now));
        }

        schedule->sequence++;
        scheduled = schedule->start_ns + schedule->sequence * schedule->interval_ns;
    }
}

static void record_deploy_result(active_request_t *request, microkit_msginfo info)
{
    seL4_Word error = microkit_msginfo_get_label(info);

    if (error != MON_NO_ERROR || microkit_mr_get(PC_DEPLOY_RESULT_DEPLOYED_COUNT) != 1) {
        benchmark_fail("deploy-result");
    }

    request->mask = (uint32_t)microkit_mr_get(PC_DEPLOY_RESULT_PROTOCON_MASK);

    if (request->mask == 0) {
        benchmark_fail("empty-deploy-mask");
    }

    request->deploy_observed_ns = benchmark_time_now();
    request->result_known = true;
}

static void submit_one(core_result_t *result, unsigned int monitor)
{
    arrival_queue_t *queue = &queues[monitor];
    active_request_t *request = &active[monitor];
    microkit_msginfo info;
    seL4_Word error;

    request->arrival = queue->entries[queue->head];
    queue->head = (queue->head + 1) % QUEUE_DEPTH;
    queue->count--;
    request->dispatch_ns = benchmark_time_now();
    request->result_known = false;
    request->pending = true;

    load_stats_record(result,
                      METRIC_LOCAL_QUEUE,
                      load_elapsed_us(request->arrival.arrived_ns, request->dispatch_ns));
    load_stats_record(result,
                      METRIC_OFFERED_QUEUE,
                      load_elapsed_us(request->arrival.scheduled_ns, request->dispatch_ns));
    result->dispatched++;

    info = benchmark_submit(monitor);
    error = microkit_msginfo_get_label(info);

    if (error == MON_NO_ERROR) {
        record_deploy_result(request, info);
    } else if (error != MON_DEPLOY_IN_PROGRESS) {
        benchmark_fail("deploy-submit");
    }
}

static bool inspect_one(core_result_t *result, unsigned int monitor, uint64_t window_end)
{
    active_request_t *request = &active[monitor];
    microkit_msginfo info;
    seL4_Word error;
    uint64_t completed_ns;

    if (!request->pending) {
        return false;
    }

    if (!request->result_known) {
        info = benchmark_query(monitor, PC_MONITOR_CALL_DEPLOY_RESULT);
        error = microkit_msginfo_get_label(info);

        if (error == MON_DEPLOY_IN_PROGRESS) {
            return false;
        }

        record_deploy_result(request, info);
    }

    info = benchmark_query(monitor, PC_MONITOR_CALL_QUERY_PROTOCONS);

    if (microkit_msginfo_get_label(info) != MON_NO_ERROR) {
        benchmark_fail("query-protocons");
    }

    if (((uint32_t)microkit_mr_get(0) & request->mask) != 0) {
        return false;
    }

    completed_ns = benchmark_time_now();
    load_stats_record(result,
                      METRIC_DEPLOY_OBSERVED,
                      load_elapsed_us(request->dispatch_ns, request->deploy_observed_ns));
    load_stats_record(result,
                      METRIC_LIFECYCLE,
                      load_elapsed_us(request->arrival.scheduled_ns, completed_ns));
    result->completed++;

    if (completed_ns < window_end) {
        result->completed_window++;
    }

    request->pending = false;
    return true;
}

static void dispatch_ready(core_result_t *result, uint64_t window_end)
{
    for (unsigned int monitor = 0; monitor < MONITOR_COUNT; monitor++) {
        if (active[monitor].pending || queues[monitor].count == 0) {
            continue;
        }

        submit_one(result, monitor);
        (void)inspect_one(result, monitor, window_end);
    }
}

static void inspect_pending(core_result_t *result, uint64_t window_end)
{
    for (unsigned int monitor = 0; monitor < MONITOR_COUNT; monitor++) {
        (void)inspect_one(result, monitor, window_end);
    }
}

static void wait_until_event(uint64_t deadline, uint64_t now)
{
    uint64_t delay = deadline > now ? deadline - now : 1;

    if (delay < TIMER_MIN_DELAY_NS) {
        delay = TIMER_MIN_DELAY_NS;
    }

    benchmark_wait_for_event(delay);
}

static void finish_window(core_result_t *result, uint64_t now, uint64_t window_end)
{
    /* All arrivals and deployment lifecycles are complete. Finish the empty
     * tail without depending on another shared timer notification. */
    while (now < window_end) {
        seL4_Yield();
        now = benchmark_time_now();
    }

    result->finish_ns = now;
}

static void run_phase(core_result_t *result, uint32_t rate, uint32_t duration_ms, uint64_t start)
{
    arrival_schedule_t schedule = {.start_ns = start};
    uint64_t requests_per_second;
    uint64_t duration_ns;
    uint64_t drain_deadline;
    uint64_t next;
    uint64_t deadline;
    uint64_t now;
    uint32_t seen_events;

    requests_per_second = (uint64_t)rate * MONITOR_COUNT;
    duration_ns = (uint64_t)duration_ms * UINT64_C(1000000);
    schedule.interval_ns = UINT64_C(1000000000) / requests_per_second;
    schedule.end_ns = start + duration_ns;
    drain_deadline = schedule.end_ns + DRAIN_TIMEOUT_NS;
    seen_events = benchmark_completion_events();
    result->start_ns = start;
    memset(queues, 0, sizeof(queues));
    memset(active, 0, sizeof(active));

    for (;;) {
        now = benchmark_time_now();
        enqueue_arrivals(result, now, &schedule);

        if (benchmark_completion_events() != seen_events) {
            seen_events = benchmark_completion_events();
            inspect_pending(result, schedule.end_ns);
        }

        dispatch_ready(result, schedule.end_ns);
        now = benchmark_time_now();

        next = start + schedule.sequence * schedule.interval_ns;
        if (next >= schedule.end_ns && queues_empty()) {
            finish_window(result, now, schedule.end_ns);
            return;
        }

        if (now > drain_deadline) {
            benchmark_fail("drain-timeout");
        }

        deadline = next < schedule.end_ns ? next : schedule.end_ns;
        if (now >= schedule.end_ns) {
            deadline = drain_deadline;
        }
        wait_until_event(deadline, now);
    }
}

static void run_warmup(core_result_t *result, uint32_t rate)
{
    uint64_t start;

    if (LOAD_WARMUP_MS == 0) {
        return;
    }

    sddf_printf("FANOUT_LOAD|PHASE|core=%u|load=%u|stage=warmup_begin\n", CORE_ID, rate);

    memset(result, 0, sizeof(*result));

    start = phase_barrier();

    run_phase(result, rate, LOAD_WARMUP_MS, start);

    sddf_printf("FANOUT_LOAD|PHASE|core=%u|load=%u|stage=warmup_end\n", CORE_ID, rate);

    (void)phase_barrier();
}

static void run_measurement(core_result_t *result, uint32_t rate, unsigned int repeat)
{
    uint64_t start;

    sddf_printf("FANOUT_LOAD|PHASE|core=%u|load=%u|repeat=%u|stage=measure_begin\n",
                CORE_ID,
                rate,
                repeat);
    memset(result, 0, sizeof(*result));

    start = phase_barrier();
    run_phase(result, rate, LOAD_MEASURE_MS, start);

    sddf_printf("FANOUT_LOAD|PHASE|core=%u|load=%u|repeat=%u|stage=measure_end\n",
                CORE_ID,
                rate,
                repeat);

    (void)phase_barrier();

    if (CORE_ID == 0) {
        load_stats_print(shared, rate, repeat);
    }

    (void)phase_barrier();
}

void run_benchmark(void)
{
    core_result_t *result = &shared->cores[CORE_ID];
    size_t rate_count = sizeof(offered_rates) / sizeof(offered_rates[0]);

    benchmark_wait_for_monitors();
    benchmark_load_payloads();
    for (unsigned int monitor = 0; monitor < MONITOR_COUNT; monitor++) {
        benchmark_prime_monitor(monitor);
    }

    for (size_t index = 0; index < rate_count; index++) {
        uint32_t rate = offered_rates[index];
        if (rate == 0) {
            benchmark_fail("zero-arrival-rate");
        }

        run_warmup(result, rate);
        for (unsigned int repeat = 0; repeat < LOAD_REPEATS; repeat++) {
            run_measurement(result, rate, repeat);
        }
    }

    if (CORE_ID == 0) {
        sddf_printf("FANOUT_LOAD|ALL_PASS\n");
    }
}
