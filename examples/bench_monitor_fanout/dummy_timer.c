/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <microkit.h>
#include <sddf/timer/protocol.h>
#include <sddf/util/arch_timestamp_counter.h>
#include <sddf/timer/timer_common.h>

/* RAMFS requires a timer endpoint but does not schedule alarms here.
 * This stub acknowledges timeouts immediately; issuers use the real timer. */
void init(void)
{
}

void notified(microkit_channel ch)
{
    (void)ch;
}

microkit_msginfo protected(microkit_channel ch, microkit_msginfo msg)
{
    if (microkit_msginfo_get_label(msg) == SDDF_TIMER_GET_TIME) {
        uint64_t frequency = sddf_read_freq();
        uint64_t now = 0;

        if (frequency != 0) {
            now = ticks_to_ns(sddf_read_counter(), frequency);
        }

        microkit_mr_set(0, now);
        return microkit_msginfo_new(0, 1);
    }

    if (microkit_msginfo_get_label(msg) == SDDF_TIMER_SET_TIMEOUT) {
        microkit_notify(ch);
    }

    return microkit_msginfo_new(0, 0);
}
