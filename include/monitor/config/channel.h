/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <microkit.h>

#ifndef MONITOR_MAX_REQUESTERS
#define MONITOR_MAX_REQUESTERS 4
#endif

#ifndef PC_CHILD_PER_MONITOR_MAX_NUM
#define PC_CHILD_PER_MONITOR_MAX_NUM 16
#endif

/* Requester i uses the corresponding base channel minus i. */
#define REQUESTER_NOTIFY_CHANNEL_BASE 15
#define REQUESTER_PPC_CHANNEL_BASE 23
#define PROTOCON_CHANNEL_BASE 24

#define REQUESTER_NOTIFY_CHANNEL_FIRST (REQUESTER_NOTIFY_CHANNEL_BASE - MONITOR_MAX_REQUESTERS + 1)
#define REQUESTER_PPC_CHANNEL_FIRST    (REQUESTER_PPC_CHANNEL_BASE - MONITOR_MAX_REQUESTERS + 1)

_Static_assert(MONITOR_MAX_REQUESTERS <= REQUESTER_NOTIFY_CHANNEL_BASE + 1,
               "requester notification channels exceed the Microkit channel range");
_Static_assert(REQUESTER_NOTIFY_CHANNEL_BASE < REQUESTER_PPC_CHANNEL_FIRST,
               "requester notification and PPC channels overlap");
_Static_assert(REQUESTER_PPC_CHANNEL_BASE < PROTOCON_CHANNEL_BASE,
               "requester PPC and Protocon channels overlap");
_Static_assert(PROTOCON_CHANNEL_BASE + PC_CHILD_PER_MONITOR_MAX_NUM <= MICROKIT_MAX_CHANNELS,
               "Protocon channels exceed the Microkit channel range");
