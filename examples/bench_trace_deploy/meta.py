# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

"""Generate one issuer and 32 independent Monitors per CPU."""

import argparse
import importlib
import shutil
import struct
import sys
from pathlib import Path
from runpy import run_path

from sdfgen import LionsOs, Sddf, SystemDescription
from infra.engine import CarrelsContainerEngine
from infra.vspace import VSpace

SDF = SystemDescription
PD = SDF.ProtectionDomain
MR = SDF.MemoryRegion
MAP = SDF.Map
Channel = SDF.Channel
IoPort = SDF.IoPort
IrqIoapic = SDF.IrqIoapic

MONITORS = 32
PROTOCONS_PER_MONITOR = 32
MONITOR_TOPOLOGY_MAGIC = 0x4350544F
REQUESTER_CONFIG_MAGIC = 0x43505251
REQUESTER_PAYLOAD_BASE = 0x61000000
MAX_REQUESTERS = 8
WORKLOAD_CONFIG_BASE = 0x0D000000


def create_serial(sdf, board, node, cpu):
    suffix = "" if cpu == 0 else str(cpu)
    driver = PD(f"serial_driver{suffix}", f"serial_driver{suffix}.elf",
                priority=100, cpu=cpu)
    virt_tx = PD(f"serial_virt_tx{suffix}", f"serial_virt_tx{suffix}.elf",
                 priority=99, cpu=cpu)
    serial = Sddf.Serial(sdf, node, driver, virt_tx)

    if board.arch == SDF.Arch.X86_64 and cpu == 0:
        driver.add_ioport(IoPort(0x3F8, 8, 0))
        driver.add_irq(IrqIoapic(ioapic_id=0, pin=4, vector=0, id=1))

    sdf.add_pd(driver)
    sdf.add_pd(virt_tx)
    return serial


def create_timer(sdf, board, node, cpu):
    suffix = "" if cpu == 0 else str(cpu)
    driver = PD(f"timer_driver{suffix}", f"timer_driver{suffix}.elf",
                priority=254, cpu=cpu)
    timer = Sddf.Timer(sdf, node, driver)

    if board.arch == SDF.Arch.X86_64 and cpu == 0:
        registers = MR(sdf, f"hpet_regs{suffix}", 0x1000, paddr=0xFED00000)
        sdf.add_mr(registers)
        driver.add_map(MAP(registers, 0x50000000, "rw", cached=False))
        driver.add_irq(IrqIoapic(ioapic_id=0, pin=2, vector=107, id=0,
                                 trigger=IrqIoapic.Trigger.EDGE))

    sdf.add_pd(driver)
    return timer


def write_monitor_config(output, index, cpu, payload_size, core_count):
    topology = struct.pack("<III32B", MONITOR_TOPOLOGY_MAGIC,
                           PROTOCONS_PER_MONITOR, core_count, *([cpu] * 32))
    requesters = [REQUESTER_PAYLOAD_BASE, payload_size]
    requesters.extend([0, 0] * (MAX_REQUESTERS - 1))
    requester_config = struct.pack("<II16Q", REQUESTER_CONFIG_MAGIC,
                                   1, *requesters)
    (output / f"monitor_topology{index}.data").write_bytes(topology)
    (output / f"monitor_requesters{index}.data").write_bytes(requester_config)


def generate(args, board, layout_txlo, layout_monitor):
    output = Path(args.output)
    image_size, program_size = run_path(args.vm_layout)["APPLICATION_TIERS"]["small"]
    sdf = SDF(board.arch, board.paddr_top)
    finish_barrier = MR(sdf, "benchmark_finish_barrier", 0x200000)
    sdf.add_mr(finish_barrier)
    physical_serial = None
    physical_timer = None
    for cpu in range(args.cores):
        suffix = "" if cpu == 0 else str(cpu)
        issuer = PD(f"benchmark_issuer{suffix}",
                    f"benchmark_issuer{suffix}.elf", priority=53,
                    cpu=cpu, stack_size=0x10000)
        relay = PD(f"completion_relay{suffix}",
                   f"completion_relay{suffix}.elf", priority=60,
                   cpu=cpu, stack_size=0x4000)
        sdf.add_pd(issuer)
        sdf.add_pd(relay)
        issuer.add_map(MAP(finish_barrier, 0x0C000000, "rw", cached=True))

        serial = create_serial(sdf, board, None, cpu)
        timer = create_timer(sdf, board, None, cpu)
        if cpu == 0:
            physical_serial = serial
            physical_timer = timer

        physical_serial.add_client(issuer)
        physical_timer.add_client(issuer)

        for local_index in range(args.monitors):
            index = cpu * args.monitors + local_index
            workload_config = MR(sdf, f"workload_config{index}", 0x1000)
            sdf.add_mr(workload_config)
            issuer.add_map(MAP(workload_config,
                               WORKLOAD_CONFIG_BASE + local_index * 0x1000,
                               "rw", cached=True))
            monitor = PD(f"container_monitor{index}", f"monitor{index}.elf",
                         priority=64, cpu=cpu, passive=True, fpu=False,
                         stack_size=0x10000, delegatee=True)
            sdf.add_pd(monitor)
            engine = CarrelsContainerEngine(
                sdf, monitor, issuer, layout_txlo, layout_monitor,
                PROTOCONS_PER_MONITOR, 0x1000, MAX_REQUESTERS)
            engine.setup_boot_regions()
            payload = MR(sdf, f"benchmark_payload{index}", image_size)
            sdf.add_mr(payload)
            engine.connect_orchestrator(
                application_mr=payload,
                ppc_requester_channel=local_index,
                completion_requester=relay,
                completion_requester_channel=local_index,
                requester_payload_vaddr=0x100000000 + local_index * 0x800000)

            for child in range(PROTOCONS_PER_MONITOR):
                pc_id = index * PROTOCONS_PER_MONITOR + child
                pc = PD(f"protocon{pc_id}", priority=53, cpu=cpu,
                        stack_size=0x10000, template=True, sym_emit=True,
                        allow_delegation=True)
                pc.add_map(MAP(workload_config, WORKLOAD_CONFIG_BASE,
                               "rw", cached=True))
                engine.add_client(pc, image_size=image_size,
                                  program_size=program_size)
            engine.serialise_pd_memory_config(str(output), 32)

            server = PD(f"monitor{index}_fs", f"monitor{index}_fs.elf",
                        priority=96, cpu=cpu, stack_size=0x20000)
            filesystem = LionsOs.FileSystem.Ram(sdf, server, monitor)
            sdf.add_pd(server)
            serial.add_client(server)
            timer.add_client(server)
            assert filesystem.connect()
            assert filesystem.serialise_config(str(output))
            write_monitor_config(output, index, cpu, payload.size, args.cores)

        sdf.add_channel(Channel(relay, issuer, a_id=32, b_id=32))
        if cpu != 0:
            assert serial.connect()
            assert serial.serialise_config(str(output))
            assert timer.connect()
            assert timer.serialise_config(str(output))

    assert physical_serial.connect()
    assert physical_serial.serialise_config(str(output))
    assert physical_timer.connect()
    assert physical_timer.serialise_config(str(output))
    assert sdf.gensvc(str(output))

    for index in range(args.monitors * args.cores):
        shutil.copyfile("ramfs_server.elf", f"monitor{index}_fs.elf")

    (output / args.sdf).write_text(sdf.render())


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--sddf", required=True)
    parser.add_argument("--board", required=True)
    parser.add_argument("--output", required=True)
    parser.add_argument("--sdf", required=True)
    parser.add_argument("--vm-layout", required=True)
    parser.add_argument("--monitor-vm-layout", required=True)
    parser.add_argument("--monitors", type=int, default=MONITORS)
    parser.add_argument("--cores", type=int, default=1)
    parser.add_argument("--load-profile", type=int, choices=(0, 1), default=0)
    args = parser.parse_args()

    if not 1 <= args.monitors <= MONITORS:
        parser.error("--monitors must be between 1 and 32")

    if not 1 <= args.cores <= 6:
        parser.error("--cores must be between 1 and 4")

    sys.path.insert(0, str(Path(args.sddf).resolve() / "tools" / "meta"))
    boards = importlib.import_module("board").BOARDS
    board = next(item for item in boards if item.name == args.board)
    layout_txlo = VSpace.load(args.vm_layout, "libtrustedlo_vm_layout")
    layout_monitor = VSpace.load(args.monitor_vm_layout, "monitor_vm_layout")
    generate(args, board, layout_txlo, layout_monitor)


if __name__ == "__main__":
    main()
