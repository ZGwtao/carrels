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
#include <sddf/timer/client.h>
#include <sddf/timer/config.h>
#include <sddf/util/printf.h>

#include <carrels-user.h>
#include <pcmcall/error.h>

#define MONITOR_CHANNEL 1
#define RAMFS_START_CHANNEL 18
#define MONITOR_COMPLETION_CHANNEL 30
#define PAYLOAD_VADDR 0x0b000000
#define BARRIER_VADDR 0x0c000000
#define COTHREAD_STACK_SIZE 0x10000

#ifndef WARMUP_ROUNDS
#define WARMUP_ROUNDS 100
#endif

#ifndef SAMPLE_ROUNDS
#define SAMPLE_ROUNDS 1000
#endif

#ifndef BATCH_SIZE
#define BATCH_SIZE 4
#endif

#ifndef ISSUER_COUNT
#define ISSUER_COUNT 2
#endif

#ifndef MONITOR_DISTRIBUTED
#define MONITOR_DISTRIBUTED 0
#endif

__attribute__((section(".serial_client_config"))) serial_client_config_t serial_config;
__attribute__((section(".timer_client_config"))) timer_client_config_t timer_config;
extern char benchmark_payload_start[];
extern char benchmark_payload_end[];

static serial_queue_handle_t serial_tx_queue;
static co_control_t cothread_control;
static char cothread_stacks[2][COTHREAD_STACK_SIZE];

typedef struct {
    unsigned int arrivals;
    unsigned int generation;
} benchmark_barrier_t;

static benchmark_barrier_t *const barrier = (benchmark_barrier_t *)BARRIER_VADDR;
static uint64_t time_ns(void)
{
    return sddf_timer_time_now(timer_config.driver_id);
}

static void cpu_relax(void)
{
#if defined(__x86_64__)
    __asm__ volatile("pause" ::: "memory");
#else
    __asm__ volatile("yield" ::: "memory");
#endif
}

static unsigned int issuer_id(void)
{
    size_t length = 0;

    while (length < sizeof(microkit_name) && microkit_name[length] != '\0') {
        length++;
    }

    if (length == 0 || length == sizeof(microkit_name)) {
        sddf_printf("MONITOR_SCALING|ERROR|invalid-issuer-name\n");
        microkit_internal_crash(-1);
    }

    char suffix = microkit_name[length - 1];

    if (suffix < '0' || suffix >= '0' + ISSUER_COUNT) {
        sddf_printf("MONITOR_SCALING|ERROR|invalid-issuer-name\n");
        microkit_internal_crash(-1);
    }

    return (unsigned int)(suffix - '0');
}

static void load_payload(void)
{
    size_t payload_size = (size_t)(benchmark_payload_end - benchmark_payload_start);

    if (payload_size > 0x800000) {
        sddf_printf("MONITOR_SCALING|ERROR|payload-too-large\n");
        microkit_internal_crash(-1);
    }

    memcpy((void *)PAYLOAD_VADDR, benchmark_payload_start, payload_size);
}

static void wait_for_monitor(void)
{
    microkit_msginfo info;
    pc_monitor_status_t status;

    do {
        microkit_mr_set(0, PC_MONITOR_CALL_QUERY_STATUS);
        info = microkit_ppcall(MONITOR_CHANNEL, microkit_msginfo_new(0, 1));

        if (microkit_msginfo_get_label(info) != MON_NO_ERROR) {
            sddf_printf("MONITOR_SCALING|ERROR|monitor-status|error=%lu\n",
                        microkit_msginfo_get_label(info));
            microkit_internal_crash(-1);
        }

        status = (pc_monitor_status_t)microkit_mr_get(0);

        if (status == PC_MONITOR_STATUS_BOOTING) {
#if defined(__x86_64__)
            cpu_relax();
#else
            seL4_Yield();
#endif
        }
    } while (status == PC_MONITOR_STATUS_BOOTING);

    if (status != PC_MONITOR_STATUS_READY) {
        sddf_printf("MONITOR_SCALING|ERROR|invalid-monitor-status|status=%u\n",
                    (unsigned int)status);
        microkit_internal_crash(-1);
    }
}

static uint32_t deploy_batch(void)
{
    microkit_msginfo info;
    seL4_Word error;

    microkit_mr_set(0, PC_MONITOR_CALL_DEPLOY);
    microkit_mr_set(1, BATCH_SIZE);
    info = microkit_ppcall(MONITOR_CHANNEL, microkit_msginfo_new(0, 2));
    error = microkit_msginfo_get_label(info);

    if (error != MON_NO_ERROR) {
        if (error != MON_DEPLOY_IN_PROGRESS) {
            sddf_printf("MONITOR_SCALING|ERROR|deploy|error=%lu\n", error);
            microkit_internal_crash(-1);
        }

        /* Deployment completion and early payload termination share the
         * requester channel, so keep waiting until the result is ready. */
        do {
            microkit_cothread_wait_on_channel(MONITOR_COMPLETION_CHANNEL);
            microkit_mr_set(0, PC_MONITOR_CALL_DEPLOY_RESULT);
            info = microkit_ppcall(MONITOR_CHANNEL, microkit_msginfo_new(0, 1));
            error = microkit_msginfo_get_label(info);
        } while (error == MON_DEPLOY_IN_PROGRESS);
    }

    if (error != MON_NO_ERROR ||
        microkit_mr_get(PC_DEPLOY_RESULT_DEPLOYED_COUNT) != BATCH_SIZE) {
        sddf_printf("MONITOR_SCALING|ERROR|result|error=%lu\n", error);
        microkit_internal_crash(-1);
    }

    return (uint32_t)microkit_mr_get(PC_DEPLOY_RESULT_PROTOCON_MASK);
}

static uint32_t running_protocons(void)
{
    microkit_msginfo info;

    microkit_mr_set(0, PC_MONITOR_CALL_QUERY_PROTOCONS);
    info = microkit_ppcall(MONITOR_CHANNEL, microkit_msginfo_new(0, 1));

    if (microkit_msginfo_get_label(info) != MON_NO_ERROR) {
        sddf_printf("MONITOR_SCALING|ERROR|query\n");
        microkit_internal_crash(-1);
    }

    return (uint32_t)microkit_mr_get(0);
}

static void wait_for_reclamation(uint32_t deployed_mask)
{
    while ((running_protocons() & deployed_mask) != 0) {
        /* The Monitor notifies this channel when a payload terminates. Block
         * instead of polling with seL4_Yield(), which exhausts the caller's
         * scheduling-context budget on an MCS kernel. */
        microkit_cothread_wait_on_channel(MONITOR_COMPLETION_CHANNEL);
    }
}

static void synchronise_issuers(void)
{
    unsigned int generation = __atomic_load_n(&barrier->generation, __ATOMIC_ACQUIRE);
    unsigned int previous = __atomic_fetch_add(&barrier->arrivals, 1, __ATOMIC_ACQ_REL);

    if (previous + 1 == ISSUER_COUNT) {
        __atomic_store_n(&barrier->arrivals, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&barrier->generation, generation + 1, __ATOMIC_RELEASE);
    } else {
        while (__atomic_load_n(&barrier->generation, __ATOMIC_ACQUIRE) == generation) {
            /* Each issuer runs on a different core. Keep the wait local: an
             * seL4_Yield() would discard this MCS scheduling context's
             * remaining budget and contaminate the following measurement. */
            cpu_relax();
        }
    }
}

static void run_rounds(unsigned int count)
{
    for (unsigned int round = 0; round < count; round++) {
        uint32_t deployed = deploy_batch();
        wait_for_reclamation(deployed);
    }
}

static void synchronise_payload(void)
{
    synchronise_issuers();
}

static void prime_service_cache(void)
{
    unsigned int id = issuer_id();

    /* Distributed Monitors own independent service caches and RAMFS
     * backends. Prime one cache at a time so cold filesystem I/O remains
     * outside the parallel warm-up and measured phases. */
    for (unsigned int turn = 0; turn < ISSUER_COUNT; turn++) {
        if (id == turn) {
            run_rounds(1);
        }

        synchronise_issuers();
    }
}

static void report_result(uint64_t started_at)
{
    unsigned int id = issuer_id();

    if (id != 0) {
        return;
    }

    uint64_t makespan = time_ns() - started_at;
    uint64_t instances = (uint64_t)ISSUER_COUNT * SAMPLE_ROUNDS * BATCH_SIZE;
    uint64_t throughput = instances * 1000000000ULL / makespan;

    sddf_printf("MONITOR_SCALING|RESULT|makespan_ns=%lu|instances=%lu|throughput=%lu\n",
                makespan,
                instances,
                throughput);
    sddf_printf("MONITOR_SCALING|PASS\n");
}

static void benchmark(void)
{
    unsigned int id = issuer_id();

    wait_for_monitor();

    /* Distributed RAMFS instances boot from the highest-numbered Monitor
     * down. Once this issuer's Monitor is ready, release the previous RAMFS. */
    if (MONITOR_DISTRIBUTED && id > 0) {
        microkit_cothread_wait_on_channel(RAMFS_START_CHANNEL);
        microkit_notify(RAMFS_START_CHANNEL);
    }

    synchronise_issuers();

    if (id == 0) {
        load_payload();
    }

    synchronise_payload();
    prime_service_cache();
    run_rounds(WARMUP_ROUNDS);
    synchronise_issuers();

    uint64_t started_at = id == 0 ? time_ns() : 0;
    synchronise_issuers();
    run_rounds(SAMPLE_ROUNDS);
    synchronise_issuers();
    report_result(started_at);
}

void init(void)
{
    serial_queue_init(&serial_tx_queue,
                      serial_config.tx.queue.vaddr,
                      serial_config.tx.data.size,
                      serial_config.tx.data.vaddr);
    serial_putchar_init(serial_config.tx.id, &serial_tx_queue);

    stack_ptrs_arg_array_t stacks = {
        (uintptr_t)cothread_stacks[0],
        (uintptr_t)cothread_stacks[1],
    };
    microkit_cothread_init(&cothread_control, COTHREAD_STACK_SIZE, stacks);

    if (microkit_cothread_spawn(benchmark, NULL) == LIBMICROKITCO_NULL_HANDLE) {
        microkit_internal_crash(-1);
    }

    microkit_cothread_yield();
}

void notified(microkit_channel ch)
{
    microkit_cothread_recv_ntfn(ch);
}
