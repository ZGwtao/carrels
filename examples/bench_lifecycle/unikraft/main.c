/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

int uk_app_main(void)
{
#if defined(__aarch64__)
    __asm__ volatile(".inst 0x00000000");
#elif defined(__x86_64__)
    __asm__ volatile("ud2");
#else
#error "Unsupported architecture"
#endif
}
