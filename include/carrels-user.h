/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <stdint.h>

#define PC_MONITOR_CALL_DEPLOY (1)
#define PC_MONITOR_CALL_SUSPEND (3)
#define PC_MONITOR_CALL_RESUME (4)
#define PC_MONITOR_CALL_LIST_PROTOCONS (5)
#define PC_MONITOR_CALL_TERMINATE_EXT (6)
#define PC_MONITOR_CALL_QUERY_PROTOCONS (10)
#define PC_MONITOR_CALL_FLIP_ACL_RULE (17)
#define PC_MONITOR_CALL_SET_VSWITCH_ACL (18)
#define PC_MONITOR_CALL_BACKUP_CONTEXT (20)
#define PC_MONITOR_CALL_TERMINATE (21)
#define PC_MONITOR_CALL_DEPLOY_TO_PROTOCON (22)
#define PC_MONITOR_CALL_DEPLOY_RESULT (23)
#define PC_MONITOR_CALL_PROFILE (24)
#define PC_MONITOR_CALL_QUERY_EXIT_REASON (25)
#define PC_MONITOR_CALL_PROFILE_REPORT (26)
#define PC_MONITOR_CALL_QUERY_STATUS (27)
#define PC_MONITOR_CALL_RECLAIM_PROTOCONS (28)
#define PC_MONITOR_CALL_CLEAR_SERVICE_CACHE (29)

typedef enum {
    PC_MONITOR_STATUS_BOOTING,
    PC_MONITOR_STATUS_READY,
} pc_monitor_status_t;

/* Describes why a Protocon's most recent active lifecycle ended. NONE is set
 * before a new payload starts and remains set until that lifecycle exits. */
typedef enum {
    PC_EXIT_NONE,
    PC_EXIT_TERMINATED,
    PC_EXIT_FAULTED,
    PC_EXIT_INVALID_CALL,
    PC_EXIT_STOPPED,
} pc_exit_reason_t;

/* PC_MONITOR_CALL_DEPLOY_RESULT message-register layout. The same result
 * describes targeted and Monitor-selected deployments; peer masks are zero
 * when no peer policy was requested. */
enum {
    PC_DEPLOY_RESULT_REQUESTED_COUNT,
    PC_DEPLOY_RESULT_DEPLOYED_COUNT,
    PC_DEPLOY_RESULT_PROTOCON_MASK,
    PC_DEPLOY_RESULT_CONNECTED_PEER_MASK,
    PC_DEPLOY_RESULT_REJECTED_PEER_MASK,
    PC_DEPLOY_RESULT_UNAVAILABLE_PEER_MASK,
    PC_DEPLOY_RESULT_MR_COUNT,
};

typedef struct {
    uint32_t requested_count;
    uint32_t deployed_count;
    uint32_t protocon_mask;
    uint32_t connected_peer_mask;
    uint32_t rejected_peer_mask;
    uint32_t unavailable_peer_mask;
} pc_deploy_result_t;

enum {
    PC_PROFILE_DEPLOY_PARSE_PLAN,
    PC_PROFILE_DEPLOY_PAYLOAD_COPY,
    PC_PROFILE_DEPLOY_SERVICE_INSTALL,
    PC_PROFILE_DEPLOY_START,
    PC_PROFILE_RECLAIM_ACL,
    PC_PROFILE_RECLAIM_PD_STOP,
    PC_PROFILE_RECLAIM_LOADER_RESET,
    PC_PROFILE_RECLAIM_PAYLOAD_CLEAR,
    PC_PROFILE_RUNNING_TO_TERMINATE,
    PC_PROFILE_DEPLOY_TOTAL,
    PC_PROFILE_RECLAIM_TOTAL,
    PC_PROFILE_LIFECYCLE_TOTAL,
    PC_PROFILE_REPORT,
    PC_PROFILE_COUNT,
};

typedef enum {
    PC_PROFILE_STATE_IDLE,
    PC_PROFILE_STATE_DEPLOYING,
    PC_PROFILE_STATE_RUNNING,
    PC_PROFILE_STATE_RECLAIMING,
    PC_PROFILE_STATE_COMPLETE,
    PC_PROFILE_STATE_FAILED,
} pc_profile_state_t;
