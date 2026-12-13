/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

    .section .rodata.benchmark_payload, "a", %progbits
    .balign 16
    .global benchmark_payload_start
benchmark_payload_start:
    .incbin BENCHMARK_PAYLOAD_PATH
    .global benchmark_payload_end
benchmark_payload_end:
