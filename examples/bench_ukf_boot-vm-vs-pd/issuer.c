/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <microkit.h>
#include <libmicrokitco.h>

#include <lions/fs/config.h>
#include <lions/fs/helpers.h>
#include <lions/fs/protocol.h>
#include <sddf/serial/config.h>
#include <sddf/serial/queue.h>
#include <sddf/util/printf.h>

#include <carrels-user.h>
#include <ioutils/pico_vfs.h>
#include <pcmcall/error.h>

#define MONITOR_CHANNEL 1
#define MONITOR_NOTIFICATION 30
#define PAYLOAD_VADDR 0x0b000000
#define COTHREAD_STACK_SIZE 0x10000
#define BENCH_PROTOCON_ID 0

#ifndef BOOT_COUNT
#define BOOT_COUNT 100
#endif

__attribute__((section(".serial_client_config"))) serial_client_config_t serial_config;
__attribute__((section(".fs_client_config"))) fs_client_config_t fs_config;

fs_queue_t *fs_command_queue;
fs_queue_t *fs_completion_queue;
char *fs_share;

static serial_queue_handle_t serial_tx_queue;
static co_control_t cothread_control;
static char cothread_stacks[2][COTHREAD_STACK_SIZE];
static uint64_t boot_samples[BOOT_COUNT];
static uint64_t sorted_samples[BOOT_COUNT];

static void wait_for_monitor(void)
{
    microkit_cothread_wait_on_channel(MONITOR_NOTIFICATION);
}

static void initialise_ramfs(void)
{
    fs_cmpl_t completion;
    int error = fs_command_blocking(&completion, (fs_cmd_t){.type = FS_CMD_INITIALISE});

    if (error || completion.status != FS_STATUS_SUCCESS) {
        sddf_printf("UKF_BOOT_PD|ERROR|ramfs-initialise\n");
        microkit_internal_crash(error ? error : -1);
    }
}

static void load_payload(void)
{
    int error;

    pico_vfs_readfile2buf((void *)PAYLOAD_VADDR, "unikraft.img", &error);
    if (error != seL4_NoError) {
        sddf_printf("UKF_BOOT_PD|ERROR|read-payload\n");
        microkit_internal_crash(error);
    }
}

static microkit_msginfo request_deployment(void)
{
    microkit_msginfo info;

    microkit_mr_set(0, PC_MONITOR_CALL_DEPLOY_TO_PROTOCON);
    microkit_mr_set(1, BENCH_PROTOCON_ID);
    microkit_mr_set(2, 0);
    microkit_mr_set(3, 0);

    info = microkit_ppcall(MONITOR_CHANNEL, microkit_msginfo_new(0, 4));

    return info;
}

static bool deployment_succeeded(seL4_Word error, uint32_t count, uint32_t mask)
{
    return error == MON_NO_ERROR && count == 1 && mask == 1;
}

static void wait_for_deployment(microkit_msginfo info)
{
    seL4_Word error;
    uint32_t deployed_count;
    uint32_t protocon_mask;

    error = microkit_msginfo_get_label(info);

    while (error == MON_DEPLOY_IN_PROGRESS) {
        wait_for_monitor();

        microkit_mr_set(0, PC_MONITOR_CALL_DEPLOY_RESULT);
        info = microkit_ppcall(MONITOR_CHANNEL, microkit_msginfo_new(0, 1));
        error = microkit_msginfo_get_label(info);
    }

    deployed_count = (uint32_t)microkit_mr_get(PC_DEPLOY_RESULT_DEPLOYED_COUNT);
    protocon_mask = (uint32_t)microkit_mr_get(PC_DEPLOY_RESULT_PROTOCON_MASK);

    if (!deployment_succeeded(error, deployed_count, protocon_mask)) {
        sddf_printf("UKF_BOOT_PD|ERROR|deploy-result|error=%lu\n", error);
        microkit_internal_crash(-1);
    }
}

static bool protocon_is_running(void)
{
    microkit_mr_set(0, PC_MONITOR_CALL_QUERY_PROTOCONS);
    microkit_msginfo info =
        microkit_ppcall(MONITOR_CHANNEL, microkit_msginfo_new(0, 1));

    if (microkit_msginfo_get_label(info) != MON_NO_ERROR) {
        sddf_printf("UKF_BOOT_PD|ERROR|query\n");
        microkit_internal_crash(-1);
    }

    return (microkit_mr_get(0) & 1U) != 0;
}

static void wait_for_reclamation(void)
{
    microkit_msginfo info;
    seL4_Word error;
    seL4_Word reclaimed;

    while (protocon_is_running()) {
        wait_for_monitor();
    }

    microkit_mr_set(0, PC_MONITOR_CALL_RECLAIM_PROTOCONS);
    microkit_mr_set(1, 1U << BENCH_PROTOCON_ID);
    info = microkit_ppcall(MONITOR_CHANNEL, microkit_msginfo_new(0, 2));
    error = microkit_msginfo_get_label(info);
    reclaimed = microkit_mr_get(0);

    if (error != MON_NO_ERROR || reclaimed != 1U) {
        sddf_printf("UKF_BOOT_PD|ERROR|reclaim\n");
        microkit_internal_crash(-1);
    }
}

static uint64_t read_boot_latency(void)
{
    microkit_mr_set(0, PC_MONITOR_CALL_PROFILE);
    microkit_mr_set(1, BENCH_PROTOCON_ID);
    microkit_mr_set(2, PC_PROFILE_REPORT);

    microkit_msginfo info = microkit_ppcall(MONITOR_CHANNEL, microkit_msginfo_new(0, 3));
    if (microkit_msginfo_get_label(info) != MON_NO_ERROR ||
        microkit_mr_get(2) != PC_PROFILE_STATE_COMPLETE) {
        sddf_printf("UKF_BOOT_PD|ERROR|profile\n");
        microkit_internal_crash(-1);
    }

    return microkit_mr_get(0);
}

static uint64_t integer_square_root(uint64_t value)
{
    uint64_t result = 0;
    uint64_t bit = UINT64_C(1) << 62;

    while (bit > value) {
        bit >>= 2;
    }

    while (bit != 0) {
        if (value >= result + bit) {
            value -= result + bit;
            result = (result >> 1) + bit;
        } else {
            result >>= 1;
        }

        bit >>= 2;
    }

    return result;
}

static void sort_samples(void)
{
    for (size_t i = 1; i < BOOT_COUNT; i++) {
        uint64_t sample = sorted_samples[i];
        size_t j = i;

        while (j > 0 && sorted_samples[j - 1] > sample) {
            sorted_samples[j] = sorted_samples[j - 1];
            j--;
        }

        sorted_samples[j] = sample;
    }
}

static void report_statistics(void)
{
    uint64_t sum = 0;

    for (size_t i = 0; i < BOOT_COUNT; i++) {
        sorted_samples[i] = boot_samples[i];
        sum += boot_samples[i];
    }
    sort_samples();

    uint64_t mean = sum / BOOT_COUNT;
    uint64_t median = (BOOT_COUNT & 1) != 0 ?
                          sorted_samples[BOOT_COUNT / 2] :
                          (sorted_samples[BOOT_COUNT / 2 - 1] +
                           sorted_samples[BOOT_COUNT / 2]) /
                              2;
    size_t p99_index = (99 * BOOT_COUNT + 99) / 100 - 1;
    uint64_t squared_error_sum = 0;

    for (size_t i = 0; i < BOOT_COUNT; i++) {
        uint64_t error = boot_samples[i] > mean ?
                             boot_samples[i] - mean :
                             mean - boot_samples[i];
        squared_error_sum += error * error;
    }

    uint64_t stddev = integer_square_root(squared_error_sum / BOOT_COUNT);
    sddf_printf("UKF_BOOT_PD|STATS|samples=%u|mean=%lu|median=%lu|p99=%lu|stddev=%lu\n",
                BOOT_COUNT,
                mean,
                median,
                sorted_samples[p99_index],
                stddev);
}

static void benchmark_run(void)
{
    microkit_msginfo info;

    initialise_ramfs();
    load_payload();

    for (size_t i = 0; i < BOOT_COUNT; i++) {
        info = request_deployment();
        wait_for_deployment(info);
        wait_for_reclamation();

        boot_samples[i] = read_boot_latency();
        sddf_printf("UKF_BOOT_PD|sample=%zu|cycles=%lu\n", i + 1, boot_samples[i]);
    }

    report_statistics();
    sddf_printf("UKF_BOOT_PD|PASS\n");

    for (;;) {
        microkit_cothread_yield();
    }
}

static void blocking_wait(microkit_channel channel)
{
    microkit_cothread_wait_on_channel(channel);
}

void init(void)
{
    assert(serial_config_check_magic(&serial_config));
    assert(fs_config_check_magic(&fs_config));

    serial_queue_init(&serial_tx_queue,
                      serial_config.tx.queue.vaddr,
                      serial_config.tx.data.size,
                      serial_config.tx.data.vaddr);
    serial_putchar_init(serial_config.tx.id, &serial_tx_queue);

    fs_set_blocking_wait(blocking_wait);

    fs_command_queue = fs_config.server.command_queue.vaddr;
    fs_completion_queue = fs_config.server.completion_queue.vaddr;
    fs_share = fs_config.server.share.vaddr;

    stack_ptrs_arg_array_t stacks = {
        (uintptr_t)cothread_stacks[0],
        (uintptr_t)cothread_stacks[1],
    };

    microkit_cothread_init(&cothread_control, COTHREAD_STACK_SIZE, stacks);
    if (microkit_cothread_spawn(benchmark_run, NULL) == LIBMICROKITCO_NULL_HANDLE) {
        microkit_internal_crash(-1);
    }

    microkit_cothread_yield();
}

void notified(microkit_channel channel)
{
    fs_process_completions(NULL);
    microkit_cothread_recv_ntfn(channel);
}
