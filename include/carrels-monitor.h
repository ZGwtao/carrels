/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <string.h>

#include <libtrustedlo.h>
#include <tsldr_vm_layout.h>
#include <monitor_vm_layout.h>

#include <carrels-services.h>
#include <service/cache.h>
#include <carrels-user.h>

#include <ioutils/pico_vfs.h>

#include <monitor/fault.h>
#include <monitor/config/channel.h>
#include <monitor/init/boot.h>
#include <monitor/mcall.h>
#include <monitor/minit.h>
#include <monitor/payload.h>
#include <monitor/profile.h>
#include <monitor/delegation.h>

#define PROGNAME "[@monitor] "

// maximum 8 os services instances per OS service type
#define PC_SVC_PER_PD_MAX_NUM (8)
// maximum 8 os service types
#define PC_SVC_TYPE_MAX_NUM (8)

typedef int protocon_svc_type_t;
enum {
    SERVICE_DUMMY = -1,
    SERVICE_FILE_SYSTEM = 0,
    SERVICE_DEVICE_SERIAL,
    SERVICE_DEVICE_ETHERNET,
    SERVICE_DEVICE_TIMER,
    SERVICE_DEVICE_I2C,
    SERVICE_RESERVED,
};
_Static_assert(sizeof(protocon_svc_type_t) == sizeof(int), "protocon_svc_type_t must be int");

typedef uint8_t protocon_lifecycle_state_t;
enum {
    PROTOCON_ACTIVE = 1,
    PROTOCON_PASSIVE,
    PROTOCON_SUSPENDED,
    PROTOCON_RESERVED,
    PROTOCON_RECLAIMABLE,
};
_Static_assert(sizeof(protocon_lifecycle_state_t) == sizeof(uint8_t),
               "protocon_lifecycle_state_t must be uint8_t");

typedef struct {
    uint32_t pc_id;
    uintptr_t pc_base;
    Elf64_Addr pc_entry;
    const protocon_svc_req_t *req;
    const svc_service_t *service_sources[16];
    uintptr_t base_serialised_service;
    bool requires_reclaim;
} deploy_plan_t;

static inline void deploy_plan_memzero_services(deploy_plan_t *p)
{
    memset(p->service_sources, 0, sizeof(svc_service_t *));
}

static inline void deploy_plan_reset(deploy_plan_t *p)
{
    p->pc_id = PC_CHILD_PER_MONITOR_MAX_NUM;
    p->pc_base = 0x0;
    p->pc_entry = 0x0;
    p->req = NULL;
    deploy_plan_memzero_services(p);
    p->base_serialised_service = 0x0;
    p->requires_reclaim = false;
}

extern dlg_header_t dlg;

typedef struct {
    uint64_t num_pc;

} ca_monitor_bootinfo_t;

extern ca_monitor_bootinfo_t ca_bootinfo;

typedef struct pc_state {
    uint32_t pc_id;
    uint8_t core_id;
    microkit_channel requester_channel;
    struct {
        trustedlo_ctxt_t context;
    } resource_alloc_state;
    protocon_lifecycle_state_t life_cycle_state;
    struct {
        uint32_t avail_service_per_type[SVC_TYPE_MAX_NUM];
        const svc_service_t *avail_service_refs[SVC_TYPE_MAX_NUM][SVC_PER_TYPE_MAX_NUM];
    } resource_quota;
    mktsymb_header_t sym_header;

    /* Record the size to avoid memzero-ing redundant payload region */
    size_t loaded_image_size;

    /* Exit reason for the most recently started payload lifecycle. */
    pc_exit_reason_t last_exit_reason;

} pc_state_t;

extern pc_state_t protocon_states[PC_CHILD_PER_MONITOR_MAX_NUM];

static inline trustedlo_ctxt_t *protocon_state_retrieve_context(uint32_t pc_id)
{
    if (pc_id >= PC_CHILD_PER_MONITOR_MAX_NUM) {
        TSLDR_DBG_PRINT(PROGNAME "Invalid cid given for retrieving context from protocon_states\n");
        return NULL;
    }
    return &(protocon_states[pc_id].resource_alloc_state.context);
}

static inline void protocon_state_set_lifecycle_state(uint32_t pc_id,
                                                      protocon_lifecycle_state_t state)
{
    protocon_states[pc_id].life_cycle_state = state;
}

static inline protocon_lifecycle_state_t protocon_state_get_lifecycle_state(uint32_t pc_id)
{
    return protocon_states[pc_id].life_cycle_state;
}

static inline bool protocon_state_check_lifecycle_state(uint32_t pc_id,
                                                        protocon_lifecycle_state_t state)
{
    return protocon_state_get_lifecycle_state(pc_id) == state;
}

static inline void protocon_state_set_exit_reason(uint32_t pc_id, pc_exit_reason_t reason)
{
    protocon_states[pc_id].last_exit_reason = reason;
}

static inline pc_exit_reason_t protocon_state_get_exit_reason(uint32_t pc_id)
{
    return protocon_states[pc_id].last_exit_reason;
}

static inline void protocon_state_memzero_services(uint32_t pc_id)
{
    pc_state_t *state = &protocon_states[pc_id];

    for (uint32_t i = 0; i < SVC_TYPE_MAX_NUM; ++i) {
        memset(state->resource_quota.avail_service_refs[i],
               0,
               (SVC_PER_TYPE_MAX_NUM) * sizeof(svc_service_t *));
        state->resource_quota.avail_service_per_type[i] = 0;
    }
}

static inline void protocon_state_memzero_context(uint32_t pc_id)
{
    pc_state_t *state = &protocon_states[pc_id];
    memset(&state->resource_alloc_state.context, 0, sizeof(trustedlo_ctxt_t));
}

static inline void protocon_state_memzero_symb_header(uint32_t pc_id)
{
    pc_state_t *state = &protocon_states[pc_id];
    memset(&state->sym_header, 0, sizeof(mktsymb_header_t));
}

#define SET_PROTOCON_AS_INSTANTIATED(C)                                                            \
    do {                                                                                           \
        protocon_state_set_lifecycle_state(C, PROTOCON_ACTIVE);                                    \
    } while (0);

#define SET_PROTOCON_AS_SUSPENDED(C)                                                               \
    do {                                                                                           \
        protocon_state_set_lifecycle_state(C, PROTOCON_SUSPENDED);                                 \
    } while (0);

#define SET_PROTOCON_AS_AVAILABLE(C)                                                               \
    do {                                                                                           \
        protocon_state_set_lifecycle_state(C, PROTOCON_PASSIVE);                                   \
    } while (0);

#define SET_PROTOCON_AS_RECLAIMABLE(C)                                                             \
    do {                                                                                           \
        protocon_state_set_lifecycle_state(C, PROTOCON_RECLAIMABLE);                               \
    } while (0);

#define INVALID_PC_ID (0xffc)

static inline void protocon_state_set_requester_channel(uint32_t pc_id, microkit_channel channel)
{
    if (pc_id < ca_bootinfo.num_pc && channel < MICROKIT_MAX_CHANNELS) {
        protocon_states[pc_id].requester_channel = channel;
    }
}

static inline void monitor_main_notify_protocon_requester(microkit_channel pc_id)
{
    microkit_channel channel = REQUESTER_NOTIFY_CHANNEL_BASE;

    if (pc_id < ca_bootinfo.num_pc &&
        protocon_states[pc_id].requester_channel < MICROKIT_MAX_CHANNELS) {
        channel = protocon_states[pc_id].requester_channel;
    }

    microkit_notify(channel);
}

static inline microkit_channel monitor_get_pcid_from_ch(microkit_channel ch)
{
    if (ch < PROTOCON_CHANNEL_BASE ||
        ch >= (PROTOCON_CHANNEL_BASE + PC_CHILD_PER_MONITOR_MAX_NUM)) {
        return (INVALID_PC_ID);
    }
    return ch - PROTOCON_CHANNEL_BASE;
}

seL4_Error service_manifest_header_parse(payload_info_t *info,
                                         uintptr_t base,
                                         size_t capacity);

void service_manifest_parse(payload_info_t *payload, protocon_svc_req_t *req);

void service_registry_create(const svc_t *svcdb_list, pc_state_t *protocon_states, uint64_t pc_num);

void service_planner_select_protocon(const protocon_svc_req_t *req,
                                     deploy_plan_t *plan,
                                     const pc_state_t *protocon_states);
void service_planner_select_protocon_on_core(const protocon_svc_req_t *req,
                                             deploy_plan_t *plan,
                                             const pc_state_t *protocon_states,
                                             uint8_t preferred_core);

void service_planner_select_protocon_by_id(const protocon_svc_req_t *req,
                                           deploy_plan_t *plan,
                                           const pc_state_t *protocon_states,
                                           uint32_t pc_id);

bool service_installer_apply(const deploy_plan_t *plan);
