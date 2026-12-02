/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <stdint.h>

#include <monitor/config/channel.h>

#define REQUESTER_CONFIG_MAGIC UINT32_C(0x43505251)

typedef struct {
    uint64_t payload_start;
    uint64_t payload_capacity;
} monitor_requester_payload_t;

typedef struct {
    uint32_t magic;
    uint32_t count;
    monitor_requester_payload_t requesters[MONITOR_MAX_REQUESTERS];
} monitor_requester_config_t;
