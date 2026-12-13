# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

"""One passive Monitor with small, medium, and large Protocons on CPU 0."""

import argparse
import importlib
import shutil
import struct
import sys
from pathlib import Path
from runpy import run_path

from sdfgen import DeviceTree, LionsOs, Sddf, SystemDescription

from infra.engine import CarrelsContainerEngine
from infra.vspace import VSpace


SDF = SystemDescription
PD = SDF.ProtectionDomain
MR = SDF.MemoryRegion
MAP = SDF.Map
IoPort = SDF.IoPort
IrqIoapic = SDF.IrqIoapic

# Keep the order in sync with the issuer's expected Protocon IDs.
PROTOCON_HEAPS = {
    "small": 0x1000,
    "medium": 0x20000,
    "large": 0x100000,
}
MONITOR_TOPOLOGY_MAGIC = 0x4350544F


def device_node(dtb, path):
    if dtb is None:
        return None

    node = dtb.node(path)
    assert node is not None
    return node


def create_timer(sdf, board, dtb):
    driver = PD("timer_driver", "timer_driver.elf", priority=254, cpu=0)
    node = device_node(dtb, board.timer)
    timer = Sddf.Timer(sdf, node, driver)

    if board.arch == SDF.Arch.X86_64:
        registers = MR(sdf, "hpet_regs", 0x1000, paddr=0xFED00000)
        sdf.add_mr(registers)
        driver.add_map(MAP(registers, 0x50000000, "rw", cached=False))
        irq = IrqIoapic(
            ioapic_id=0, pin=2, vector=107, id=0,
            trigger=IrqIoapic.Trigger.EDGE,
        )
        driver.add_irq(irq)

    sdf.add_pd(driver)
    return timer


def create_serial(sdf, board, dtb):
    driver = PD("serial_driver", "serial_driver.elf", priority=100, cpu=0)
    virt_tx = PD("serial_virt_tx", "serial_virt_tx.elf", priority=99, cpu=0)
    node = device_node(dtb, board.serial)
    serial = Sddf.Serial(sdf, node, driver, virt_tx)

    if board.arch == SDF.Arch.X86_64:
        driver.add_ioport(IoPort(0x3F8, 8, 0))
        driver.add_irq(IrqIoapic(ioapic_id=0, pin=4, vector=0, id=1))

    sdf.add_pd(driver)
    sdf.add_pd(virt_tx)
    return serial


def create_protocons(engine, application_tiers):
    protocons = []
    for index, (tier, heap_size) in enumerate(PROTOCON_HEAPS.items()):
        protocon = PD(
            f"protocon{index}", priority=53, cpu=0,
            stack_size=0x10000, template=True, sym_emit=True,
            allow_delegation=True,
        )
        image_size, program_size = application_tiers[tier]
        engine.add_client(
            protocon, image_size=image_size,
            program_size=program_size, heap_size=heap_size,
        )
        protocons.append(protocon)

    return protocons


def create_monitor_filesystem(sdf, monitor):
    server = PD(
        "monitor0_fs", "monitor0_fs.elf", priority=96, cpu=0,
        stack_size=0x20000,
    )
    filesystem = LionsOs.FileSystem.Ram(sdf, server, monitor)
    sdf.add_pd(server)
    return filesystem


def write_monitor_configs(engine, output, capacity):
    engine.serialise_pd_memory_config(str(output), capacity)
    requester_config = engine.serialise_requester_config(str(output))
    requester_config.rename(output / "monitor_requesters0.data")

    # All three Protocons belong to the single Monitor on CPU 0.
    cores = [0] * capacity
    topology = struct.pack(
        f"<III{capacity}B", MONITOR_TOPOLOGY_MAGIC,
        len(PROTOCON_HEAPS), 1, *cores,
    )
    (output / "monitor_topology0.data").write_bytes(topology)


def serialise_services(sdf, serial, timer, filesystem, output):
    assert filesystem.connect()
    assert filesystem.serialise_config(str(output))
    assert serial.connect()
    assert serial.serialise_config(str(output))
    assert timer.connect()
    assert timer.serialise_config(str(output))
    assert sdf.gensvc(str(output))


def generate(args, board, dtb):
    output = Path(args.output)
    layout_txlo = VSpace.load(args.vm_layout, "libtrustedlo_vm_layout")
    layout_monitor = VSpace.load(args.monitor_vm_layout, "monitor_vm_layout")
    application_tiers = run_path(args.vm_layout)["APPLICATION_TIERS"]
    sdf = SDF(board.arch, board.paddr_top)

    monitor = PD(
        "container_monitor0", "monitor0.elf", priority=64, cpu=0,
        passive=True, fpu=args.monitor_fpu, stack_size=0x10000, delegatee=True,
    )
    issuer = PD(
        "benchmark_issuer0", "benchmark_issuer0.elf", priority=53, cpu=0,
        stack_size=0x10000,
    )
    payload = MR(sdf, "benchmark_payload", layout_txlo.size("CONTAINER_IMAGE"))
    barrier = MR(sdf, "benchmark_barrier", 0x1000)
    sdf.add_pd(monitor)
    sdf.add_pd(issuer)
    sdf.add_mr(payload)
    sdf.add_mr(barrier)
    issuer.add_map(MAP(barrier, 0x0C000000, "rw", cached=True))

    max_requesters = 8 if board.arch == SDF.Arch.X86_64 else 4
    capacity = 32 if board.arch == SDF.Arch.X86_64 else 16

    engine = CarrelsContainerEngine(
        sdf=sdf, engine=monitor, orchestrator=issuer,
        layout_txlo=layout_txlo, layout_monitor=layout_monitor,
        cid_limit=len(PROTOCON_HEAPS), uk_heap_size=0x1000,
        max_requesters=max_requesters,
    )
    engine.setup_boot_regions()
    engine.connect_orchestrator(application_mr=payload)
    protocons = create_protocons(engine, application_tiers)

    timer = create_timer(sdf, board, dtb)
    serial = create_serial(sdf, board, dtb)
    filesystem = create_monitor_filesystem(sdf, monitor)

    for client in (monitor, issuer):
        serial.add_client(client)

    timer.add_client(issuer)

    for protocon in protocons:
        serial.add_client(protocon, optional=True)
        timer.add_client(protocon, optional=True)

    serial.add_client(filesystem.fs_pd)
    timer.add_client(filesystem.fs_pd)
    serialise_services(sdf, serial, timer, filesystem, output)

    shutil.copyfile("ramfs_server.elf", "monitor0_fs.elf")
    write_monitor_configs(engine, output, capacity)
    (output / args.sdf).write_text(sdf.render())


def main():
    base_parser = argparse.ArgumentParser(add_help=False)
    base_parser.add_argument("--sddf", required=True)
    base_args, _ = base_parser.parse_known_args()
    sys.path.insert(0, str(Path(base_args.sddf).resolve() / "tools" / "meta"))
    boards = importlib.import_module("board").BOARDS
    sddf = Sddf(base_args.sddf)

    parser = argparse.ArgumentParser(parents=[base_parser])
    parser.add_argument("--board", required=True, choices=[b.name for b in boards])
    parser.add_argument("--dtb")
    parser.add_argument("--output", required=True)
    parser.add_argument("--sdf", required=True)
    parser.add_argument("--objcopy", required=True)
    parser.add_argument("--vm-layout", required=True)
    parser.add_argument("--monitor-vm-layout", required=True)
    parser.add_argument("--monitor-fpu", action="store_true")
    args = parser.parse_args()

    board = next(b for b in boards if b.name == args.board)
    dtb = None
    if board.arch != SDF.Arch.X86_64:
        if args.dtb is None:
            parser.error("--dtb is required for non-x86 boards")

        dtb = DeviceTree(Path(args.dtb).read_bytes())

    generate(args, board, dtb)


if __name__ == "__main__":
    main()
