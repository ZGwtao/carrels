/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <microkit.h>
#include <stdint.h>
#include <sddf/util/printf.h>

#include <carrels/boot_time.h>

#include "../../../../include/carrels-user.h"

int uk_app_main(void)
{
	uint64_t boot_cycles;

	boot_cycles = carrels_boot_time_elapsed();

	/* Capture the endpoint before reporting or reclaiming the Protocon. */
	microkit_mr_set(0, PC_MONITOR_CALL_PROFILE_REPORT);
	microkit_mr_set(1, boot_cycles);

	microkit_msginfo info = microkit_ppcall(15, microkit_msginfo_new(0, 2));
	if (microkit_msginfo_get_label(info) != seL4_NoError)
		microkit_internal_crash(-1);

	microkit_mr_set(0, PC_MONITOR_CALL_TERMINATE);
	(void)microkit_ppcall(15, microkit_msginfo_new(0, 1));

	for (;;) {
		__asm__ volatile("" ::: "memory");
	}
}
