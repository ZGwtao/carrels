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
#include <sddf/util/printf.h>

#include <carrels-user.h>
#include <pcmcall/error.h>

#define MONITOR_CHANNEL 1
#define MONITOR_COMPLETION_CHANNEL 30
#define PAYLOAD_VADDR 0x0b000000
#define PAYLOAD_CAPACITY 0x800000
#define COTHREAD_STACK_SIZE 0x10000

enum {
    AUTOMATIC_TARGET = -1,
    SMALL_PD = 0,
    MEDIUM_PD = 1,
    LARGE_PD = 2,
};

__attribute__((section(".serial_client_config"))) serial_client_config_t serial_config;

extern char payload_small_start[], payload_small_end[];
extern char payload_medium_start[], payload_medium_end[];
extern char payload_large_start[], payload_large_end[];
extern char payload_image_heavy_start[], payload_image_heavy_end[];

typedef struct {
    const char *start;
    const char *end;
} payload_t;

typedef struct {
    const char *name;
    const payload_t *payload;
    int target;
    uint64_t minimum_heap_size;
    pc_monitor_error expected_error;
    unsigned int expected_target;
} deployment_case_t;

static const payload_t small_payload = {payload_small_start, payload_small_end};
static const payload_t medium_payload = {payload_medium_start, payload_medium_end};
static const payload_t large_payload = {payload_large_start, payload_large_end};
static const payload_t image_heavy_payload = {
    payload_image_heavy_start,
    payload_image_heavy_end,
};

/* Omitted heap requirements exercise the original deployment message format. */
static const deployment_case_t deployment_cases[] = {
    {
        .name = "small-to-small",
        .payload = &small_payload,
        .target = SMALL_PD,
        .expected_target = SMALL_PD,
    },
    {
        .name = "medium-to-small-rejected",
        .payload = &medium_payload,
        .target = SMALL_PD,
        .expected_error = MON_NO_AVAIL_PC,
    },
    {
        .name = "medium-auto",
        .payload = &medium_payload,
        .target = AUTOMATIC_TARGET,
        .expected_target = MEDIUM_PD,
    },
    {
        .name = "large-to-medium-rejected",
        .payload = &large_payload,
        .target = MEDIUM_PD,
        .expected_error = MON_NO_AVAIL_PC,
    },
    {
        .name = "large-auto",
        .payload = &large_payload,
        .target = AUTOMATIC_TARGET,
        .expected_target = LARGE_PD,
    },
    {
        .name = "image-to-small-rejected",
        .payload = &image_heavy_payload,
        .target = SMALL_PD,
        .expected_error = MON_NO_AVAIL_PC,
    },
    {
        .name = "image-auto",
        .payload = &image_heavy_payload,
        .target = AUTOMATIC_TARGET,
        .expected_target = MEDIUM_PD,
    },
    {
        .name = "default-small",
        .payload = &small_payload,
        .target = AUTOMATIC_TARGET,
        .expected_target = SMALL_PD,
    },
    {
        .name = "heap-requires-large",
        .payload = &small_payload,
        .target = AUTOMATIC_TARGET,
        .minimum_heap_size = 0x100000,
        .expected_target = LARGE_PD,
    },
    {
        .name = "small-redeploy",
        .payload = &small_payload,
        .target = SMALL_PD,
        .expected_target = SMALL_PD,
    },
};

static serial_queue_handle_t serial_tx_queue;

static co_control_t cothread_control;
static char cothread_stacks[2][COTHREAD_STACK_SIZE];

static void fail(const char *step, seL4_Word error)
{
    sddf_printf("PD_MEMORY_TEST|FAIL|%s|error=%lu\n", step, error);
    microkit_internal_crash(-1);
}

static void wait_for_monitor(void)
{
    microkit_msginfo info;
    pc_monitor_status_t status;
    seL4_Word error;

    do {
        microkit_mr_set(0, PC_MONITOR_CALL_QUERY_STATUS);
        info = microkit_ppcall(MONITOR_CHANNEL, microkit_msginfo_new(0, 1));
        error = microkit_msginfo_get_label(info);
        if (error != MON_NO_ERROR) {
            fail("monitor-status", error);
        }

        status = (pc_monitor_status_t)microkit_mr_get(0);
        if (status == PC_MONITOR_STATUS_BOOTING) {
            seL4_Yield();
        }
    } while (status == PC_MONITOR_STATUS_BOOTING);

    if (status != PC_MONITOR_STATUS_READY) {
        fail("monitor-not-ready", status);
    }
}

static void load_payload(const payload_t *payload)
{
    size_t size = (size_t)(payload->end - payload->start);

    if (size > PAYLOAD_CAPACITY) {
        fail("requester-payload-too-large", size);
    }

    memcpy((void *)PAYLOAD_VADDR, payload->start, size);
}

static microkit_msginfo submit_deployment(const deployment_case_t *test)
{
    unsigned int message_length;
    unsigned int heap_register;

    if (test->target == AUTOMATIC_TARGET) {
        microkit_mr_set(0, PC_MONITOR_CALL_DEPLOY);
        microkit_mr_set(1, 1);
        message_length = 2;
        heap_register = 2;
    } else {
        microkit_mr_set(0, PC_MONITOR_CALL_DEPLOY_TO_PROTOCON);
        microkit_mr_set(1, (seL4_Word)test->target);
        microkit_mr_set(2, 0);
        microkit_mr_set(3, 0);
        message_length = 4;
        heap_register = 4;
    }

    if (test->minimum_heap_size != 0) {
        microkit_mr_set(heap_register, test->minimum_heap_size);
        message_length++;
    }

    return microkit_ppcall(MONITOR_CHANNEL, microkit_msginfo_new(0, message_length));
}

static seL4_Word await_deployment(microkit_msginfo info, uint32_t *deployed_mask)
{
    seL4_Word error = microkit_msginfo_get_label(info);

    while (error == MON_DEPLOY_IN_PROGRESS) {
        microkit_cothread_wait_on_channel(MONITOR_COMPLETION_CHANNEL);
        microkit_mr_set(0, PC_MONITOR_CALL_DEPLOY_RESULT);
        info = microkit_ppcall(MONITOR_CHANNEL, microkit_msginfo_new(0, 1));
        error = microkit_msginfo_get_label(info);
    }

    *deployed_mask =
        error == MON_NO_ERROR ? (uint32_t)microkit_mr_get(PC_DEPLOY_RESULT_PROTOCON_MASK) : 0;
    return error;
}

static void wait_for_reclamation(uint32_t mask)
{
    microkit_msginfo info;

    for (;;) {
        microkit_mr_set(0, PC_MONITOR_CALL_QUERY_PROTOCONS);
        info = microkit_ppcall(MONITOR_CHANNEL, microkit_msginfo_new(0, 1));
        if (microkit_msginfo_get_label(info) != MON_NO_ERROR) {
            fail("query", microkit_msginfo_get_label(info));
        }

        if (((uint32_t)microkit_mr_get(0) & mask) == 0) {
            return;
        }

        microkit_cothread_wait_on_channel(MONITOR_COMPLETION_CHANNEL);
    }
}

static void check_deployment(const deployment_case_t *test)
{
    microkit_msginfo info;
    uint32_t mask;
    uint32_t expected_mask;
    seL4_Word error;

    load_payload(test->payload);
    info = submit_deployment(test);
    error = await_deployment(info, &mask);
    if (error != test->expected_error) {
        fail(test->name, error);
    }

    if (error == MON_NO_ERROR) {
        expected_mask = (uint32_t)1U << test->expected_target;
        if (mask != expected_mask) {
            fail(test->name, error);
        }

        wait_for_reclamation(mask);
    }

    sddf_printf("PD_MEMORY_TEST|PASS|%s\n", test->name);
}

static void run(void)
{
    size_t case_count = sizeof(deployment_cases) / sizeof(deployment_cases[0]);

    wait_for_monitor();
    for (size_t index = 0; index < case_count; index++) {
        check_deployment(&deployment_cases[index]);
    }

    sddf_printf("PD_MEMORY_TEST|DONE\n");
}

void init(void)
{
    microkit_cothread_ref_t worker;
    stack_ptrs_arg_array_t stacks = {
        (uintptr_t)cothread_stacks[0],
        (uintptr_t)cothread_stacks[1],
    };

    serial_queue_init(&serial_tx_queue,
                      serial_config.tx.queue.vaddr,
                      serial_config.tx.data.size,
                      serial_config.tx.data.vaddr);
    serial_putchar_init(serial_config.tx.id, &serial_tx_queue);

    microkit_cothread_init(&cothread_control, COTHREAD_STACK_SIZE, stacks);
    worker = microkit_cothread_spawn(run, NULL);
    if (worker == LIBMICROKITCO_NULL_HANDLE) {
        fail("spawn", 0);
    }

    microkit_cothread_yield();
}

void notified(microkit_channel ch)
{
    microkit_cothread_recv_ntfn(ch);
}
