/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <microkit.h>
#include <sddf/serial/config.h>
#include <sddf/serial/queue.h>

__attribute__((section(".serial_driver_config"))) serial_driver_config_t config;

static serial_queue_handle_t tx;

void init(void)
{
    serial_queue_init(&tx, config.tx.queue.vaddr, config.tx.data.size, config.tx.data.vaddr);
}

/* Consume RAMFS output without accessing UART hardware on this core. */
void notified(microkit_channel ch)
{
    uint32_t available;

    (void)ch;
    available = serial_queue_length_consumer(&tx);
    serial_update_shared_head(&tx, tx.queue->head + available);
    microkit_notify(config.tx.id);
}
