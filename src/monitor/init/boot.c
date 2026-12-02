/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <monitor/init/boot.h>

static bool monitor_boot_complete;

void monitor_boot_mark_complete(void)
{
    monitor_boot_complete = true;
}

bool monitor_boot_is_complete(void)
{
    return monitor_boot_complete;
}
