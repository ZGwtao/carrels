/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <assert.h>
#include <carrels-monitor.h>
#include <monitor_vm_layout.h>
#include <monitor/pd_memory.h>

static bool service_planner_memory_fits(const protocon_svc_req_t *req,
                                        const pc_state_t *state)
{
    const mktsymb_header_t *symbols = &state->sym_header;
    const uint8_t *cursor = symbols->symbols;
    monitor_pd_memory_entry_t memory = monitor_pd_memory_for(state->pc_id);
    uint64_t metadata_size;

    for (uint32_t index = 0; index < symbols->symbol_cnt; index++) {
        mktsymb_symbol_t symbol;
        cursor = mktsymb_read_symbol(cursor, &symbol);
    }

    metadata_size = sizeof(protocon_image_header_t) +
                    (uint64_t)(cursor - symbols->base);
    return req->load_span_size <= memory.program_size &&
           req->minimum_heap_size <= memory.heap_size &&
           metadata_size <= memory.image_size &&
           req->elf_size <= memory.image_size - metadata_size;
}

static bool service_planner_capacity_precedes(monitor_pd_memory_entry_t candidate,
                                              monitor_pd_memory_entry_t current)
{
    if (candidate.image_size != current.image_size) {
        return candidate.image_size < current.image_size;
    }

    if (candidate.program_size != current.program_size) {
        return candidate.program_size < current.program_size;
    }

    return candidate.heap_size < current.heap_size;
}

static inline bool service_planner_can_satisfy_request(const protocon_svc_req_t *req,
                                                       const uint32_t avail_service_per_type[])
{
    // if any requested service is more than whats offered
    // return false...

    for (int type = 0; type < SVC_TYPE_MAX_NUM; ++type) {
        if (req->service_count_per_type[type] > avail_service_per_type[type]) {
            return false;
        }
    }

    return true;
}

static inline void service_planner_deploy_plan_init(deploy_plan_t *plan, const pc_state_t *state)
{
    assert(plan->req);
    const protocon_svc_req_t *req = plan->req;
    uint32_t cursor_service_num[SVC_TYPE_MAX_NUM];

    for (uint32_t i = 0; i < SVC_TYPE_MAX_NUM; ++i) {
        cursor_service_num[i] = state->resource_quota.avail_service_per_type[i];
    }

    for (uint32_t i = 0; i < req->service_count; ++i) {
        const protocon_svc_type_t type = req->service_entries[i]->type;

        const uint32_t curr_service_index = --cursor_service_num[type];

        plan->service_sources[i] =
            state->resource_quota.avail_service_refs[type][curr_service_index];

        assert(plan->service_sources[i] != NULL);
    }
}

static bool service_planner_select_matching_protocon(const protocon_svc_req_t *req,
                                                      deploy_plan_t *plan,
                                                      const pc_state_t *protocon_states,
                                                      int preferred_core)
{
    int best_pc_id = -1;
    monitor_pd_memory_entry_t best_memory = {0};

    for (int pc_id = 0; pc_id < PC_CHILD_PER_MONITOR_MAX_NUM; ++pc_id) {
        protocon_lifecycle_state_t lifecycle = protocon_states[pc_id].life_cycle_state;
        monitor_pd_memory_entry_t memory;
        bool services_available;

        if (lifecycle != PROTOCON_PASSIVE && lifecycle != PROTOCON_RECLAIMABLE) {
            continue;
        }

        if (preferred_core >= 0 &&
            protocon_states[pc_id].core_id != (uint8_t)preferred_core) {
            continue;
        }

        services_available = service_planner_can_satisfy_request(
            req, protocon_states[pc_id].resource_quota.avail_service_per_type);
        if (!services_available) {
            continue;
        }

        if (!service_planner_memory_fits(req, &protocon_states[pc_id])) {
            continue;
        }

        memory = monitor_pd_memory_for(pc_id);
        if (best_pc_id >= 0 &&
            !service_planner_capacity_precedes(memory, best_memory)) {
            continue;
        }

        best_pc_id = pc_id;
        best_memory = memory;
    }

    if (best_pc_id < 0) {
        return false;
    }

    plan->pc_id = best_pc_id;
    plan->requires_reclaim = protocon_states[best_pc_id].life_cycle_state ==
                             PROTOCON_RECLAIMABLE;
    return true;
}

static bool service_planner_can_select_by_id(const protocon_svc_req_t *req,
                                             const pc_state_t *protocon_states,
                                             uint32_t pc_id)
{
    protocon_lifecycle_state_t lifecycle;

    if (pc_id >= PC_CHILD_PER_MONITOR_MAX_NUM) {
        return false;
    }

    lifecycle = protocon_states[pc_id].life_cycle_state;

    if (lifecycle != PROTOCON_PASSIVE && lifecycle != PROTOCON_RECLAIMABLE) {
        return false;
    }

    return service_planner_can_satisfy_request(
               req,
               protocon_states[pc_id].resource_quota.avail_service_per_type) &&
           service_planner_memory_fits(req, &protocon_states[pc_id]);
}

void service_planner_select_protocon_on_core(const protocon_svc_req_t *req,
                                             deploy_plan_t *plan,
                                             const pc_state_t *protocon_states,
                                             uint8_t preferred_core)
{
    bool selected;
    int core;

    deploy_plan_reset(plan);

    core = preferred_core == UINT8_MAX ? -1 : (int)preferred_core;

    /* Prefer a requester-local Protocon to avoid unnecessary passive-server
     * migration between the requester and its newly started payload. Fall
     * back to the global pool when the local core has no suitable capacity. */
    selected = service_planner_select_matching_protocon(req,
                                                        plan,
                                                        protocon_states,
                                                        core);
    if (!selected && core >= 0) {
        selected = service_planner_select_matching_protocon(req,
                                                            plan,
                                                            protocon_states,
                                                            -1);
    }

    if (!selected) {
        TSLDR_DBG_PRINT(PROGNAME "No PC has sufficient services for the payload\n");
        return;
    }

    plan->req = req;
    plan->base_serialised_service =
        monitor_vm_region_base(&monitor_vm_layout.txlo_xrt_req, plan->pc_id);

    service_planner_deploy_plan_init(plan, &protocon_states[plan->pc_id]);
}

void service_planner_select_protocon(const protocon_svc_req_t *req,
                                     deploy_plan_t *plan,
                                     const pc_state_t *protocon_states)
{
    service_planner_select_protocon_on_core(req, plan, protocon_states, UINT8_MAX);
}

void service_planner_select_protocon_by_id(const protocon_svc_req_t *req,
                                           deploy_plan_t *plan,
                                           const pc_state_t *protocon_states,
                                           uint32_t pc_id)
{
    protocon_lifecycle_state_t lifecycle;

    deploy_plan_reset(plan);

    if (!service_planner_can_select_by_id(req, protocon_states, pc_id)) {
        return;
    }

    lifecycle = protocon_states[pc_id].life_cycle_state;
    plan->pc_id = pc_id;
    plan->requires_reclaim = lifecycle == PROTOCON_RECLAIMABLE;
    plan->req = req;
    plan->base_serialised_service =
        monitor_vm_region_base(&monitor_vm_layout.txlo_xrt_req, plan->pc_id);
    service_planner_deploy_plan_init(plan, &protocon_states[plan->pc_id]);
}
