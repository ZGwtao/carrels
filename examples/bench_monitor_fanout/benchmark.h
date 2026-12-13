/*
 * Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <microkit.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define COMPLETION_CHANNEL 32
#define PAYLOAD_VADDR UINT64_C(0x100000000)
#define PAYLOAD_STRIDE UINT64_C(0x800000)
#define PAYLOAD_CAPACITY UINT64_C(0x20000)
#define RESULTS_VADDR UINT64_C(0x0C000000)

#ifndef MONITOR_COUNT
#define MONITOR_COUNT 32
#endif
#ifndef CORE_ID
#define CORE_ID 0
#endif
#ifndef CORE_COUNT
#define CORE_COUNT 1
#endif
#ifndef FANOUT_WINDOW
#define FANOUT_WINDOW MONITOR_COUNT
#endif
#ifndef WARMUP_ROUNDS
#define WARMUP_ROUNDS 2
#endif
#ifndef SAMPLE_ROUNDS
#define SAMPLE_ROUNDS 100
#endif

/* Shared startup and Monitor protocol used by both workload modes. */
void benchmark_fail(const char *reason);
uint64_t benchmark_time_now(void);
microkit_msginfo benchmark_query(unsigned int monitor, seL4_Word operation);
void benchmark_wait_for_monitors(void);
void benchmark_load_payloads(void);
void benchmark_prime_monitor(unsigned int monitor);
microkit_msginfo benchmark_submit(unsigned int monitor);
bool benchmark_collect(unsigned int monitor, uint32_t *mask);
bool benchmark_reclaimed(unsigned int monitor, uint32_t mask);
void benchmark_wait_for_event(uint64_t delay_ns);
uint32_t benchmark_completion_events(void);

/* Implemented by the selected issuer workload; runs in a cothread. */
void run_benchmark(void);
