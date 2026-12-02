/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <carrels-monitor.h>

seL4_MessageInfo_t monitor_call_suspend_protocon(microkit_channel ch)
{
    microkit_channel target_pd_id = ch;
    if (target_pd_id < 0 || target_pd_id >= PC_CHILD_PER_MONITOR_MAX_NUM) {
        TSLDR_DBG_PRINT(PROGNAME "Invalid PD id given for suspend\n");
        return microkit_msginfo_new(MON_INVALID_PC_ID, 0);
    }
    microkit_channel cid_to_check = target_pd_id + PC_MONITOR_PROTOCON_BASE_CHANNEL;
    microkit_channel cid = monitor_get_pcid_from_ch(cid_to_check);
    if (cid == (INVALID_PC_ID)) {
        TSLDR_DBG_PRINT(PROGNAME "Invalid PD id to restore given with ch: %d\n", cid_to_check);
    } else {
        if (!protocon_state_check_lifecycle_state(cid, PROTOCON_ACTIVE)) {
            TSLDR_DBG_PRINT(PROGNAME "PD to suspend must be active first!\n");
        } else {
            SET_PROTOCON_AS_SUSPENDED(cid)
            microkit_pd_stop(target_pd_id);
        }
    }
    monitor_main_notify_protocon_requester(target_pd_id);
    return microkit_msginfo_new(MON_NO_ERROR, 0);
}
