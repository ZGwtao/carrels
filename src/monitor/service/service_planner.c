/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <assert.h>
#include <carrels-monitor.h>
#include <monitor_vm_layout.h>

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
    for (int pc_id = 0; pc_id < PC_CHILD_PER_MONITOR_MAX_NUM; ++pc_id) {
        if (!protocon_state_check_lifecycle_state(pc_id, PROTOCON_PASSIVE)) {
            continue;
        }

        if (preferred_core >= 0 &&
            protocon_states[pc_id].core_id != (uint8_t)preferred_core) {
            continue;
        }

        if (!service_planner_can_satisfy_request(
                req,
                protocon_states[pc_id].resource_quota.avail_service_per_type)) {
            continue;
        }

        plan->pc_id = pc_id;
        return true;
    }

    return false;
}

void service_planner_select_protocon_on_core(const protocon_svc_req_t *req,
                                             deploy_plan_t *plan,
                                             const pc_state_t *protocon_states,
                                             uint8_t preferred_core)
{
    deploy_plan_reset(plan);

    int core = preferred_core == UINT8_MAX ? -1 : (int)preferred_core;

    /* Prefer a requester-local Protocon, but retain the existing global-pool
     * behaviour when that core has no suitable capacity. */
    bool selected = service_planner_select_matching_protocon(req,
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
    deploy_plan_reset(plan);

    if (pc_id >= PC_CHILD_PER_MONITOR_MAX_NUM ||
        !protocon_state_check_lifecycle_state(pc_id, PROTOCON_PASSIVE) ||
        !service_planner_can_satisfy_request(
            req, protocon_states[pc_id].resource_quota.avail_service_per_type)) {
        return;
    }

    plan->pc_id = pc_id;
    plan->req = req;
    plan->base_serialised_service =
        monitor_vm_region_base(&monitor_vm_layout.txlo_xrt_req, plan->pc_id);
    service_planner_deploy_plan_init(plan, &protocon_states[plan->pc_id]);
}
