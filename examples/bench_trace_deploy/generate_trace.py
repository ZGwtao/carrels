#!/usr/bin/env python3
"""Turn one InVitro minute into deterministic deployment arrivals."""

import argparse
import csv
import io
import random
import tarfile
from pathlib import Path


def function_key(row):
    return row["HashOwner"], row["HashApp"], row["HashFunction"]


def assign_monitors(events, cores, monitors):
    """Route each arrival using only work assigned by earlier arrivals."""
    core_busy_until = [0] * cores
    monitor_busy_until = [[0] * monitors for _ in range(cores)]
    core_work_ms = [0] * cores
    monitor_work_ms = [[0] * monitors for _ in range(cores)]
    assigned = []

    for sequence, (offset, function_id, duration_ms) in enumerate(events):
        core = min(range(cores), key=lambda candidate: (
            max(0, core_busy_until[candidate] - offset),
            core_work_ms[candidate],
            (candidate - sequence) % cores))
        monitor = min(range(monitors), key=lambda candidate: (
            max(0, monitor_busy_until[core][candidate] - offset),
            monitor_work_ms[core][candidate],
            (candidate - sequence) % monitors))
        duration_ns = duration_ms * 1_000_000
        core_busy_until[core] = max(offset, core_busy_until[core]) + duration_ns
        core_work_ms[core] += duration_ms
        monitor_busy_until[core][monitor] = (
            max(offset, monitor_busy_until[core][monitor]) + duration_ns)
        monitor_work_ms[core][monitor] += duration_ms
        assigned.append((offset, function_id, duration_ms, core, monitor))

    return assigned


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--archive", type=Path, required=True)
    parser.add_argument("--sample-size", type=int, default=50)
    parser.add_argument("--minute", type=int, default=541)
    parser.add_argument("--minute-count", type=int, default=1)
    parser.add_argument("--arrival-start-ms", type=int, default=0)
    parser.add_argument("--arrival-window-ms", type=int, default=60000)
    parser.add_argument("--cores", type=int, required=True)
    parser.add_argument("--monitors", type=int, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.cores < 1 or args.monitors < 1:
        raise ValueError("cores and monitors must be positive")
    if args.minute_count < 1:
        raise ValueError("minute count must be positive")
    if args.arrival_start_ms < 0 or args.arrival_window_ms < 1:
        raise ValueError("arrival start and window must be positive")
    if args.arrival_start_ms + args.arrival_window_ms > 60000:
        raise ValueError("arrival window must fit within one minute")

    member = f"sampled_150/{args.sample_size}/invocations.csv"
    with tarfile.open(args.archive, "r:gz") as archive:
        source = archive.extractfile(member)
        if source is None:
            raise ValueError(f"missing {member}")
        rows = list(csv.DictReader(io.TextIOWrapper(source)))
        durations_source = archive.extractfile(
            f"sampled_150/{args.sample_size}/durations.csv")
        if durations_source is None:
            raise ValueError("missing durations.csv")
        durations = {
            function_key(row): float(row["Average"])
            for row in csv.DictReader(io.TextIOWrapper(durations_source))
        }

    minutes = range(args.minute, args.minute + args.minute_count)
    for minute in minutes:
        if str(minute) not in rows[0]:
            raise ValueError(f"minute {minute} is absent from trace")

    randomizer = random.Random(20261209)
    events = []
    active_ids = set()
    for function_id, row in enumerate(rows):
        duration_ms = max(1, round(durations[function_key(row)]))
        for minute in minutes:
            count = int(row[str(minute)])
            if count:
                active_ids.add(function_id)
            for _ in range(count):
                offset_ns = ((minute - args.minute) * 60_000_000_000 +
                             args.arrival_start_ms * 1_000_000 +
                             randomizer.randrange(
                                 args.arrival_window_ms * 1_000_000))
                events.append((offset_ns, function_id, duration_ms))
    events.sort()
    assigned = assign_monitors(events, args.cores, args.monitors)

    lines = [
        f"/* Generated from InVitro {member}; arrivals {args.arrival_start_ms}.."
        f"{args.arrival_start_ms + args.arrival_window_ms} ms. */",
        "#pragma once",
        "#include <stdint.h>",
        f"#define TRACE_WINDOW_MS {args.minute_count * 60000}U",
        "typedef struct { uint64_t offset_ns; uint32_t duration_ms; uint16_t function_id; uint8_t issuer_core; uint8_t monitor; } trace_event_t;",
        f"#define TRACE_EVENT_COUNT {len(events)}U",
        f"#define TRACE_FUNCTION_COUNT {len(active_ids)}U",
        "static const trace_event_t trace_events[TRACE_EVENT_COUNT] = {",
    ]
    lines += [f"    {{{offset}ULL, {duration_ms}U, {function_id}, {core}, {monitor}}},"
              for offset, function_id, duration_ms, core, monitor in assigned]
    lines.append("};")
    args.output.write_text("\n".join(lines) + "\n")
    print(f"sample={args.sample_size} minute={args.minute} "
          f"minute_count={args.minute_count} "
          f"arrival_window_ms={args.arrival_window_ms} "
          f"events={len(events)} functions={len(active_ids)} "
          f"compute_seconds={sum(duration for _, _, duration in events) / 1000:.3f}")
    for core in range(args.cores):
        count = sum(event[3] == core for event in assigned)
        work_ms = sum(event[2] for event in assigned if event[3] == core)
        print(f"issuer={core} requests={count} work_seconds={work_ms / 1000:.3f}")


if __name__ == "__main__":
    main()
