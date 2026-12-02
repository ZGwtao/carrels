/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <carrels-monitor.h>
#include <libtrustedlo.h>

#define FAULT_REPLY_DONT_RESTART (1)

static bool monitor_fault_is_empty_protocon(seL4_Word label)
{
    seL4_Word address;
    seL4_Word ip;

    if (label != seL4_Fault_VMFault) {
        return false;
    }

    ip = microkit_mr_get(seL4_VMFault_IP);
    address = microkit_mr_get(seL4_VMFault_Addr);

    return (ip | address) == 0;
}

static void monitor_print_vm_fault(microkit_child child)
{
    seL4_Word address;
    seL4_Word fsr;
    seL4_Word ip;
    seL4_Word prefetch_fault;

    ip = microkit_mr_get(seL4_VMFault_IP);
    address = microkit_mr_get(seL4_VMFault_Addr);
    prefetch_fault = microkit_mr_get(seL4_VMFault_PrefetchFault);
    fsr = microkit_mr_get(seL4_VMFault_FSR);

    /* Debug printing compiles out in benchmark configurations. */
    (void)ip;
    (void)address;
    (void)prefetch_fault;
    (void)fsr;

    TSLDR_DBG_PRINT(PROGNAME "seL4_Fault_VMFault\n");
    TSLDR_DBG_PRINT(PROGNAME "child: %d\n", child);
    TSLDR_DBG_PRINT(PROGNAME "Fault address: 0x%llx\n", (unsigned long long)address);
    TSLDR_DBG_PRINT(PROGNAME "Fault instruction pointer: 0x%llx\n", (unsigned long long)ip);
    TSLDR_DBG_PRINT(PROGNAME "Prefetch fault: %llu\n", (unsigned long long)prefetch_fault);
    TSLDR_DBG_PRINT(PROGNAME "FSR: 0x%llx\n", (unsigned long long)fsr);
    TSLDR_DBG_PRINT(PROGNAME "Fault type: %s\n",
                    prefetch_fault ? "instruction fetch" : "data access");
}

seL4_Bool monitor_main_handle_fault(microkit_child child,
                                    microkit_msginfo msginfo,
                                    microkit_msginfo *reply_msginfo)
{
    seL4_Word label;

    label = microkit_msginfo_get_label(msginfo);

    if (monitor_fault_is_empty_protocon(label)) {
        TSLDR_DBG_PRINT(PROGNAME "receive the first fault from an empty pd with id: '%d'\n", child);
        microkit_pd_stop(child);
        return seL4_False;
    }

    if (label == seL4_Fault_VMFault) {
        monitor_print_vm_fault(child);
    }

    TSLDR_DBG_PRINT(PROGNAME "Fault label: %llu\n", (unsigned long long)label);

    if (label == seL4_Fault_UserException) {
        protocon_state_set_exit_reason(child, PC_EXIT_FAULTED);
        monitor_profile_mark_terminate(child);
        monitor_reclaim_faulted_protocon(child);

        /* For UserException, a non-zero reply label returns the donated SC
         * but tells seL4 to leave the faulting TCB inactive. */
        *reply_msginfo = microkit_msginfo_new(FAULT_REPLY_DONT_RESTART, 0);
        return seL4_True;
    }

    /* Fault replies such as Arm VMFault always restart the child. Keep those
     * faults blocked and defer destructive cleanup to the next deployment. */
    monitor_mark_protocon_reclaimable(child, PC_EXIT_FAULTED);
    return seL4_False;
}
