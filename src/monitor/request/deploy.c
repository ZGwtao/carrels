/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <assert.h>
#include <carrels-monitor.h>
#include <libmicrokitco.h>
#include <monitor/pd_memory.h>

monitor_deploy_context_t deploy_contexts[MONITOR_MAX_REQUESTERS];
static microkit_cothread_ref_t deploy_workers[MONITOR_MAX_REQUESTERS];

static pc_monitor_error protocon_deploy_to_protocon(payload_info_t *info,
                                                    uint32_t pc_id,
                                                    uint64_t minimum_heap_size);
static pc_monitor_error protocon_deploy_execute(payload_info_t *info, deploy_plan_t *plan);
static inline pc_monitor_error protocon_deploy_plan_check(deploy_plan_t *plan);

static void monitor_deploy_result_begin(monitor_deploy_context_t *context, uint32_t requested_count)
{
    context->result = (monitor_deploy_result_t){
        .response.requested_count = requested_count,
        .error = MON_DEPLOY_IN_PROGRESS,
        .ready = false,
    };
}

static void monitor_deploy_result_record(monitor_deploy_context_t *context, uint32_t pc_id)
{
    context->result.response.deployed_count++;
    context->result.response.protocon_mask |= (uint32_t)1U << pc_id;
}

static void monitor_deploy_result_complete(monitor_deploy_context_t *context,
                                           pc_monitor_error error)
{
    context->result.error = error;
    context->result.ready = true;
}

static void release_batch_reservations(deploy_plan_t plans[], uint32_t count)
{
    for (uint32_t i = 0; i < count; i++) {
        if (plans[i].requires_reclaim) {
            SET_PROTOCON_AS_RECLAIMABLE(plans[i].pc_id)
        } else {
            SET_PROTOCON_AS_AVAILABLE(plans[i].pc_id)
        }
    }
}

static pc_monitor_error plan_batch_deployment(const protocon_svc_req_t *request,
                                              deploy_plan_t plans[],
                                              uint32_t count,
                                              uint8_t preferred_core)
{
    for (uint32_t i = 0; i < count; i++) {
        service_planner_select_protocon_on_core(request,
                                                &plans[i],
                                                protocon_states,
                                                preferred_core);
        pc_monitor_error error = protocon_deploy_plan_check(&plans[i]);
        if (error != MON_NO_ERROR) {
            release_batch_reservations(plans, i);
            return error;
        }

        /* Reserve every target before starting any payload. This prevents a
         * fast-exiting instance from being selected twice within one batch. */
        protocon_state_set_lifecycle_state(plans[i].pc_id, PROTOCON_RESERVED);
    }

    return MON_NO_ERROR;
}

static pc_monitor_error execute_batch_deployment(monitor_deploy_context_t *context,
                                                 payload_info_t *payload,
                                                 deploy_plan_t plans[],
                                                 uint32_t count)
{
    seL4_MessageInfo_t reclaim;
    uint64_t started_at;
    uint32_t pc_id;

    for (uint32_t i = 0; i < count; i++) {
        pc_id = plans[i].pc_id;

        if (plans[i].requires_reclaim) {
            monitor_reclaim_protocon_prepare(pc_id);
            reclaim = monitor_reclaim_protocon_restore(pc_id);

            if (microkit_msginfo_get_label(reclaim) != MON_NO_ERROR) {
                release_batch_reservations(&plans[i + 1], count - i - 1);
                return MON_FAIL_TO_DEPLOY;
            }
        }

        started_at = monitor_profile_counter();

        protocon_state_set_requester_channel(pc_id, context->request.requester_channel);
        monitor_profile_begin_deploy(pc_id, started_at);
        monitor_profile_record(pc_id, PC_PROFILE_DEPLOY_PARSE_PLAN, started_at);

        pc_monitor_error error = protocon_deploy_execute(payload, &plans[i]);
        if (error != MON_NO_ERROR) {
            SET_PROTOCON_AS_AVAILABLE(pc_id)
            release_batch_reservations(&plans[i + 1], count - i - 1);
            return error;
        }

        monitor_deploy_result_record(context, pc_id);
    }

    return MON_NO_ERROR;
}

static inline int monitor_requester_index(microkit_channel ch)
{
    if (ch > REQUESTER_PPC_CHANNEL_BASE ||
        ch <= REQUESTER_PPC_CHANNEL_BASE - MONITOR_MAX_REQUESTERS) {
        return -1;
    }

    return REQUESTER_PPC_CHANNEL_BASE - (int)ch;
}

static bool monitor_requester_config_valid(int requester)
{
    return monitor_requester_config.magic == REQUESTER_CONFIG_MAGIC &&
           monitor_requester_config.count <= MONITOR_MAX_REQUESTERS &&
           requester < (int)monitor_requester_config.count;
}

static inline bool
monitor_requester_payload(int requester, uintptr_t *payload_start, size_t *payload_capacity)
{
    const monitor_requester_payload_t *payload;
    bool config_valid;

    if (requester < 0 || requester >= MONITOR_MAX_REQUESTERS) {
        return false;
    }

    config_valid = monitor_requester_config_valid(requester);

    if (config_valid) {
        payload = &monitor_requester_config.requesters[requester];
        *payload_start = (uintptr_t)payload->payload_start;
        *payload_capacity = (size_t)payload->payload_capacity;
    } else if (requester == 0) {
        *payload_start = __carrels_payload_start;
        *payload_capacity = __carrels_payload_capacity;
    } else {
        return false;
    }

    return *payload_start != 0 && *payload_capacity != 0;
}

static inline monitor_deploy_context_t *monitor_deploy_context(microkit_channel ch)
{
    int requester = monitor_requester_index(ch);

    if (requester < 0 || requester >= MONITOR_MAX_REQUESTERS) {
        return NULL;
    }

    return &deploy_contexts[requester];
}

static pc_monitor_error monitor_deploy_request_begin(microkit_channel ch,
                                                     uint32_t requested_count,
                                                     uint64_t minimum_heap_size,
                                                     monitor_deploy_context_t **context_out)
{
    monitor_deploy_context_t *context;
    uintptr_t payload_start;
    size_t payload_capacity;
    microkit_channel requester_channel;
    bool payload_available;
    int requester;
    requester = monitor_requester_index(ch);
    context = monitor_deploy_context(ch);
    payload_available = monitor_requester_payload(requester,
                                                  &payload_start,
                                                  &payload_capacity);

    if (context == NULL || !payload_available) {
        return MON_INVALID_CALL;
    }

    if (context->request.pending) {
        return MON_FAIL_TO_DEPLOY;
    }

    requester_channel = REQUESTER_NOTIFY_CHANNEL_BASE - (microkit_channel)requester;

    context->request = (monitor_deploy_request_t){
        .num_req_pc = requested_count,
        .ppc_channel = ch,
        .requester_channel = requester_channel,
        .payload_start = payload_start,
        .payload_capacity = payload_capacity,
        .minimum_heap_size = minimum_heap_size,
        .pending = true,
        .notify_completion = false,
    };
    monitor_deploy_result_begin(context, requested_count);
    *context_out = context;

    return MON_NO_ERROR;
}

static inline uint64_t mktsymb_bundle_size(const mktsymb_header_t *header)
{
    const uint8_t *p = header->symbols;

    for (uint32_t i = 0; i < header->symbol_cnt; ++i) {
        mktsymb_symbol_t symbol;
        p = mktsymb_read_symbol(p, &symbol);
    }

    return (uint64_t)(p - header->base);
}

static inline bool
protocon_load_payload(uint32_t pc_id, uintptr_t dest, uintptr_t src, uint64_t elf_size)
{
    const mktsymb_header_t *sym = &protocon_states[pc_id].sym_header;
    size_t previous_image_size = protocon_states[pc_id].loaded_image_size;
    uint64_t sym_size = mktsymb_bundle_size(sym);
    uint64_t sym_offset = sizeof(protocon_image_header_t);
    monitor_pd_memory_entry_t memory = monitor_pd_memory_for(pc_id);
    uint64_t elf_offset;
    size_t image_size;

    if (sym_offset > memory.image_size ||
        sym_size > memory.image_size - sym_offset) {
        return false;
    }

    elf_offset = sym_offset + sym_size;
    if (elf_size > memory.image_size - elf_offset) {
        return false;
    }

    image_size = elf_offset + elf_size;

    protocon_image_header_t *header = (protocon_image_header_t *)dest;

    header->magic = PROTOCON_IMAGE_MAGIC;
    header->reserved = 0;
    header->mktsymb_offset = sym_offset;
    header->mktsymb_size = sym_size;
    header->elf_offset = elf_offset;
    header->elf_size = elf_size;

    memcpy((void *)(dest + sym_offset), sym->base, sym_size);
    memcpy((void *)(dest + elf_offset), (const void *)src, elf_size);

    /* The new image overwrites its entire range. If the previous tenant used
     * a larger image, clear only the tail that is not overwritten before the
     * Protocon is restarted. This preserves isolation without performing a
     * redundant full clear during reclaim. */
    if (previous_image_size > image_size) {
        memset((void *)(dest + image_size), 0, previous_image_size - image_size);
    }
    protocon_states[pc_id].loaded_image_size = image_size;

    TSLDR_DBG_PRINT(PROGNAME "pc=%d image=%x sym_off=%x sym_size=%d elf_off=%x elf_size=%d\n",
                    pc_id,
                    dest,
                    sym_offset,
                    sym_size,
                    elf_offset,
                    elf_size);
    return true;
}

static inline pc_monitor_error monitor_check_deploy_num(seL4_Word num_req_pc)
{
    if (num_req_pc < 1 || num_req_pc > ca_bootinfo.num_pc) {
        TSLDR_DBG_PRINT(PROGNAME "Invalid requested PC count: %d\n", num_req_pc);
        return MON_INVALID_REQ_PC_NUM;
    }
    return MON_NO_ERROR;
}

static inline pc_monitor_error protocon_deploy_plan_check(deploy_plan_t *plan)
{
    if (plan->pc_id >= PC_CHILD_PER_MONITOR_MAX_NUM || plan->pc_id < 0) {
        TSLDR_DBG_PRINT(PROGNAME "Failed to find suitable container for payload\n");
        return MON_NO_AVAIL_PC;
    }
    TSLDR_DBG_PRINT(PROGNAME "cid available: %d\n", plan->pc_id);
    return MON_NO_ERROR;
}

static void monitor_deploy_one_request(monitor_deploy_context_t *context)
{
    deploy_plan_t plans[PC_CHILD_PER_MONITOR_MAX_NUM] = {0};
    protocon_svc_req_t service_request = {0};
    monitor_deploy_request_t *request;
    payload_info_t payload_info = {0};
    pc_monitor_error error;
    seL4_Error err;
    uint32_t num_req_pc;
    uint8_t preferred_core;
    int requester;

    request = &context->request;
    num_req_pc = request->num_req_pc;

    TSLDR_DBG_PRINT(PROGNAME "entry of monitor_call_deploy_protocon_second_half\n");

    if (!request->targeted) {
        error = monitor_check_deploy_num(num_req_pc);

        if (error != MON_NO_ERROR) {
            monitor_deploy_result_complete(context, error);
            return;
        }
    }

    err = service_manifest_header_parse(&payload_info,
                                        request->payload_start,
                                        request->payload_capacity);

    if (err != seL4_NoError) {
        monitor_deploy_result_complete(context, MON_FAIL_TO_DEPLOY);
        return;
    }

    if (request->targeted) {
        protocon_state_set_requester_channel(request->target_pc, request->requester_channel);
        error = protocon_deploy_to_protocon(&payload_info, request->target_pc,
                                            request->minimum_heap_size);

        if (error == MON_NO_ERROR) {
            monitor_deploy_result_record(context, request->target_pc);
            error = monitor_acl_apply_deployment(request->target_pc,
                                                 request->requested_peer_mask,
                                                 &context->result.response.connected_peer_mask,
                                                 &context->result.response.rejected_peer_mask,
                                                 &context->result.response.unavailable_peer_mask);
        }

        monitor_deploy_result_complete(context, error);
    } else {
        service_manifest_parse(&payload_info, &service_request);
        service_request.minimum_heap_size = request->minimum_heap_size;
        requester = monitor_requester_index(request->ppc_channel);
        preferred_core = requester >= 0 ? (uint8_t)requester : UINT8_MAX;
        error = plan_batch_deployment(&service_request,
                                      plans,
                                      num_req_pc,
                                      preferred_core);

        if (error == MON_NO_ERROR) {
            error = execute_batch_deployment(context, &payload_info, plans, num_req_pc);
        }

        monitor_deploy_result_complete(context, error);
    }
}

static void monitor_deploy_worker(void)
{
    monitor_deploy_context_t *context = microkit_cothread_my_arg();

    for (;;) {
        monitor_deploy_one_request(context);
        context->request.pending = false;
        if (context->request.notify_completion) {
            microkit_notify(context->request.requester_channel);
        }

        /* A worker belongs permanently to one requester context. Keeping it
         * suspended here avoids recycling a stack whose previous coroutine
         * is still parked inside its final context switch. */
        microkit_cothread_yield_to_root();
    }
}

static inline pc_monitor_error monitor_deploy_worker_start(monitor_deploy_context_t *context)
{
    microkit_cothread_ref_t worker;
    size_t requester;

    requester = (size_t)(context - deploy_contexts);

    if (deploy_workers[requester] != LIBMICROKITCO_ROOT_THREAD) {
        return MON_NO_ERROR;
    }

    worker = microkit_cothread_spawn_suspended(monitor_deploy_worker,
                                               context);

    if (worker == LIBMICROKITCO_NULL_HANDLE) {
        TSLDR_DBG_PRINT(PROGNAME "cannot initialise monitor cothread for monitor call.\n");
        context->request.pending = false;
        return MON_FAIL_TO_INIT_COROUTINE;
    }

    deploy_workers[requester] = worker;

    return MON_NO_ERROR;
}

static seL4_MessageInfo_t monitor_deploy_result_reply(const monitor_deploy_context_t *context)
{
    const pc_deploy_result_t *response = &context->result.response;

    microkit_mr_set(PC_DEPLOY_RESULT_REQUESTED_COUNT, response->requested_count);
    microkit_mr_set(PC_DEPLOY_RESULT_DEPLOYED_COUNT, response->deployed_count);
    microkit_mr_set(PC_DEPLOY_RESULT_PROTOCON_MASK, response->protocon_mask);
    microkit_mr_set(PC_DEPLOY_RESULT_CONNECTED_PEER_MASK, response->connected_peer_mask);
    microkit_mr_set(PC_DEPLOY_RESULT_REJECTED_PEER_MASK, response->rejected_peer_mask);
    microkit_mr_set(PC_DEPLOY_RESULT_UNAVAILABLE_PEER_MASK, response->unavailable_peer_mask);

    return microkit_msginfo_new(context->result.error, PC_DEPLOY_RESULT_MR_COUNT);
}

static seL4_MessageInfo_t monitor_deploy_worker_run(monitor_deploy_context_t *context)
{
    microkit_cothread_ref_t worker;
    pc_monitor_error error;
    co_state_t worker_state;
    size_t requester;

    error = monitor_deploy_worker_start(context);

    if (error != MON_NO_ERROR) {
        monitor_deploy_result_complete(context, error);
        return microkit_msginfo_new(error, 0);
    }

    requester = (size_t)(context - deploy_contexts);
    worker = deploy_workers[requester];
    worker_state = microkit_cothread_query_state(worker);

    if (worker_state != cothread_ready) {
        return microkit_msginfo_new(MON_FAIL_TO_DEPLOY, 0);
    }

    /* Run all immediately available deployment work on this PPC's donated
     * scheduling context. The coroutine returns here only after completing
     * the deployment or blocking on an external I/O notification. */
    microkit_cothread_switch_to(worker);

    if (context->result.ready) {
        return monitor_deploy_result_reply(context);
    }

    context->request.notify_completion = true;
    return microkit_msginfo_new(MON_DEPLOY_IN_PROGRESS, 0);
}

static inline bool protocon_pre_instantiate(deploy_plan_t *plan, const payload_info_t *payload)
{
    uintptr_t dest = monitor_vm_region_base(&monitor_vm_layout.container_image, plan->pc_id);
    plan->pc_base = dest;
    assert(plan->pc_base != 0x0);

    plan->pc_entry = (Elf64_Addr)(tsldr_vm_layout.loader_program.base);
    assert(plan->pc_entry == ((Elf64_Ehdr *)(__carrels_protocon_start))->e_entry);

    return protocon_load_payload(plan->pc_id,
                                 (uintptr_t)(plan->pc_base),
                                 (uintptr_t)(payload->header_payload),
                                 (uint64_t)(payload->elf_payload_size));
}

static inline void protocon_init_txlo_info(const deploy_plan_t *plan)
{
    const dlg_delegator_t *src = dlg_find_delegator(&dlg, plan->pc_id);
    TSLDR_ASSERT(src != NULL);
    TSLDR_ASSERT(src->record_size <= 4096);

    void *dest = (void *)monitor_vm_region_base(&monitor_vm_layout.loader_metadata, plan->pc_id);
    memcpy(dest, src, src->record_size);
}

static inline void protocon_init_txlo_context(const deploy_plan_t *plan)
{
    /* todo: make sure by default the context is memzero-ed. */
    trustedlo_ctxt_t *ctxt =
        (trustedlo_ctxt_t *)monitor_vm_region_base(&monitor_vm_layout.loader_context, plan->pc_id);
    memcpy(ctxt, protocon_state_retrieve_context(plan->pc_id), sizeof(trustedlo_ctxt_t));
    /* make sure txlo context initialises for only one time. */
    if (ctxt->txlo_monitor_init_field.switch_count >= TXLO_CTXT_MAX_SWITCH_CNT) {
        ctxt->txlo_monitor_init_field.switch_count = 1;
    }
    ctxt->txlo_monitor_init_field.child_id = plan->pc_id;
    ctxt->txlo_monitor_init_field.channel = (10 + 64 + 15);
    ctxt->txlo_monitor_init_field.call_id = PC_MONITOR_CALL_BACKUP_CONTEXT;
    monitor_pd_memory_entry_t memory = monitor_pd_memory_for(plan->pc_id);
    ctxt->container_image_size = memory.image_size;
    ctxt->container_program_size = memory.program_size;
}

static inline void protocon_restart_loader(uint32_t pc_id, seL4_Word entry_point)
{
    seL4_UserContext ctxt = {0};

#if defined(CONFIG_ARCH_X86_64)
    ctxt.rip = entry_point;
    ctxt.rsp = TSLDR_VM_MICROKIT_X86_STACK_END;
#elif defined(CONFIG_ARCH_AARCH64)
    ctxt.pc = entry_point;
    ctxt.sp = TSLDR_VM_MICROKIT_AARCH64_STACK_END;
#else
#error "Unsupported architecture"
#endif

    seL4_Error err = seL4_TCB_WriteRegisters(BASE_TCB_CAP + pc_id, seL4_True, 0, 2, &ctxt);
    if (err != seL4_NoError) {
        TSLDR_DBG_PRINT(PROGNAME "Failed to restart loader for child %u: %d\n", pc_id, err);
        microkit_internal_crash(err);
    }
}

static inline void protocon_start(deploy_plan_t *plan)
{
    protocon_init_txlo_info(plan);
    protocon_init_txlo_context(plan);
    protocon_state_set_exit_reason(plan->pc_id, PC_EXIT_NONE);

    mktxlo_privilege_template_pd(plan->pc_id);

    SET_PROTOCON_AS_INSTANTIATED(plan->pc_id)

    protocon_restart_loader(plan->pc_id, plan->pc_entry);
    TSLDR_DBG_PRINT(PROGNAME "Started child PD at entrypoint address: %x\n", plan->pc_entry);
}

seL4_MessageInfo_t monitor_call_deploy_first_half(microkit_channel ch,
                                                  seL4_Word num_req_pc,
                                                  uint64_t minimum_heap_size)
{
    monitor_deploy_context_t *context = NULL;
    pc_monitor_error err = monitor_check_deploy_num(num_req_pc);
    if (err != MON_NO_ERROR) {
        goto fh_exit;
    }

    err = monitor_deploy_request_begin(ch, (uint32_t)num_req_pc,
                                       minimum_heap_size, &context);
    if (err != MON_NO_ERROR) {
        goto fh_exit;
    }

    return monitor_deploy_worker_run(context);

fh_exit:
    return microkit_msginfo_new(err, 0);
}

seL4_MessageInfo_t monitor_call_deploy_to_protocon(microkit_channel ch,
                                                   seL4_Word pc_id,
                                                   seL4_Word peer_mask,
                                                   seL4_Word peers_all,
                                                   uint64_t minimum_heap_size)
{
    protocon_lifecycle_state_t lifecycle;
    monitor_deploy_context_t *context = NULL;
    seL4_Word valid_mask;
    pc_monitor_error err;

    if (pc_id >= ca_bootinfo.num_pc) {
        return microkit_msginfo_new(MON_INVALID_PC_ID, 0);
    }

    lifecycle = protocon_states[pc_id].life_cycle_state;

    if (lifecycle != PROTOCON_PASSIVE && lifecycle != PROTOCON_RECLAIMABLE) {
        return microkit_msginfo_new(MON_PC_UNAVAILABLE, 0);
    }

    if (peers_all > 1) {
        return microkit_msginfo_new(MON_INVALID_PEER_SET, 0);
    }

    valid_mask = ((seL4_Word)1U << ca_bootinfo.num_pc) - 1U;
    if (peers_all) {
        peer_mask = valid_mask & ~((seL4_Word)1U << pc_id);
    } else if (peer_mask & ~valid_mask) {
        return microkit_msginfo_new(MON_INVALID_PEER_SET, 0);
    }
    if (peer_mask & ((seL4_Word)1U << pc_id)) {
        return microkit_msginfo_new(MON_INVALID_PEER_SET, 0);
    }
    err = monitor_deploy_request_begin(ch, 1, minimum_heap_size, &context);
    if (err != MON_NO_ERROR) {
        return microkit_msginfo_new(err, 0);
    }
    context->request.target_pc = (uint32_t)pc_id;
    context->request.requested_peer_mask = (uint32_t)peer_mask;
    context->request.targeted = true;

    return monitor_deploy_worker_run(context);
}

seL4_MessageInfo_t monitor_call_deploy_result(microkit_channel ch)
{
    monitor_deploy_context_t *context = monitor_deploy_context(ch);

    if (context == NULL) {
        return microkit_msginfo_new(MON_INVALID_CALL, 0);
    }
    if (!context->result.ready) {
        return microkit_msginfo_new(MON_DEPLOY_IN_PROGRESS, 0);
    }

    seL4_MessageInfo_t reply = monitor_deploy_result_reply(context);
    context->result.ready = false;

    return reply;
}

static pc_monitor_error protocon_deploy_to_protocon(payload_info_t *info,
                                                    uint32_t pc_id,
                                                    uint64_t minimum_heap_size)
{
    seL4_MessageInfo_t reclaim;
    uint64_t started_at;
    deploy_plan_t plan = {0};
    protocon_svc_req_t req = {0};

    service_manifest_parse(info, &req);
    req.minimum_heap_size = minimum_heap_size;
    service_planner_select_protocon_by_id(&req, &plan, protocon_states, pc_id);

    pc_monitor_error err = protocon_deploy_plan_check(&plan);
    if (err != MON_NO_ERROR) {
        monitor_profile_begin_deploy(pc_id, monitor_profile_counter());
        monitor_profile_fail(pc_id);
        return err;
    }

    if (plan.requires_reclaim) {
        reclaim = monitor_reclaim_protocon(pc_id);

        if (microkit_msginfo_get_label(reclaim) != MON_NO_ERROR) {
            return MON_FAIL_TO_DEPLOY;
        }
    }

    started_at = monitor_profile_counter();
    monitor_profile_begin_deploy(pc_id, started_at);
    monitor_profile_record(pc_id, PC_PROFILE_DEPLOY_PARSE_PLAN, started_at);

    return protocon_deploy_execute(info, &plan);
}

static pc_monitor_error protocon_deploy_execute(payload_info_t *info, deploy_plan_t *plan)
{
    unsigned int pc_id = (unsigned int)plan->pc_id;

    /* Copy the payload and symbol metadata into the Protocon image region. */
    MONITOR_PROFILE_TRACE_SET(payload_copy);
    {
        if (!protocon_pre_instantiate(plan, info)) {
            monitor_profile_fail(pc_id);
            return MON_FAIL_TO_DEPLOY;
        }
    }
    MONITOR_PROFILE_TRACE_RECORD(payload_copy, pc_id, PC_PROFILE_DEPLOY_PAYLOAD_COPY);

    /* Resolve and install the services requested by the payload. */
    MONITOR_PROFILE_TRACE_SET(service_install);
    {
        if (!service_installer_apply(plan)) {
            monitor_profile_fail(pc_id);
            return MON_FAIL_TO_DEPLOY;
        }
    }
    MONITOR_PROFILE_TRACE_RECORD(service_install, pc_id, PC_PROFILE_DEPLOY_SERVICE_INSTALL);

    /* Initialise the trusted loader state and start the Protocon. */
    MONITOR_PROFILE_TRACE_SET(protocon_start);
    {
        protocon_start(plan);
    }
    MONITOR_PROFILE_TRACE_RECORD(protocon_start, pc_id, PC_PROFILE_DEPLOY_START);

    monitor_profile_mark_running(pc_id);

    return MON_NO_ERROR;
}
