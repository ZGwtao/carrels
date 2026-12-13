/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <carrels-services.h>

#include <pcmcall/deploy.h>
#include <pcmcall/network.h>
#include <pcmcall/query.h>
#include <pcmcall/resume.h>
#include <pcmcall/stop.h>
#include <pcmcall/support.h>
#include <pcmcall/suspend.h>

extern seL4_Word pd_io_acl_rule;

seL4_MessageInfo_t monitor_main_handle_pccall(microkit_channel ch,
                                               microkit_msginfo msginfo);
