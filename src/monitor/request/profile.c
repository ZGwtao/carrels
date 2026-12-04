/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <string.h>

#include <carrels-monitor.h>
#include <monitor_vm_layout.h>
#include <txloprofile.h>

/* Each protocon has one lifecycle profiling context */
pc_profile_context_t monitor_profile_contexts[PC_CHILD_PER_MONITOR_MAX_NUM];

#if TXLO_PROFILE
static bool monitor_profile_loader_marks_valid(const volatile txlo_profile_t *profile,
                                               uint64_t terminated_at)
{
    if (profile->magic != TXLO_PROFILE_MAGIC ||
        profile->marks[TXLO_MARK_BEGIN] == 0) {
        return false;
    }

    for (unsigned int i = 1; i < TXLO_MARK_COUNT; i++) {
        if (profile->marks[i] < profile->marks[i - 1] ||
            profile->marks[i] > terminated_at) {
            return false;
        }
    }

    return true;
}

static void monitor_profile_record_loader(unsigned int pc_id, uint64_t terminated_at)
{
    pc_profile_context_t *context;
    const volatile txlo_profile_t *profile;
    uintptr_t program_base;
    uintptr_t profile_addr;

    context = monitor_profile_context(pc_id);
    program_base = monitor_vm_region_base(&monitor_vm_layout.loader_program, pc_id);
    profile_addr = program_base + monitor_vm_layout.loader_program.size;
    profile_addr -= sizeof(txlo_profile_t);
    profile = (const volatile txlo_profile_t *)profile_addr;

    if (!monitor_profile_loader_marks_valid(profile, terminated_at)) {
        TSLDR_DBG_PRINT(PROGNAME "Invalid loader profile: magic=%lx begin=%lu "
                        "context=%lu payload=%lu ready=%lu end=%lu\n",
                        profile->magic,
                        profile->marks[TXLO_MARK_BEGIN],
                        profile->marks[TXLO_MARK_CONTEXT],
                        profile->marks[TXLO_MARK_PAYLOAD],
                        profile->marks[TXLO_MARK_READY],
                        terminated_at);
        return;
    }

    context->metrics[PC_PROFILE_LOADER_VALIDATE] =
        profile->marks[TXLO_MARK_VALIDATED] - profile->marks[TXLO_MARK_BEGIN];
    context->metrics[PC_PROFILE_LOADER_CONTEXT_PARSE] =
        profile->marks[TXLO_MARK_CONTEXT_PARSED] - profile->marks[TXLO_MARK_VALIDATED];
    context->metrics[PC_PROFILE_LOADER_CONTEXT_RECONCILE] =
        profile->marks[TXLO_MARK_CONTEXT_RECONCILED] - profile->marks[TXLO_MARK_CONTEXT_PARSED];
    context->metrics[PC_PROFILE_LOADER_CONTEXT_POPULATE] =
        profile->marks[TXLO_MARK_CONTEXT_POPULATED] - profile->marks[TXLO_MARK_CONTEXT_RECONCILED];
    context->metrics[PC_PROFILE_LOADER_CONTEXT_REVOKE] =
        profile->marks[TXLO_MARK_CONTEXT_REVOKED] - profile->marks[TXLO_MARK_CONTEXT_POPULATED];
    context->metrics[PC_PROFILE_LOADER_CONTEXT_RESTORE] =
        profile->marks[TXLO_MARK_CONTEXT_RESTORED] - profile->marks[TXLO_MARK_CONTEXT_REVOKED];
    context->metrics[PC_PROFILE_LOADER_CONTEXT_DEPRIVILEGE] =
        profile->marks[TXLO_MARK_CONTEXT] - profile->marks[TXLO_MARK_CONTEXT_RESTORED];
    context->metrics[PC_PROFILE_LOADER_CONTEXT] =
        profile->marks[TXLO_MARK_CONTEXT] - profile->marks[TXLO_MARK_VALIDATED];
    context->metrics[PC_PROFILE_LOADER_PAYLOAD] =
        profile->marks[TXLO_MARK_PAYLOAD] - profile->marks[TXLO_MARK_CONTEXT];
    context->metrics[PC_PROFILE_LOADER_SYMBOLS] =
        profile->marks[TXLO_MARK_SYMBOLS] - profile->marks[TXLO_MARK_PAYLOAD];
    context->metrics[PC_PROFILE_LOADER_TRAMPOLINE] =
        profile->marks[TXLO_MARK_TRAMPOLINE] - profile->marks[TXLO_MARK_SYMBOLS];
    context->metrics[PC_PROFILE_LOADER_FINALIZE] =
        profile->marks[TXLO_MARK_READY] - profile->marks[TXLO_MARK_TRAMPOLINE];
    context->metrics[PC_PROFILE_LOADER_TOTAL] =
        profile->marks[TXLO_MARK_READY] - profile->marks[TXLO_MARK_BEGIN];
    context->metrics[PC_PROFILE_LOADER_TO_TERMINATE] =
        terminated_at - profile->marks[TXLO_MARK_READY];
}
#endif

void monitor_profile_begin_deploy(unsigned int pc_id, uint64_t started_at)
{
    pc_profile_context_t *context = monitor_profile_context(pc_id);

    /* Update lifecycle counter */
    uint64_t generation = context->generation + 1;

    /* Reset the entire context for the new lifecycle */
    memset(context, 0, sizeof(*context));

    context->generation = generation;
    context->state = PC_PROFILE_STATE_DEPLOYING;
    context->deploy_started_at = started_at;
}

void monitor_profile_mark_running(unsigned int pc_id)
{
    pc_profile_context_t *context = monitor_profile_context(pc_id);

    context->state = PC_PROFILE_STATE_RUNNING;
    context->protocon_started_at = monitor_profile_counter();
    context->metrics[PC_PROFILE_DEPLOY_TOTAL] =
        context->protocon_started_at - context->deploy_started_at;
}

void monitor_profile_mark_terminate(unsigned int pc_id)
{
    pc_profile_context_t *context = monitor_profile_context(pc_id);

    context->terminate_received_at = monitor_profile_counter();
    context->metrics[PC_PROFILE_RUNNING_TO_TERMINATE] =
        context->terminate_received_at - context->protocon_started_at;
#if TXLO_PROFILE
    monitor_profile_record_loader(pc_id, context->terminate_received_at);
#endif
    context->state = PC_PROFILE_STATE_RECLAIMING;
}

void monitor_profile_complete_reclaim(unsigned int pc_id)
{
    pc_profile_context_t *context = monitor_profile_context(pc_id);

    context->reclaim_completed_at = monitor_profile_counter();
    context->metrics[PC_PROFILE_RECLAIM_TOTAL] =
        context->reclaim_completed_at - context->terminate_received_at;
    context->metrics[PC_PROFILE_LIFECYCLE_TOTAL] =
        context->reclaim_completed_at - context->deploy_started_at;
    context->state = PC_PROFILE_STATE_COMPLETE;
}

void monitor_profile_fail(unsigned int pc_id)
{
    monitor_profile_context(pc_id)->state = PC_PROFILE_STATE_FAILED;
}

seL4_MessageInfo_t monitor_call_profile(seL4_Word pc_id, seL4_Word metric)
{
    if (pc_id >= PC_CHILD_PER_MONITOR_MAX_NUM) {
        return microkit_msginfo_new(MON_INVALID_PC_ID, 0);
    }
    if (metric >= PC_PROFILE_COUNT) {
        return microkit_msginfo_new(MON_INVALID_REQ_PC_NUM, 0);
    }

    const pc_profile_context_t *context = monitor_profile_context((unsigned int)pc_id);

    microkit_mr_set(0, context->metrics[metric]);
    microkit_mr_set(1, context->generation);
    microkit_mr_set(2, context->state);

    return microkit_msginfo_new(MON_NO_ERROR, 3);
}

seL4_MessageInfo_t monitor_call_profile_report(microkit_channel ch, uint64_t value)
{
    microkit_channel pc_id = monitor_get_pcid_from_ch(ch);

    /* A report belongs to the calling Protocon. Deriving the owner from the
     * channel prevents issuers and peer Protocons from writing its value. */
    if (pc_id == INVALID_PC_ID) {
        return microkit_msginfo_new(MON_INVALID_CALL, 0);
    }

    monitor_profile_set((unsigned int)pc_id, PC_PROFILE_REPORT, value);

    return microkit_msginfo_new(MON_NO_ERROR, 0);
}
