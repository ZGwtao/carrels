/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <carrels-monitor.h>

static void monitor_release_protocon_acl(microkit_channel pc_id)
{
    /* Remove the Protocon's peer access rules. */
    MONITOR_PROFILE_TRACE_SET(acl_release);
    {
        monitor_acl_release_protocon(pc_id);
    }
    MONITOR_PROFILE_TRACE_RECORD(acl_release,
                                 (unsigned int)pc_id,
                                 PC_PROFILE_RECLAIM_ACL);
}

void monitor_reclaim_protocon_prepare(microkit_channel pc_id)
{
    monitor_release_protocon_acl(pc_id);

    /* Stop the Protocon PD before restoring its loader. */
    MONITOR_PROFILE_TRACE_SET(pd_stop);
    {
        microkit_pd_stop(pc_id);
    }
    MONITOR_PROFILE_TRACE_RECORD(pd_stop,
                                 (unsigned int)pc_id,
                                 PC_PROFILE_RECLAIM_PD_STOP);
}

seL4_MessageInfo_t monitor_reclaim_protocon_restore(microkit_channel pc_id)
{
    return monitor_call_restore_protocon(pc_id + PROTOCON_CHANNEL_BASE);
}

seL4_MessageInfo_t monitor_reclaim_protocon(microkit_channel pc_id)
{
    monitor_reclaim_protocon_prepare(pc_id);
    return monitor_reclaim_protocon_restore(pc_id);
}

seL4_MessageInfo_t monitor_call_reclaim_protocons(seL4_Word requested)
{
    bool reclaimable;
    microkit_channel pc_id;
    seL4_MessageInfo_t reclaim;
    seL4_Word error;
    seL4_Word reclaimed;
    seL4_Word target;

    reclaimed = 0;

    for (pc_id = 0; pc_id < ca_bootinfo.num_pc; pc_id++) {
        target = (seL4_Word)1U << pc_id;

        if ((requested & target) == 0) {
            continue;
        }

        reclaimable = protocon_state_check_lifecycle_state(pc_id,
                                                           PROTOCON_RECLAIMABLE);
        if (!reclaimable) {
            continue;
        }

        reclaim = monitor_reclaim_protocon(pc_id);
        error = microkit_msginfo_get_label(reclaim);

        if (error == MON_NO_ERROR) {
            reclaimed |= target;
        }
    }

    microkit_mr_set(0, reclaimed);

    return microkit_msginfo_new(MON_NO_ERROR, 1);
}

seL4_MessageInfo_t monitor_reclaim_faulted_protocon(uint32_t pc_id)
{
    /* A UserException reply will leave the faulting TCB inactive after the
     * Monitor returns. Stopping it here would cancel the outstanding reply
     * and prevent MCS from returning its donated scheduling context. */
    monitor_release_protocon_acl(pc_id);
    return monitor_reclaim_protocon_restore(pc_id);
}

void monitor_mark_protocon_reclaimable(uint32_t pc_id, pc_exit_reason_t reason)
{
    protocon_state_set_exit_reason(pc_id, reason);
    monitor_profile_mark_terminate(pc_id);
    SET_PROTOCON_AS_RECLAIMABLE(pc_id)
    monitor_main_notify_protocon_requester((microkit_channel)pc_id);
}

seL4_MessageInfo_t monitor_call_mark_protocon_reclaimable(microkit_channel ch,
                                                          pc_exit_reason_t reason)
{
    microkit_channel pc_id;

    pc_id = monitor_get_pcid_from_ch(ch);

    if (pc_id == INVALID_PC_ID ||
        !protocon_state_check_lifecycle_state(pc_id, PROTOCON_ACTIVE)) {
        return microkit_msginfo_new(MON_INVALID_PC_ID, 0);
    }

    monitor_mark_protocon_reclaimable((uint32_t)pc_id, reason);

    /* The payload remains runnable until a later deployment reclaims this
     * Protocon. Reply first so a passive Monitor does not suspend the caller
     * whose scheduling context it is currently borrowing. */
    return microkit_msginfo_new(MON_NO_ERROR, 0);
}

seL4_MessageInfo_t monitor_call_stop_and_restore_protocon(microkit_channel ch,
                                                          pc_exit_reason_t reason)
{
    microkit_channel target_pd_id;

    target_pd_id = ch;

    if (target_pd_id >= PC_CHILD_PER_MONITOR_MAX_NUM) {
        TSLDR_DBG_PRINT(PROGNAME "Invalid PD id given for stop and restore\n");
        return microkit_msginfo_new(MON_INVALID_PC_ID, 0);
    }

    protocon_state_set_exit_reason((uint32_t)target_pd_id, reason);
    monitor_profile_mark_terminate((unsigned int)target_pd_id);

    return monitor_reclaim_protocon(target_pd_id);
}

seL4_MessageInfo_t monitor_call_restore_protocon(microkit_channel ch)
{
    microkit_channel cid;

    cid = monitor_get_pcid_from_ch(ch);

    if (cid == INVALID_PC_ID) {
        TSLDR_DBG_PRINT(PROGNAME "Invalid PD id to restore given with ch: %d\n", ch);
        return microkit_msginfo_new(MON_INVALID_PC_ID, 0);
    }

    SET_PROTOCON_AS_AVAILABLE(cid)
    monitor_main_load_trustedlo(cid);
    monitor_profile_complete_reclaim((unsigned int)cid);
    monitor_main_notify_protocon_requester(cid);

    return microkit_msginfo_new(MON_NO_ERROR, 0);
}
