/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <assert.h>
#include <carrels-user.h>
#include <libmicrokitco.h>
#include <pcmcall/error.h>
#include <sddf/serial/config.h>
#include <sddf/serial/queue.h>
#include <sddf/timer/client.h>
#include <sddf/timer/config.h>
#include <sddf/util/printf.h>
#include <string.h>

#include "benchmark.h"

#define COTHREAD_STACK_SIZE 0x10000

__attribute__((section(".serial_client_config"))) serial_client_config_t serial_config;
__attribute__((section(".timer_client_config"))) timer_client_config_t timer_config;
extern char benchmark_payload_start[];
extern char benchmark_payload_end[];

static serial_queue_handle_t serial_tx_queue;
static co_control_t cothread_control;
static char cothread_stacks[2][COTHREAD_STACK_SIZE];
static volatile uint32_t completion_events;

void benchmark_fail(const char *reason)
{
#ifdef BENCH_LOAD_MODE
    sddf_printf("FANOUT_LOAD|ERROR|core=%u|reason=%s\n", CORE_ID, reason);
#else
    sddf_printf("MONITOR_FANOUT|ERROR|core=%u|reason=%s\n", CORE_ID, reason);
#endif
    microkit_internal_crash(-1);
}

uint64_t benchmark_time_now(void)
{
    return sddf_timer_time_now(timer_config.driver_id);
}

microkit_msginfo benchmark_query(unsigned int monitor, seL4_Word operation)
{
    microkit_msginfo info;

    microkit_mr_set(0, operation);
    info = microkit_ppcall(monitor, microkit_msginfo_new(0, 1));
    return info;
}

void benchmark_wait_for_monitors(void)
{
    microkit_msginfo info;
    pc_monitor_status_t status;

    for (unsigned int monitor = 0; monitor < MONITOR_COUNT; monitor++) {
        do {
            info = benchmark_query(monitor, PC_MONITOR_CALL_QUERY_STATUS);
            if (microkit_msginfo_get_label(info) != MON_NO_ERROR) {
                benchmark_fail("monitor-status");
            }

            status = (pc_monitor_status_t)microkit_mr_get(0);
            if (status == PC_MONITOR_STATUS_BOOTING) {
                seL4_Yield();
            }
        } while (status == PC_MONITOR_STATUS_BOOTING);

        if (status != PC_MONITOR_STATUS_READY) {
            benchmark_fail("monitor-not-ready");
        }
    }
}

void benchmark_load_payloads(void)
{
    size_t size = benchmark_payload_end - benchmark_payload_start;

    if (size > PAYLOAD_CAPACITY) {
        benchmark_fail("payload-too-large");
    }

    for (unsigned int monitor = 0; monitor < MONITOR_COUNT; monitor++) {
        uintptr_t address = PAYLOAD_VADDR + monitor * PAYLOAD_STRIDE;
        memcpy((void *)address, benchmark_payload_start, size);
    }
}

microkit_msginfo benchmark_submit(unsigned int monitor)
{
    microkit_msginfo info;
    seL4_Word error;

    microkit_mr_set(0, PC_MONITOR_CALL_DEPLOY);
    microkit_mr_set(1, 1);
    info = microkit_ppcall(monitor, microkit_msginfo_new(0, 2));
    error = microkit_msginfo_get_label(info);
    if (error != MON_NO_ERROR && error != MON_DEPLOY_IN_PROGRESS) {
        benchmark_fail("deploy-submit");
    }

    return info;
}

bool benchmark_collect(unsigned int monitor, uint32_t *mask)
{
    microkit_msginfo info;
    seL4_Word error;

    info = benchmark_query(monitor, PC_MONITOR_CALL_DEPLOY_RESULT);
    error = microkit_msginfo_get_label(info);
    if (error == MON_DEPLOY_IN_PROGRESS) {
        return false;
    }

    if (error != MON_NO_ERROR || microkit_mr_get(PC_DEPLOY_RESULT_DEPLOYED_COUNT) != 1) {
        benchmark_fail("deploy-result");
    }

    *mask = (uint32_t)microkit_mr_get(PC_DEPLOY_RESULT_PROTOCON_MASK);
    if (*mask == 0) {
        benchmark_fail("empty-deploy-mask");
    }

    return true;
}

bool benchmark_reclaimed(unsigned int monitor, uint32_t mask)
{
    microkit_msginfo info;

    info = benchmark_query(monitor, PC_MONITOR_CALL_QUERY_PROTOCONS);
    if (microkit_msginfo_get_label(info) != MON_NO_ERROR) {
        benchmark_fail("query-protocons");
    }

    return ((uint32_t)microkit_mr_get(0) & mask) == 0;
}

void benchmark_prime_monitor(unsigned int monitor)
{
    uint32_t mask;
    bool ready;

    benchmark_submit(monitor);
    for (;;) {
        ready = benchmark_collect(monitor, &mask);
        if (ready) {
            break;
        }

        seL4_Yield();
    }

    while (!benchmark_reclaimed(monitor, mask)) {
        seL4_Yield();
    }
}

void benchmark_wait_for_event(uint64_t delay_ns)
{
    sddf_timer_set_timeout(timer_config.driver_id, delay_ns);
    microkit_cothread_wait_on_channel(COMPLETION_CHANNEL);
}

uint32_t benchmark_completion_events(void)
{
    return completion_events;
}

void init(void)
{
    microkit_cothread_ref_t worker;
    stack_ptrs_arg_array_t stacks = {
        (uintptr_t)cothread_stacks[0],
        (uintptr_t)cothread_stacks[1],
    };

    assert(serial_config_check_magic(&serial_config));
    assert(timer_config_check_magic(&timer_config));
    serial_queue_init(&serial_tx_queue,
                      serial_config.tx.queue.vaddr,
                      serial_config.tx.data.size,
                      serial_config.tx.data.vaddr);
    serial_putchar_init(serial_config.tx.id, &serial_tx_queue);
    microkit_cothread_init(&cothread_control, COTHREAD_STACK_SIZE, stacks);
    worker = microkit_cothread_spawn(run_benchmark, NULL);
    if (worker == LIBMICROKITCO_NULL_HANDLE) {
        benchmark_fail("spawn");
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
