# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

"""One issuer per core, with independent Monitor/payload/Protocon groups."""

import argparse
import importlib
import shutil
import struct
import sys
from dataclasses import dataclass
from pathlib import Path
from runpy import run_path

from sdfgen import LionsOs, Sddf, SystemDescription
from infra.engine import CarrelsContainerEngine
from infra.vspace import VSpace

SDF = SystemDescription
PD = SDF.ProtectionDomain
MR = SDF.MemoryRegion
MAP = SDF.Map

MAX_MONITORS = 32
PROTOCONS_PER_MONITOR = 32
MONITOR_TOPOLOGY_MAGIC = 0x4350544F
MAX_REQUESTERS = 8
PAYLOAD_VADDR = 0x100000000
PAYLOAD_STRIDE = 0x800000
RESULTS_VADDR = 0x0C000000
COMPLETION_CHANNEL = 32


@dataclass
class Core:
    index: int
    issuer: PD
    relay: PD
    serial: Sddf.Serial
    timer: Sddf.Timer


@dataclass
class Layouts:
    loader: VSpace
    monitor: VSpace
    image_size: int
    program_size: int


def device_name(name, cpu):
    # Core 0 uses the board driver binaries; later cores use local dummy services.
    return name if cpu == 0 else f"{name}{cpu}"


def create_serial(sdf, cpu):
    driver_name = device_name("serial_driver", cpu)
    virt_name = device_name("serial_virt_tx", cpu)
    driver = PD(driver_name, f"{driver_name}.elf", priority=100, cpu=cpu)
    virt_tx = PD(virt_name, f"{virt_name}.elf", priority=99, cpu=cpu)
    serial = Sddf.Serial(sdf, None, driver, virt_tx)

    if cpu == 0:
        driver.add_ioport(SDF.IoPort(0x3F8, 8, 0))
        driver.add_irq(SDF.IrqIoapic(ioapic_id=0, pin=4, vector=0, id=1))

    sdf.add_pd(driver)
    sdf.add_pd(virt_tx)
    return serial


def create_timer(sdf, cpu):
    name = device_name("timer_driver", cpu)
    driver = PD(name, f"{name}.elf", priority=254, cpu=cpu)
    timer = Sddf.Timer(sdf, None, driver)

    if cpu == 0:
        registers = MR(sdf, "hpet_regs", 0x1000, paddr=0xFED00000)
        sdf.add_mr(registers)
        driver.add_map(MAP(registers, 0x50000000, "rw", cached=False))
        irq = SDF.IrqIoapic(
            ioapic_id=0, pin=2, vector=107, id=0,
            trigger=SDF.IrqIoapic.Trigger.EDGE,
        )
        driver.add_irq(irq)

    sdf.add_pd(driver)
    return timer


def create_core(sdf, cpu, shared_results):
    issuer = PD(
        f"benchmark_issuer{cpu}", f"benchmark_issuer{cpu}.elf",
        priority=53, cpu=cpu, stack_size=0x10000,
    )
    relay = PD(
        f"completion_relay{cpu}", f"completion_relay{cpu}.elf",
        priority=60, cpu=cpu, stack_size=0x4000,
    )
    sdf.add_pd(issuer)
    sdf.add_pd(relay)
    issuer.add_map(MAP(shared_results, RESULTS_VADDR, "rw", cached=True))
    serial = create_serial(sdf, cpu)
    timer = create_timer(sdf, cpu)
    return Core(cpu, issuer, relay, serial, timer)


def write_monitor_configs(engine, output, index, cpu, core_count):
    engine.serialise_pd_memory_config(str(output), PROTOCONS_PER_MONITOR)
    requesters = engine.serialise_requester_config(str(output))
    requesters.rename(output / f"monitor_requesters{index}.data")
    cores = [cpu] * PROTOCONS_PER_MONITOR
    topology = struct.pack(
        f"<III{PROTOCONS_PER_MONITOR}B", MONITOR_TOPOLOGY_MAGIC,
        PROTOCONS_PER_MONITOR, core_count, *cores,
    )
    (output / f"monitor_topology{index}.data").write_bytes(topology)


def create_monitor(sdf, args, layouts, core, local_index):
    index = core.index * args.monitors + local_index
    monitor = PD(
        f"container_monitor{index}", f"monitor{index}.elf", priority=64,
        cpu=core.index, passive=True, fpu=False, stack_size=0x10000, delegatee=True,
    )
    sdf.add_pd(monitor)
    engine = CarrelsContainerEngine(
        sdf=sdf, engine=monitor, orchestrator=core.issuer,
        layout_txlo=layouts.loader, layout_monitor=layouts.monitor,
        cid_limit=PROTOCONS_PER_MONITOR, uk_heap_size=0x1000,
        max_requesters=MAX_REQUESTERS,
    )
    engine.setup_boot_regions()
    payload = MR(sdf, f"benchmark_payload{index}", layouts.image_size)
    sdf.add_mr(payload)
    requester_vaddr = PAYLOAD_VADDR + local_index * PAYLOAD_STRIDE
    engine.connect_orchestrator(
        application_mr=payload, ppc_requester_channel=local_index,
        completion_requester=core.relay, completion_requester_channel=local_index,
        requester_payload_vaddr=requester_vaddr,
    )

    for child in range(PROTOCONS_PER_MONITOR):
        pc_id = index * PROTOCONS_PER_MONITOR + child
        protocon = PD(
            f"protocon{pc_id}", priority=53, cpu=core.index, stack_size=0x10000,
            template=True, sym_emit=True, allow_delegation=True,
        )
        engine.add_client(
            protocon, image_size=layouts.image_size, program_size=layouts.program_size,
        )

    server = PD(
        f"monitor{index}_fs", f"monitor{index}_fs.elf", priority=96,
        cpu=core.index, stack_size=0x20000,
    )
    filesystem = LionsOs.FileSystem.Ram(sdf, server, monitor)
    sdf.add_pd(server)
    core.serial.add_client(server)
    core.timer.add_client(server)
    assert filesystem.connect()
    assert filesystem.serialise_config(args.output)
    write_monitor_configs(engine, Path(args.output), index, core.index, args.cores)


def serialise_local_services(core, output):
    assert core.serial.connect()
    assert core.serial.serialise_config(str(output))
    if core.index != 0:
        # sDDF uses fixed filenames for these two driver configuration blobs.
        (output / "serial_driver_config.data").rename(
            output / f"serial_driver{core.index}_config.data",
        )
        (output / "serial_virt_tx.data").rename(
            output / f"serial_virt_tx{core.index}.data",
        )

    assert core.timer.connect()
    assert core.timer.serialise_config(str(output))


def generate(args, board, layouts):
    output = Path(args.output)
    sdf = SDF(board.arch, board.paddr_top)
    results_size = 0x100000 if args.mode == "load" else 0x1000
    shared_results = MR(sdf, "benchmark_results", results_size)
    sdf.add_mr(shared_results)
    cores = []
    for cpu in range(args.cores):
        core = create_core(sdf, cpu, shared_results)
        cores.append(core)
        # Issuers use the real timer and serial; only RAMFS uses dummy services.
        cores[0].serial.add_client(core.issuer)
        cores[0].timer.add_client(core.issuer)
        for monitor in range(args.monitors):
            create_monitor(sdf, args, layouts, core, monitor)

        completion = SDF.Channel(
            core.relay, core.issuer, a_id=COMPLETION_CHANNEL, b_id=COMPLETION_CHANNEL,
        )
        sdf.add_channel(completion)
        if cpu != 0:
            serialise_local_services(core, output)

    serialise_local_services(cores[0], output)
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
    parser.add_argument("--monitors", type=int, default=MAX_MONITORS)
    parser.add_argument("--cores", type=int, default=1)
    parser.add_argument("--mode", choices=("window", "load"), default="window")
    args = parser.parse_args()
    if not 1 <= args.monitors <= MAX_MONITORS:
        parser.error("--monitors must be between 1 and 32")

    if not 1 <= args.cores <= 4:
        parser.error("--cores must be between 1 and 4")

    sys.path.insert(0, str(Path(args.sddf).resolve() / "tools" / "meta"))
    boards = importlib.import_module("board").BOARDS
    board = next(item for item in boards if item.name == args.board)
    if board.arch != SDF.Arch.X86_64:
        parser.error("fanout requires an x86 board")

    loader = VSpace.load(args.vm_layout, "libtrustedlo_vm_layout")
    monitor = VSpace.load(args.monitor_vm_layout, "monitor_vm_layout")
    image_size, program_size = run_path(args.vm_layout)["APPLICATION_TIERS"]["small"]
    layouts = Layouts(loader, monitor, image_size, program_size)
    generate(args, board, layouts)


if __name__ == "__main__":
    main()
