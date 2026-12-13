/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <carrels-monitor.h>
#include <libtrustedlo.h>
#include <monitor/init/boot.h>
#include <service/cache.h>

seL4_MessageInfo_t monitor_main_handle_pccall(microkit_channel ch,
                                               microkit_msginfo msginfo)
{
    /* get the first word of the message */
    seL4_Word call_id = microkit_mr_get(0);
    seL4_MessageInfo_t ret = microkit_msginfo_new(0, 0);

    /* call for the container monitor */
    switch (call_id) {
    case PC_MONITOR_CALL_DEPLOY: {
        TSLDR_DBG_PRINT(PROGNAME "Deploy an application to a dynamic PD\n");
        seL4_Word num_req_pc = microkit_mr_get(1);
        uint64_t minimum_heap_size;
        minimum_heap_size = microkit_msginfo_get_count(msginfo) >= 3 ?
            microkit_mr_get(2) : 0;
        ret = monitor_call_deploy_first_half(ch, num_req_pc, minimum_heap_size);
        break;
    }
    case PC_MONITOR_CALL_DEPLOY_TO_PROTOCON: {
        seL4_Word pc_id = microkit_mr_get(1);
        seL4_Word peer_mask = microkit_mr_get(2);
        seL4_Word peers_all = microkit_mr_get(3);
        uint64_t minimum_heap_size;
        minimum_heap_size = microkit_msginfo_get_count(msginfo) >= 5 ?
            microkit_mr_get(4) : 0;
        ret = monitor_call_deploy_to_protocon(ch, pc_id, peer_mask, peers_all,
                                              minimum_heap_size);
        break;
    }
    case PC_MONITOR_CALL_DEPLOY_RESULT:
        ret = monitor_call_deploy_result(ch);
        break;
    case PC_MONITOR_CALL_PROFILE:
        seL4_Word pc_id = microkit_mr_get(1);
        seL4_Word lifecycle_metric = microkit_mr_get(2);
        ret = monitor_call_profile(pc_id, lifecycle_metric);
        break;
    case PC_MONITOR_CALL_QUERY_EXIT_REASON:
        ret = monitor_call_query_exit_reason(microkit_mr_get(1));
        break;
    case PC_MONITOR_CALL_FLIP_ACL_RULE:
        pd_io_acl_rule = !pd_io_acl_rule;
        break;
    case PC_MONITOR_CALL_SET_VSWITCH_ACL: {
        seL4_Word port0 = microkit_mr_get(1);
        seL4_Word port1 = microkit_mr_get(2);
        seL4_Word allow = microkit_mr_get(3);
        ret = monitor_call_set_vswitch_acl(port0, port1, allow);
        break;
    }
    case PC_MONITOR_CALL_BACKUP_CONTEXT:
        TSLDR_DBG_PRINT(PROGNAME "Backing up trusted loading context for dynamic PD with ID: %d\n",
                        monitor_get_pcid_from_ch(ch));
        ret = monitor_call_backup_protocon_loading_context(ch);
        break;
    case PC_MONITOR_CALL_TERMINATE:
        TSLDR_DBG_PRINT(PROGNAME "Mark a dynamic PD for lazy reclamation\n");
        ret = monitor_call_mark_protocon_reclaimable(ch, PC_EXIT_TERMINATED);
        break;
    case PC_MONITOR_CALL_PROFILE_REPORT:
        ret = monitor_call_profile_report(ch, microkit_mr_get(1));
        break;
    case PC_MONITOR_CALL_QUERY_STATUS: {
        pc_monitor_status_t status;

        status = PC_MONITOR_STATUS_BOOTING;
        if (monitor_boot_is_complete()) {
            status = PC_MONITOR_STATUS_READY;
        }

        microkit_mr_set(0, status);
        ret = microkit_msginfo_new(MON_NO_ERROR, 1);
        break;
    }
    case PC_MONITOR_CALL_SUSPEND: {
        seL4_Word target_pd_id = seL4_GetMR(1);
        TSLDR_DBG_PRINT(PROGNAME "Suspend dynamic PD with ID: %d\n", target_pd_id);
        ret = monitor_call_suspend_protocon(target_pd_id);
        break;
    }
    case PC_MONITOR_CALL_RESUME: {
        seL4_Word target_pd_id = seL4_GetMR(1);
        TSLDR_DBG_PRINT(PROGNAME "Resume dynamic PD with ID: %d\n", target_pd_id);
        ret = monitor_call_resume_protocon(target_pd_id);
        break;
    }
    case PC_MONITOR_CALL_LIST_PROTOCONS:
        TSLDR_DBG_PRINT(PROGNAME "List states of dynamic PDs\n");
        ret = monitor_call_list_protocons();
        break;
    case PC_MONITOR_CALL_QUERY_PROTOCONS:
        TSLDR_DBG_PRINT(PROGNAME "Query states of dynamic PDs\n");
        ret = monitor_call_query_protocons(ch);
        break;
    case PC_MONITOR_CALL_RECLAIM_PROTOCONS:
        ret = monitor_call_reclaim_protocons(microkit_mr_get(1));
        break;
    case PC_MONITOR_CALL_CLEAR_SERVICE_CACHE:
        if (ch != REQUESTER_PPC_CHANNEL_BASE) {
            ret = microkit_msginfo_new(MON_INVALID_CALL, 0);
            break;
        }

        svc_cache_clear(&svc_cache);
        ret = microkit_msginfo_new(MON_NO_ERROR, 0);
        break;
    case PC_MONITOR_CALL_TERMINATE_EXT: {
        microkit_channel target_pd_id = seL4_GetMR(1);
        if (ch >= 24) {
            target_pd_id = monitor_get_pcid_from_ch(ch);
        }
        TSLDR_DBG_PRINT(PROGNAME "Terminate dynamic PD with ID: %d\n", target_pd_id);
        ret = monitor_call_stop_and_restore_protocon(target_pd_id, PC_EXIT_STOPPED);
        break;
    }
    default: {
        TSLDR_DBG_PRINT(PROGNAME "Undefined container monitor call: %d\n", call_id);
        microkit_channel pc_id = monitor_get_pcid_from_ch(ch);

        if (pc_id == INVALID_PC_ID) {
            ret = microkit_msginfo_new(MON_INVALID_CALL, 0);
        } else {
            /* An unknown call from an untrusted payload is a protocol
             * violation. Do not rely on that payload to terminate itself. */
            ret = monitor_call_stop_and_restore_protocon(pc_id, PC_EXIT_INVALID_CALL);
        }
        break;
    }
    }

    return ret;
}
