# Copyright 2026, UNSW
# SPDX-FileCopyrightText: 2026 UNSW
#
# SPDX-License-Identifier: BSD-2-Clause

import struct
from pathlib import Path

from sdfgen import SystemDescription as SDF
from vspace import VSpace

PD = SDF.ProtectionDomain
MR = SDF.MemoryRegion
MAP = SDF.Map
CHN = SDF.Channel

MAX_REQUESTERS = 4
REQUESTER_CONFIG_MAGIC = 0x43505251
REQUESTER_PAYLOAD_BASE = 0x07000000
REQUESTER_REGION_STRIDE = 0x01800000
MONITOR_TXLO_BASE = 0x06000000
MONITOR_TRAMPOLINE_BASE = 0x06800000
EXTENDED_MONITOR_TXLO_BASE = 0x60000000
DEFAULT_REQUESTER_PAYLOAD_VADDR = 0x0B000000
REQUESTER_PPC_CHANNEL_BASE = 23
REQUESTER_NOTIFY_CHANNEL_BASE = 15


def valid_region_size(size: int, limit: int | None) -> bool:
    if size <= 0 or size % 0x1000:
        return False

    return limit is None or size <= limit


class CarrelsContainerEngine:
    def __init__(
        self,
        sdf: SDF,
        engine: PD,
        orchestrator: PD,
        layout_txlo: VSpace,
        layout_monitor: VSpace,
        cid_limit: int,
        uk_heap_size: int = 0x4000000,
        max_requesters: int = MAX_REQUESTERS,
    ):
        if cid_limit <= 0 or cid_limit > 32:
            raise ValueError("Invalid cid_limit given")
        if max_requesters <= 0 or max_requesters > 8:
            raise ValueError("Invalid max_requesters given")
        if uk_heap_size <= 0 or uk_heap_size % 0x1000 != 0:
            raise ValueError("Unikraft heap size must be a positive multiple of 4 KiB")

        self.sdf = sdf
        self.engine = engine
        self.orchestrator = orchestrator
        self.layout_txlo = layout_txlo
        self.layout_monitor = layout_monitor
        self.cid_limit = cid_limit
        self.max_requesters = max_requesters
        self.uk_heap_size = uk_heap_size
        self._free_cids: set[int] = set(range(cid_limit))
        self._client_cids: dict[PD, int] = {}
        self._requester_payloads: list[tuple[int, int]] = []
        self._client_memory: list[tuple[int, int, int]] = []

    def allocate_cid(self, client: PD) -> int:
        if not self._free_cids:
            raise RuntimeError(f"No CID available; limit is {self.cid_limit}")
        cid = min(self._free_cids)
        self._free_cids.remove(cid)
        self._client_cids[client] = cid
        return cid

    def create_mr(self, pd_name: str, mr_name: str, size: int) -> MR:
        prefix = f"{self.engine.name}/{pd_name}/"
        return MR(self.sdf, name=prefix + mr_name.lower(), size=size)

    def create_txlo_mr(self, pd_name: str, mr_name: str,
                       size: int | None = None) -> MR:
        prefix = f"{self.engine.name}/{pd_name}/"
        mr_size = self.layout_txlo.size(mr_name) if size is None else size
        return MR(self.sdf, name=prefix + mr_name.lower(), size=mr_size)

    def create_map_exec(self, mr: MR, vaddr: int, setvar_vaddr: str | None = None) -> MAP:
        return MAP(mr, vaddr, perms="rwx", cached="true", setvar_vaddr=setvar_vaddr)

    def create_map_uncached_data(self, mr: MR, vaddr: int, setvar_vaddr: str | None = None) -> MAP:
        return MAP(mr, vaddr, perms="rw", cached="false", setvar_vaddr=setvar_vaddr)

    def create_map_cached_data(self, mr: MR, vaddr: int, setvar_vaddr: str | None = None,
                               setvar_size: str | None = None) -> MAP:
        return MAP(mr, vaddr, perms="rw", cached="true", setvar_vaddr=setvar_vaddr,
                   setvar_size=setvar_size)

    def create_map_io(self, mr: MR, vaddr: int) -> MAP:
        return self.create_map_uncached_data(mr, vaddr)

    def create_map_monitor_mr_with_idx(self, mr: MR, mr_mon_name: str, idx: int) -> MAP:
        return self.create_map_cached_data(mr, self.layout_monitor.region_base(mr_mon_name, idx))

    def create_map_txlo_data_mr(self, mr: MR, mr_name: str) -> MAP:
        return self.create_map_cached_data(mr, self.layout_txlo.base(mr_name))

    def create_map_txlo_exec_mr(self, mr: MR, mr_name: str) -> MAP:
        return self.create_map_exec(mr, self.layout_txlo.base(mr_name))

    def setup_boot_regions(self):
        prefix = f"{self.engine.name}/"
        svc_buffer = MR(self.sdf, name=prefix + "svc_buffer", size=0x10000)
        dlg_buffer = MR(self.sdf, name=prefix + "dlg_buffer", size=0x10000)
        sym_buffer = MR(self.sdf, name=prefix + "sym_buffer", size=0x10000)
        self.sdf.add_mr(svc_buffer)
        self.sdf.add_mr(dlg_buffer)
        self.sdf.add_mr(sym_buffer)
        self.engine.add_map(self.create_map_cached_data(svc_buffer, 0xaaaaa00000, setvar_vaddr="svc_buffer_vaddr"))
        self.engine.add_map(self.create_map_cached_data(dlg_buffer, 0xaaaaa10000, setvar_vaddr="dlg_buffer_vaddr"))
        self.engine.add_map(self.create_map_cached_data(sym_buffer, 0xaaaaa20000,
                                                        setvar_vaddr="sym_buffer_vaddr",
                                                        setvar_size="sym_buffer_size"))

    def setup_mr_images(self, pc: PD, cid: int, image_size: int):
        container_elf = self.create_txlo_mr(pc.name, "CONTAINER_IMAGE", image_size)
        trampoline_elf = self.create_txlo_mr(pc.name, "TRAMPOLINE_IMAGE")
        self.sdf.add_mr(container_elf)
        self.sdf.add_mr(trampoline_elf)
        self.engine.add_map(self.create_map_monitor_mr_with_idx(container_elf, "CONTAINER_IMAGE", cid))
        self.engine.add_map(self.create_map_monitor_mr_with_idx(trampoline_elf, "TRAMPOLINE_IMAGE", cid))
        pc.add_map(self.create_map_txlo_data_mr(container_elf, "CONTAINER_IMAGE"))
        pc.add_map(self.create_map_txlo_data_mr(trampoline_elf, "TRAMPOLINE_IMAGE"))

    def setup_mr_trampoline(self, pc: PD):
        trampoline_args = self.create_txlo_mr(pc.name, "TRAMPOLINE_ARGS")
        trampoline_exec = self.create_txlo_mr(pc.name, "TRAMPOLINE_PROGRAM")
        trampoline_stack = self.create_txlo_mr(pc.name, "TRAMPOLINE_STACK")

        self.sdf.add_mr(trampoline_args)
        self.sdf.add_mr(trampoline_exec)
        self.sdf.add_mr(trampoline_stack)

        pc.add_map(self.create_map_txlo_data_mr(trampoline_stack, "TRAMPOLINE_STACK"))
        pc.add_map(self.create_map_txlo_exec_mr(trampoline_exec, "TRAMPOLINE_PROGRAM"))
        pc.add_map(self.create_map_txlo_data_mr(trampoline_args, "TRAMPOLINE_ARGS"))

    def setup_mr_txlo(self, pc: PD, cid: int):
        txlo_xrt_ceiling = self.create_txlo_mr(pc.name, "LOADER_METADATA")
        txlo_xrt_request = self.create_txlo_mr(pc.name, "TXLO_XRT_REQ")
        txlo_context = self.create_txlo_mr(pc.name, "LOADER_CONTEXT")
        txlo_exec = self.create_txlo_mr(pc.name, "LOADER_PROGRAM")
        self.sdf.add_mr(txlo_xrt_ceiling)
        self.sdf.add_mr(txlo_xrt_request)
        self.sdf.add_mr(txlo_context)
        self.sdf.add_mr(txlo_exec)
        self.engine.add_map(self.create_map_monitor_mr_with_idx(txlo_xrt_ceiling, "LOADER_METADATA", cid))
        self.engine.add_map(self.create_map_monitor_mr_with_idx(txlo_xrt_request, "TXLO_XRT_REQ", cid))
        self.engine.add_map(self.create_map_monitor_mr_with_idx(txlo_context, "LOADER_CONTEXT", cid))
        self.engine.add_map(self.create_map_monitor_mr_with_idx(txlo_exec, "LOADER_PROGRAM", cid))
        pc.add_map(self.create_map_txlo_data_mr(txlo_xrt_ceiling, "LOADER_METADATA"))
        pc.add_map(self.create_map_txlo_data_mr(txlo_xrt_request, "TXLO_XRT_REQ"))
        pc.add_map(self.create_map_txlo_data_mr(txlo_context, "LOADER_CONTEXT"))
        pc.add_map(self.create_map_txlo_exec_mr(txlo_exec, "LOADER_PROGRAM"))

    def setup_mr_application(self, pc: PD, program_size: int):
        container_stack = self.create_txlo_mr(pc.name, "CONTAINER_STACK")
        container_exec = self.create_txlo_mr(pc.name, "CONTAINER_PROGRAM", program_size)
        self.sdf.add_mr(container_stack)
        self.sdf.add_mr(container_exec)

        pc.add_map(self.create_map_txlo_data_mr(container_stack, "CONTAINER_STACK"))
        pc.add_map(self.create_map_txlo_exec_mr(container_exec, "CONTAINER_PROGRAM"))

    def add_client(self, pc: PD, image_size: int | None = None,
                   program_size: int | None = None,
                   heap_size: int | None = None) -> int:
        if image_size is None:
            image_size = self.layout_txlo.size("CONTAINER_IMAGE")

        if program_size is None:
            program_size = self.layout_txlo.size("CONTAINER_PROGRAM")

        heap_size = self.uk_heap_size if heap_size is None else heap_size

        for name, size, limit in (
            ("image", image_size, self.layout_txlo.size("CONTAINER_IMAGE")),
            ("program", program_size, self.layout_txlo.size("CONTAINER_PROGRAM")),
            ("heap", heap_size, None),
        ):
            if not valid_region_size(size, limit):
                raise ValueError(f"Invalid {name} size for {pc.name}: {size}")

        cid = self.allocate_cid(pc)
        self._client_memory.append((image_size, program_size, heap_size))
        self.engine.add_child_pd(pc, child_id=cid)

        self.setup_mr_images(pc, cid, image_size)
        self.setup_mr_txlo(pc, cid)
        self.setup_mr_trampoline(pc)
        self.setup_mr_application(pc, program_size)

        self.sdf.add_channel(CHN(a=self.engine, b=pc, a_id=(24 + cid), b_id=15, pp_b=True))

        """
        the things above are for setting up the regions for a normal conatiner
        the things below are for unikernels specifically.
        """
        uk_heap = self.create_mr(pc.name, "uk_heap", heap_size)
        self.sdf.add_mr(uk_heap)
        pc.add_map(self.create_map_cached_data(
            uk_heap,
            0x200000000,
            setvar_vaddr="carrels_heap_base",
            setvar_size="carrels_heap_size",
        ))

        return cid

    def serialise_pd_memory_config(self, output_dir: str, capacity: int) -> Path:
        if len(self._client_memory) > capacity:
            raise ValueError("More clients than PD memory configuration slots")
        entries = self._client_memory + [(0, 0, 0)] * (capacity - len(self._client_memory))
        data = struct.pack(f"<II{3 * capacity}Q", 0x43504D45, len(self._client_memory),
                           *(size for entry in entries for size in entry))
        output = Path(output_dir, f"{self.engine.name}_pd_memory.data")
        output.write_bytes(data)
        return output

    def connect_orchestrator(self, requester_index: int = 0,
                             orchestrator: PD | None = None,
                             application_mr: MR | None = None,
                             ppc_requester_channel: int = 1,
                             completion_requester: PD | None = None,
                             completion_requester_channel: int = 30,
                             requester_payload_vaddr: int = DEFAULT_REQUESTER_PAYLOAD_VADDR):
        requester: PD
        prefix: str
        monitor_offset: int
        payload_start: int
        payload_capacity: int
        txlo_start: int
        trampoline_start: int
        image_txlo: MR
        image_trampoline: MR
        image_application: MR
        ppc_channel: int
        completion_channel: int
        completion_target: PD

        if requester_index != len(self._requester_payloads):
            raise ValueError("Monitor requesters must be connected in index order")

        if requester_index >= self.max_requesters:
            raise ValueError(f"Only {self.max_requesters} Monitor requesters are supported")

        requester = self.orchestrator if orchestrator is None else orchestrator
        prefix = f"{self.engine.name}/{requester.name}/"
        monitor_offset = requester_index * REQUESTER_REGION_STRIDE

        if self.max_requesters > MAX_REQUESTERS:
            txlo_start = EXTENDED_MONITOR_TXLO_BASE + monitor_offset
            trampoline_start = txlo_start + 0x800000
            payload_start = trampoline_start + 0x800000
        else:
            txlo_start = MONITOR_TXLO_BASE + monitor_offset
            trampoline_start = MONITOR_TRAMPOLINE_BASE + monitor_offset
            payload_start = REQUESTER_PAYLOAD_BASE + monitor_offset

        image_txlo = MR(self.sdf, prefix + "txlo", 0x800000)
        image_trampoline = MR(self.sdf, prefix + "trampoline", 0x800000)
        image_application = application_mr

        if image_application is None:
            image_application = MR(self.sdf, prefix + "application",
                                   self.layout_txlo.size("CONTAINER_IMAGE"))
            self.sdf.add_mr(image_application)

        payload_capacity = image_application.size

        self.sdf.add_mr(image_txlo)
        self.sdf.add_mr(image_trampoline)

        self.engine.add_map(self.create_map_cached_data(image_txlo,
                                                        txlo_start))
        self.engine.add_map(self.create_map_cached_data(image_trampoline,
                                                        trampoline_start))
        self.engine.add_map(self.create_map_cached_data(
            image_application,
            payload_start,
        ))

        requester.add_map(self.create_map_cached_data(
            image_application,
            requester_payload_vaddr,
        ))

        ppc_channel = REQUESTER_PPC_CHANNEL_BASE - requester_index
        completion_channel = REQUESTER_NOTIFY_CHANNEL_BASE - requester_index

        self.sdf.add_channel(CHN(a=self.engine, b=requester,
                                 a_id=ppc_channel, b_id=ppc_requester_channel,
                                 pp_b=True))

        completion_target = requester
        if completion_requester is not None:
            completion_target = completion_requester

        self.sdf.add_channel(CHN(a=self.engine, b=completion_target,
                                 a_id=completion_channel,
                                 b_id=completion_requester_channel))

        self._requester_payloads.append((payload_start, payload_capacity))

    def serialise_requester_config(self, output_dir: str) -> Path:
        values: list[int]
        output: Path
        data: bytes
        unused_requesters: int

        values = []
        for payload_start, payload_capacity in self._requester_payloads:
            values.extend((payload_start, payload_capacity))

        unused_requesters = self.max_requesters - len(self._requester_payloads)
        values.extend((0, 0) * unused_requesters)
        data = struct.pack(f"<II{2 * self.max_requesters}Q", REQUESTER_CONFIG_MAGIC,
                           len(self._requester_payloads), *values)
        output = Path(output_dir, f"{self.engine.name}_requesters.data")
        output.write_bytes(data)

        return output
