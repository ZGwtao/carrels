/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

#define JOIN_(a, b) a##b
#define JOIN(a, b) JOIN_(a, b)

/* Embed each application image in the issuer under its payload name. */
    .section .rodata.benchmark_payload, "a", %progbits
    .balign 16
    .global JOIN(payload_, JOIN(PAYLOAD_NAME, _start))
JOIN(payload_, JOIN(PAYLOAD_NAME, _start)):
    .incbin PAYLOAD_PATH
    .global JOIN(payload_, JOIN(PAYLOAD_NAME, _end))
JOIN(payload_, JOIN(PAYLOAD_NAME, _end)):
