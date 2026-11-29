/*
 * Copyright 2026, UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <stdint.h>

#include "boot_protocol.h"

__attribute__((noreturn)) static inline void report_application_entry(void)
{
    register uint64_t function_id __asm__("x0") = UKF_PSCI_SYSTEM_OFF_ID;

    /* Reaching the application entry terminates the measured guest interval. */
    __asm__ volatile("smc #0" : "+r"(function_id) : : "memory");
    __builtin_unreachable();
}

int main(void)
{
    report_application_entry();
}
