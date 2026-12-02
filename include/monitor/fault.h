/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <microkit.h>

seL4_Bool monitor_main_handle_fault(microkit_child child,
                                    microkit_msginfo msginfo,
                                    microkit_msginfo *reply_msginfo);
