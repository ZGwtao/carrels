# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

import argparse

from board import BOARDS
from sdfgen import DeviceTree, Sddf, SystemDescription, Vmm


SDF = SystemDescription
PD = SDF.ProtectionDomain
VM = SDF.VirtualMachine
MR = SDF.MemoryRegion
MAP = SDF.Map

GUEST_CONSOLE = "virtio-console@130000"
GUEST_NETWORK = "virtio-net@160000"


def add_pds(sdf, *pds):
    for pd in pds:
        sdf.add_pd(pd)


def create_serial(sdf, platform_dtb, guest_dtb, client):
    driver = PD("serial_driver", "serial_driver.elf", priority=200)
    virt_tx = PD("serial_virt_tx", "serial_virt_tx.elf", priority=199)
    virt_rx = PD("serial_virt_rx", "serial_virt_rx.elf", priority=199)

    serial_node = platform_dtb.node(board.serial)
    guest_node = guest_dtb.node(GUEST_CONSOLE)
    assert serial_node is not None
    assert guest_node is not None

    serial = Sddf.Serial(sdf, serial_node, driver, virt_tx,
                         virt_rx=virt_rx, enable_color=False)
    assert client.add_virtio_mmio_console(guest_node, serial)
    add_pds(sdf, driver, virt_tx, virt_rx)

    return serial


def create_network(sdf, platform_dtb, guest_dtb, client):
    driver = PD("eth_driver", "eth_driver.elf", priority=101,
                budget=100, period=400)
    virt_tx = PD("net_virt_tx", "network_virt_tx.elf", priority=100,
                 budget=20000)
    virt_rx = PD("net_virt_rx", "network_virt_rx.elf", priority=99)
    copier = PD("guest_net_copier", "network_copy.elf", priority=98,
                budget=20000)

    net_node = platform_dtb.node(board.ethernet)
    guest_node = guest_dtb.node(GUEST_NETWORK)
    assert net_node is not None
    assert guest_node is not None

    network = Sddf.Net(sdf, net_node, driver, virt_tx, virt_rx)
    client.add_virtio_mmio_net(guest_node, network,
                               copier=copier, vswitch=False)
    add_pds(sdf, driver, virt_tx, virt_rx, copier)

    return network


def create_timer(sdf, platform_dtb, client):
    driver = PD("timer_driver", "timer_driver.elf", priority=210)
    timer_node = platform_dtb.node(board.timer)
    assert timer_node is not None

    timer = Sddf.Timer(sdf, timer_node, driver)
    timer.add_client(client)
    sdf.add_pd(driver)

    return timer


def generate(output_dir, sdf_name, platform_dtb, guest_dtb,
             guest_ram_size, snapshot_vaddr):
    sdf = SDF(board.arch, board.paddr_top)

    vmm = PD("BENCH_VMM", "vmm.elf", priority=100, stack_size=0x4000)
    vm = VM("unikraft_guest", [VM.Vcpu(id=0)])
    client = Vmm(sdf, vmm, vm, guest_dtb)
    sdf.add_pd(vmm)

    serial = create_serial(sdf, platform_dtb, guest_dtb, client)
    network = create_network(sdf, platform_dtb, guest_dtb, client)
    timer = create_timer(sdf, platform_dtb, vmm)

    assert serial.connect()
    assert serial.serialise_config(output_dir)
    assert network.connect()
    assert network.serialise_config(output_dir)
    assert timer.connect()
    assert timer.serialise_config(output_dir)
    assert client.connect()
    assert client.serialise_config(output_dir)

    snapshot = MR(sdf, "guest_snapshot", guest_ram_size)
    sdf.add_mr(snapshot)
    vmm.add_map(MAP(snapshot, snapshot_vaddr, "rw"))

    with open(f"{output_dir}/{sdf_name}", "w", encoding="utf-8") as file:
        file.write(sdf.render())


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--dtb", required=True)
    parser.add_argument("--guest-dtb", required=True)
    parser.add_argument("--sddf", required=True)
    parser.add_argument("--board", required=True,
                        choices=[candidate.name for candidate in BOARDS])
    parser.add_argument("--output", required=True)
    parser.add_argument("--sdf", required=True)
    parser.add_argument("--guest-ram-size", type=lambda value: int(value, 0),
                        required=True)
    parser.add_argument("--snapshot-vaddr", type=lambda value: int(value, 0),
                        required=True)
    args = parser.parse_args()

    board = next(candidate for candidate in BOARDS
                 if candidate.name == args.board)
    sddf = Sddf(args.sddf)

    with open(args.dtb, "rb") as file:
        platform_dtb = DeviceTree(file.read())

    with open(args.guest_dtb, "rb") as file:
        guest_dtb = DeviceTree(file.read())

    generate(args.output, args.sdf, platform_dtb, guest_dtb,
             args.guest_ram_size, args.snapshot_vaddr)
