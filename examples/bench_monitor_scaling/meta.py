# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

import argparse
import importlib
import shutil
import struct
import sys
from pathlib import Path
from typing import Optional

from sdfgen import DeviceTree, LionsOs, Sddf, SystemDescription

from engine import CarrelsContainerEngine
from vspace import VSpace


SDF = SystemDescription
PD = SDF.ProtectionDomain
MR = SDF.MemoryRegion
MAP = SDF.Map
Channel = SDF.Channel
IoPort = SDF.IoPort
IrqIoapic = SDF.IrqIoapic

PROTOCONS_PER_CORE = 4
# The native nop payload does not allocate from a Unikraft heap. Keep the
# required setvar mapping to one page so the benchmark measures Monitor
# scaling rather than exhausting the QEMU board's object memory.
PROTOCON_HEAP_SIZE = 0x1000
MONITOR_TOPOLOGY_MAGIC = 0x4350544F
REQUESTER_CONFIG_MAGIC = 0x43505251
RAMFS_GATE_MAGIC = 0x52465347
RAMFS_START_CHANNEL = 18
RAMFS_GATE_CHANNEL = 4
MONITOR_MAX_REQUESTERS = 4
REQUESTER_PAYLOAD_BASE = 0x07000000
REQUESTER_PAYLOAD_CAPACITY = 0x00800000
REQUESTER_REGION_STRIDE = 0x01800000


def add_pds(sdf: SDF, *pds: PD) -> None:
    for pd in pds:
        sdf.add_pd(pd)


def device_nodes(dtb: Optional[DeviceTree]):
    if dtb is None:
        return None, None, None

    serial = dtb.node(board.serial)
    timer = dtb.node(board.timer)
    ethernet = dtb.node(board.ethernet)
    assert serial is not None
    assert timer is not None
    assert ethernet is not None
    return serial, timer, ethernet


def create_timer(sdf: SDF, node):
    driver = PD("timer_driver", "timer_driver.elf", priority=254, cpu=0)
    system = Sddf.Timer(sdf, node, driver)

    if board.arch == SDF.Arch.X86_64:
        registers = MR(sdf, "hpet_regs", 0x1000, paddr=0xFED00000)
        sdf.add_mr(registers)
        driver.add_map(MAP(registers, 0x50000000, "rw", cached=False))
        driver.add_irq(IrqIoapic(ioapic_id=0, pin=2, vector=107, id=0,
                                 trigger=IrqIoapic.Trigger.EDGE))

    sdf.add_pd(driver)
    return system


def create_serial(sdf: SDF, node):
    driver = PD("serial_driver", "serial_driver.elf", priority=100, cpu=0)
    virt_tx = PD("serial_virt_tx", "serial_virt_tx.elf", priority=99, cpu=0)
    virt_rx = PD("serial_virt_rx", "serial_virt_rx.elf", priority=99, cpu=0)
    system = Sddf.Serial(sdf, node, driver, virt_tx, virt_rx=virt_rx)

    if board.arch == SDF.Arch.X86_64:
        driver.add_ioport(IoPort(0x3F8, 8, 0))
        driver.add_irq(IrqIoapic(ioapic_id=0, pin=4, vector=0, id=1))

    add_pds(sdf, driver, virt_tx, virt_rx)
    return system


def create_network(sdf: SDF, node, orchestrator: PD):
    driver = PD("ethernet_driver", "eth_driver.elf", priority=101, cpu=0,
                budget=100, period=400)

    if board.arch == SDF.Arch.X86_64:
        rings = MR(sdf, "hw_net_rings", 0x10000, paddr=0x7A000000)
        registers = MR(sdf, "virtio_net_regs", 0x4000, paddr=0xFE000000)
        sdf.add_mr(rings)
        sdf.add_mr(registers)
        driver.add_map(MAP(rings, 0x70000000, "rw"))
        driver.add_map(MAP(registers, 0x60000000, "rw", cached=False))
        driver.add_irq(IrqIoapic(ioapic_id=0, pin=11, vector=1, id=16))
        driver.add_ioport(IoPort(0xCF8, 4, 1))
        driver.add_ioport(IoPort(0xCFC, 4, 2))

    virt_tx = PD("net_virt_tx", "network_virt_tx.elf", priority=100,
                 cpu=0, budget=20000)
    virt_rx = PD("net_virt_rx", "network_virt_rx.elf", priority=99, cpu=0)
    vswitch = PD("net_vswitch", "network_vswitch.elf", priority=98, cpu=0)
    system = Sddf.Net(sdf, node, driver, virt_tx, virt_rx,
                      vswitch=vswitch, vswitch_orchestrator=orchestrator)
    add_pds(sdf, driver, virt_tx, virt_rx, vswitch)
    return system, virt_tx


def create_monitor(index: int, cpu: int, fpu: bool) -> PD:
    # Cross-core PPC to an x86 passive Monitor stalls with the current SDK.
    return PD(f"container_monitor{index}", f"monitor{index}.elf",
              priority=64, cpu=cpu, passive=board.arch != SDF.Arch.X86_64,
              fpu=fpu, stack_size=0x10000, delegatee=True)


def create_issuer(index: int) -> PD:
    return PD(f"benchmark_issuer{index}", f"benchmark_issuer{index}.elf",
              priority=53, cpu=index, stack_size=0x10000)


def create_protocons(protocon_count: int) -> list[PD]:
    return [
        PD(f"protocon{index}", priority=53,
           cpu=index // PROTOCONS_PER_CORE,
           stack_size=0x10000, template=True, sym_emit=True,
           allow_delegation=True)
        for index in range(protocon_count)
    ]


def create_engines(sdf: SDF, mode: str, monitors: list[PD],
                   issuers: list[PD], protocons: list[PD], payload: MR,
                   core_count: int):
    engines = []

    if mode == "centralised":
        engine = CarrelsContainerEngine(
            sdf, monitors[0], issuers[0], layout_txlo, layout_monitor,
            len(protocons), PROTOCON_HEAP_SIZE)
        engine.setup_boot_regions()
        for index, issuer in enumerate(issuers):
            engine.connect_orchestrator(index, issuer, payload)
        for protocon in protocons:
            engine.add_client(protocon)
        engines.append(engine)
    else:
        for index in range(core_count):
            engine = CarrelsContainerEngine(
                sdf, monitors[index], issuers[index], layout_txlo,
                layout_monitor, PROTOCONS_PER_CORE, PROTOCON_HEAP_SIZE)
            engine.setup_boot_regions()
            engine.connect_orchestrator(application_mr=payload)
            first = index * PROTOCONS_PER_CORE
            for protocon in protocons[first:first + PROTOCONS_PER_CORE]:
                engine.add_client(protocon)
            engines.append(engine)

    return engines


def create_ramfs(sdf: SDF, clients: list[PD], prefix: str,
                 priorities: list[int], cpus: list[int]):
    filesystems = []

    backends = zip(clients, priorities, cpus, strict=True)
    for index, (client, priority, cpu) in enumerate(backends):
        server = PD(f"{prefix}{index}_fs", f"{prefix}{index}_fs.elf",
                    priority=priority, cpu=cpu,
                    stack_size=0x20000)
        filesystem = LionsOs.FileSystem.Ram(sdf, server, client)
        sdf.add_pd(server)
        filesystems.append(filesystem)

    return filesystems


def connect_network_clients(sdf: SDF, network, protocons: list[PD]):
    copiers = []

    for index, protocon in enumerate(protocons):
        copier = PD(f"protocon{index}_net_copier", f"network_copy{index}.elf",
                    priority=97, cpu=index // PROTOCONS_PER_CORE, budget=20000)
        network.add_client_with_copier(protocon, copier,
                                       vswitch=True, optional=True)
        sdf.add_pd(copier)
        copiers.append(copier)

    return copiers


def write_topology(output_dir: str, mode: str, monitor_count: int,
                   protocon_count: int, core_count: int) -> None:
    output = Path(output_dir)

    for monitor in range(monitor_count):
        if mode == "centralised":
            cores = [index // PROTOCONS_PER_CORE
                     for index in range(protocon_count)]
        else:
            cores = [monitor] * PROTOCONS_PER_CORE
        cores.extend([0] * (16 - len(cores)))
        data = struct.pack("<III16B", MONITOR_TOPOLOGY_MAGIC,
                           protocon_count if mode == "centralised"
                           else PROTOCONS_PER_CORE, core_count, *cores)
        Path(output, f"monitor_topology{monitor}.data").write_bytes(data)


def write_ramfs_gate_configs(output_dir: str, mode: str,
                             monitor_count: int) -> None:
    output = Path(output_dir)

    if mode == "distributed":
        gate_config = struct.pack("<II", RAMFS_GATE_MAGIC, RAMFS_GATE_CHANNEL)
        for monitor in range(monitor_count - 1):
            Path(output, f"monitor{monitor}_fs_start.data").write_bytes(gate_config)


def write_requester_configs(output_dir: str, mode: str,
                            monitor_count: int, core_count: int) -> None:
    output = Path(output_dir)

    for monitor in range(monitor_count):
        requester_count = core_count if mode == "centralised" else 1
        requesters = []
        for requester in range(MONITOR_MAX_REQUESTERS):
            if requester < requester_count:
                payload_start = (REQUESTER_PAYLOAD_BASE +
                                 requester * REQUESTER_REGION_STRIDE)
                requesters.extend((payload_start, REQUESTER_PAYLOAD_CAPACITY))
            else:
                requesters.extend((0, 0))

        data = struct.pack("<II8Q", REQUESTER_CONFIG_MAGIC,
                           requester_count, *requesters)
        Path(output, f"monitor_requesters{monitor}.data").write_bytes(data)


def generate(sdf_path: str, output_dir: str, dtb: Optional[DeviceTree],
             mode: str, core_count: int, protocons_per_core: int,
             monitor_fpu: bool):
    global PROTOCONS_PER_CORE
    PROTOCONS_PER_CORE = protocons_per_core

    serial_node, timer_node, ethernet_node = device_nodes(dtb)
    sdf = SDF(board.arch, board.paddr_top)
    protocon_count = core_count * PROTOCONS_PER_CORE
    monitor_count = 1 if mode == "centralised" else core_count
    monitors = [create_monitor(index, index if monitor_count > 1 else 0,
                               monitor_fpu)
                for index in range(monitor_count)]
    issuers = [create_issuer(index) for index in range(core_count)]
    protocons = create_protocons(protocon_count)
    payload = MR(sdf, "benchmark_payload", 0x800000)
    barrier = MR(sdf, "benchmark_barrier", 0x1000)

    add_pds(sdf, *monitors, *issuers)
    sdf.add_mr(payload)
    sdf.add_mr(barrier)
    for issuer in issuers:
        issuer.add_map(MAP(barrier, 0x0C000000, "rw", cached=True))

    create_engines(sdf, mode, monitors, issuers, protocons, payload, core_count)

    timer = create_timer(sdf, timer_node)
    serial = create_serial(sdf, serial_node)
    network, network_tx = create_network(sdf, ethernet_node, monitors[0])
    copiers = connect_network_clients(sdf, network, protocons)

    # Keep each Monitor and its filesystem backend on the same core. Storage
    # traffic is therefore local in both the cold-cache and measured paths.
    monitor_cpus = [index if monitor_count > 1 else 0
                    for index in range(monitor_count)]
    monitor_priorities = [96 + index for index in range(monitor_count)]
    monitor_fs = create_ramfs(sdf, monitors, "monitor",
                              monitor_priorities, monitor_cpus)
    # The benchmark-specific RAMFS gate serialises expensive Unikraft boot.
    # Once an issuer observes that its Monitor is ready, it releases the
    # preceding Monitor's filesystem. This benchmark policy stays in the
    # application rather than the generic Monitor or RAMFS implementation.
    if mode == "distributed":
        for index in range(1, monitor_count):
            sdf.add_channel(Channel(issuers[index], monitor_fs[index - 1].fs_pd,
                                    a_id=RAMFS_START_CHANNEL,
                                    b_id=RAMFS_GATE_CHANNEL))
    for client in [*monitors, *issuers]:
        serial.add_client(client)
    for issuer in issuers:
        timer.add_client(issuer)
    for protocon in protocons:
        serial.add_client(protocon, optional=True)
        timer.add_client(protocon, optional=True)

    for filesystem in monitor_fs:
        serial.add_client(filesystem.fs_pd)
        timer.add_client(filesystem.fs_pd)
        assert filesystem.connect()
        assert filesystem.serialise_config(output_dir)

    assert serial.connect()
    assert serial.serialise_config(output_dir)
    assert timer.connect()
    assert timer.serialise_config(output_dir)
    assert network.connect()
    for protocon in protocons:
        network.add_acl_rule(protocon, network_tx, True, True)
    assert network.serialise_config(output_dir)
    assert sdf.gensvc(output_dir)

    shutil.copyfile("ramfs_server.elf", "monitor0_fs.elf")
    for index in range(1, monitor_count):
        shutil.copyfile("ramfs_server.elf", f"monitor{index}_fs.elf")
    for index, _ in enumerate(copiers):
        shutil.copyfile("network_copy.elf", f"network_copy{index}.elf")

    write_topology(output_dir, mode, monitor_count, protocon_count, core_count)
    write_ramfs_gate_configs(output_dir, mode, monitor_count)
    write_requester_configs(output_dir, mode, monitor_count, core_count)
    Path(output_dir, sdf_path).write_text(sdf.render())


def load_boards(sddf_root: str):
    sys.path.insert(0, str(Path(sddf_root).resolve() / "tools" / "meta"))
    return getattr(importlib.import_module("board"), "BOARDS")


if __name__ == "__main__":
    base_parser = argparse.ArgumentParser(add_help=False)
    base_parser.add_argument("--sddf", required=True)
    base_args, _ = base_parser.parse_known_args()
    sddf = Sddf(base_args.sddf)
    boards = load_boards(base_args.sddf)

    parser = argparse.ArgumentParser(parents=[base_parser])
    parser.add_argument("--board", required=True,
                        choices=[item.name for item in boards])
    parser.add_argument("--dtb")
    parser.add_argument("--output", required=True)
    parser.add_argument("--sdf", required=True)
    parser.add_argument("--objcopy", required=True)
    parser.add_argument("--vm-layout", required=True)
    parser.add_argument("--monitor-vm-layout", required=True)
    parser.add_argument("--mode", required=True,
                        choices=("centralised", "distributed"))
    parser.add_argument("--cores", required=True, type=int, choices=range(1, 5))
    parser.add_argument("--protocons-per-core", type=int, default=4)
    parser.add_argument("--monitor-fpu", action="store_true")
    args = parser.parse_args()

    board = next(item for item in boards if item.name == args.board)
    layout_txlo = VSpace.load(args.vm_layout, "libtrustedlo_vm_layout")
    layout_monitor = VSpace.load(args.monitor_vm_layout, "monitor_vm_layout")

    dtb = None
    if board.arch != SDF.Arch.X86_64:
        if args.dtb is None:
            parser.error("--dtb is required for non-x86 boards")
        dtb = DeviceTree(Path(args.dtb).read_bytes())

    generate(args.sdf, args.output, dtb, args.mode, args.cores,
             args.protocons_per_core, args.monitor_fpu)
