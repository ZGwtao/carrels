/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <microkit.h>

#define ISSUER_COMPLETION_CHANNEL 32

void init(void)
{
}

void notified(microkit_channel ch)
{
    (void)ch;
    /* Monitor notifications are coalesced; the issuer polls pending results. */
    microkit_notify(ISSUER_COMPLETION_CHANNEL);
}
