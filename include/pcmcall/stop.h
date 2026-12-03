/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <microkit.h>
#include <carrels-user.h>
#include <pcmcall/error.h>

seL4_MessageInfo_t monitor_call_restore_protocon(microkit_channel ch);

seL4_MessageInfo_t monitor_call_stop_and_restore_protocon(microkit_channel ch,
                                                          pc_exit_reason_t reason);

seL4_MessageInfo_t monitor_call_mark_protocon_reclaimable(microkit_channel ch,
                                                          pc_exit_reason_t reason);

/* Reclaim requested RECLAIMABLE Protocons and return the successful bitmap in MR0. */
seL4_MessageInfo_t monitor_call_reclaim_protocons(seL4_Word requested);

void monitor_mark_protocon_reclaimable(uint32_t pc_id, pc_exit_reason_t reason);

seL4_MessageInfo_t monitor_reclaim_faulted_protocon(uint32_t pc_id);

void monitor_reclaim_protocon_prepare(microkit_channel pc_id);

seL4_MessageInfo_t monitor_reclaim_protocon_restore(microkit_channel pc_id);

seL4_MessageInfo_t monitor_reclaim_protocon(microkit_channel pc_id);
