/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <carrels-user.h>
#include <microkit.h>
#include <monitor/config/requester_config.h>
#include <pcmcall/error.h>

typedef struct {
    /* Number of Protocons requested by this deployment. */
    uint32_t num_req_pc;
    /* Explicit Protocon ID for a targeted deployment. */
    uint32_t target_pc;
    /* Peers to connect to the targeted Protocon. */
    uint32_t requested_peer_mask;
    /* PPC channel on which the requester submitted this deployment. */
    microkit_channel ppc_channel;
    /* Notification channel used to signal asynchronous completion. */
    microkit_channel requester_channel;
    /* Requester-specific payload buffer populated before the PPC. */
    uintptr_t payload_start;
    /* Maximum number of bytes available in the payload buffer. */
    size_t payload_capacity;
    /* Minimum heap capacity requested by the caller, in bytes. */
    uint64_t minimum_heap_size;
    /* Whether target_pc selects the destination rather than the planner. */
    bool targeted;
    /* Whether this requester currently owns an unfinished deployment. */
    bool pending;
    /* Whether completion must be delivered asynchronously. */
    bool notify_completion;
} monitor_deploy_request_t;

typedef struct {
    pc_deploy_result_t response;
    pc_monitor_error error;
    bool ready;
} monitor_deploy_result_t;

typedef struct {
    monitor_deploy_request_t request;
    monitor_deploy_result_t result;
} monitor_deploy_context_t;

extern monitor_deploy_context_t deploy_contexts[MONITOR_MAX_REQUESTERS];
extern monitor_requester_config_t monitor_requester_config;
extern uintptr_t __carrels_payload_start;
extern size_t __carrels_payload_capacity;

/* The optional final message register specifies minimum heap bytes; omitted means zero. */
seL4_MessageInfo_t monitor_call_deploy_first_half(microkit_channel ch,
                                                  seL4_Word num_req_pc,
                                                  uint64_t minimum_heap_size);

/* Start a targeted deployment using the image in the orchestrator/monitor payload region. */
seL4_MessageInfo_t monitor_call_deploy_to_protocon(microkit_channel ch,
                                                   seL4_Word pc_id,
                                                   seL4_Word peer_mask,
                                                   seL4_Word peers_all,
                                                   uint64_t minimum_heap_size);

/* Return the result shared by targeted and Monitor-selected deployments. */
seL4_MessageInfo_t monitor_call_deploy_result(microkit_channel ch);
