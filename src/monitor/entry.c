/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <stdarg.h>
#include <sddf/serial/queue.h>
#include <sddf/serial/config.h>
#include <sddf/util/printf.h>
#include <lions/fs/config.h>
#include <sddf/network/queue.h>
#include <sddf/network/config.h>
#include <sddf/network/util.h>
#include <sddf/network/vswitch.h>
#include <carrels-monitor.h>
#include <monitor/config/requester_config.h>
#include <monitor/topology.h>
#include <monitor/pd_memory.h>
#include <libmicrokitco.h>

__attribute__((__section__(".serial_client_config"))) serial_client_config_t serial_config;
__attribute__((__section__(".fs_client_config"))) fs_client_config_t fs_config;
__attribute__((__section__(".net_client_config"))) net_client_config_t net_config;
__attribute__((__section__(".net_vswitch_orchestrator_config")))
net_vswitch_orchestrator_config_t net_vswitch_orchestrator_config;

serial_queue_handle_t serial_rx_queue_handle;
serial_queue_handle_t serial_tx_queue_handle;

fs_queue_t *fs_command_queue;
fs_queue_t *fs_completion_queue;
char *fs_share;

net_queue_handle_t net_rx_queue;
net_queue_handle_t net_tx_queue;

_Static_assert(LIBMICROKITCO_MAX_COTHREADS == MONITOR_MAX_REQUESTERS + 1,
               "monitor and libmicrokitco cothread counts must match");

co_control_t co_controller_mem;

#define MKCO_STACK_SIZE (0x10000)
static char monitor_costacks[MONITOR_MAX_REQUESTERS][MKCO_STACK_SIZE];

static void blocking_wait(microkit_channel ch)
{
    microkit_cothread_wait_on_channel(ch);
}

ca_monitor_bootinfo_t ca_bootinfo;
pc_state_t protocon_states[PC_CHILD_PER_MONITOR_MAX_NUM];

__attribute__((section(".monitor_topology"))) monitor_topology_config_t monitor_topology;

__attribute__((section(".monitor_requesters")))
monitor_requester_config_t monitor_requester_config;

__attribute__((section(".monitor_pd_memory")))
monitor_pd_memory_config_t monitor_pd_memory;

/* Compatibility fallback for existing single-requester system descriptions. */
uintptr_t __carrels_payload_start;
size_t __carrels_payload_capacity;

seL4_Word pd_io_acl_rule = 0;

#ifdef CARRELS_MONITOR_NO_SERIAL
void _sddf_putchar(char character)
{
    microkit_dbg_putc(character);
}
#endif

static void monitor_init_network(void)
{
    /* Service-free systems do not provide network queues. */
    if (net_config.rx.free_queue.vaddr == NULL) {
        return;
    }

    assert(net_config_check_magic(&net_config));
    assert(net_config_check_magic(&net_vswitch_orchestrator_config));
    net_queue_init(&net_rx_queue,
                   net_config.rx.free_queue.vaddr,
                   net_config.rx.active_queue.vaddr,
                   net_config.rx.num_buffers);
    net_queue_init(&net_tx_queue,
                   net_config.tx.free_queue.vaddr,
                   net_config.tx.active_queue.vaddr,
                   net_config.tx.num_buffers);
    net_buffers_init(&net_tx_queue, 0);
}

void init(void)
{
#ifndef CARRELS_MONITOR_NO_SERIAL
    assert(serial_config_check_magic(&serial_config));
    if (serial_config.rx.queue.vaddr != NULL) {
        serial_queue_init(&serial_rx_queue_handle,
                          serial_config.rx.queue.vaddr,
                          serial_config.rx.data.size,
                          serial_config.rx.data.vaddr);
    }
    serial_queue_init(&serial_tx_queue_handle,
                      serial_config.tx.queue.vaddr,
                      serial_config.tx.data.size,
                      serial_config.tx.data.vaddr);
    serial_putchar_init(serial_config.tx.id, &serial_tx_queue_handle);
#endif

    assert(fs_config_check_magic(&fs_config));

    fs_set_blocking_wait(blocking_wait);

    fs_command_queue = fs_config.server.command_queue.vaddr;
    fs_completion_queue = fs_config.server.completion_queue.vaddr;
    fs_share = fs_config.server.share.vaddr;

    monitor_init_network();

    stack_ptrs_arg_array_t costacks;

    for (size_t i = 0; i < MONITOR_MAX_REQUESTERS; i++) {
        memset(monitor_costacks[i], 0, MKCO_STACK_SIZE);
        costacks[i] = (uintptr_t)monitor_costacks[i];
    }
    microkit_cothread_init(&co_controller_mem, MKCO_STACK_SIZE, costacks);

    ca_monitor_init_system(&ca_bootinfo);
}

seL4_MessageInfo_t protected(microkit_channel ch, microkit_msginfo msginfo)
{
    return monitor_main_handle_pccall(ch, msginfo);
}

void notified(microkit_channel ch)
{
    fs_process_completions(NULL);
    microkit_cothread_recv_ntfn(ch);
}

seL4_Bool fault(microkit_child child, microkit_msginfo msginfo, microkit_msginfo *reply_msginfo)
{
    return monitor_main_handle_fault(child, msginfo, reply_msginfo);
}
