# SPDX-FileCopyrightText: 2026 UNSW
#
# SPDX-License-Identifier: BSD-2-Clause

from pathlib import Path
from runpy import run_path

PAGE_SIZE = 0x1000
TXLO_LAYOUT = run_path(str(Path(__file__).resolve().parents[1] /
                           "dep/libtrustedlo/config/vm_layout.py"))

LOADER_CONTEXT_BASE = 0x0FF40000
LOADER_CONTEXT_SIZE = PAGE_SIZE

TXLO_XRT_REQ_BASE = 0x0FF80000
TXLO_XRT_REQ_SIZE = PAGE_SIZE

LOADER_METADATA_BASE = 0x0FFC0000
LOADER_METADATA_SIZE = PAGE_SIZE

LOADER_PROGRAM_BASE = 0x10000000
LOADER_PROGRAM_SIZE = TXLO_LAYOUT["LOADER_PROGRAM_SIZE"]

TRAMPOLINE_IMAGE_BASE = 0x30000000
TRAMPOLINE_IMAGE_SIZE = TXLO_LAYOUT["TRAMPOLINE_IMAGE_SIZE"]

CONTAINER_IMAGE_BASE = 0x50000000
CONTAINER_IMAGE_SIZE = TXLO_LAYOUT["CONTAINER_IMAGE_SIZE"]

VM_REGIONS = [
    {
        "name": "LOADER_CONTEXT",
        "base": LOADER_CONTEXT_BASE,
        "size": LOADER_CONTEXT_SIZE,
    },
    {
        "name": "TXLO_XRT_REQ",
        "base": TXLO_XRT_REQ_BASE,
        "size": TXLO_XRT_REQ_SIZE,
    },
    {
        "name": "LOADER_METADATA",
        "base": LOADER_METADATA_BASE,
        "size": LOADER_METADATA_SIZE,
    },
    {
        "name": "LOADER_PROGRAM",
        "base": LOADER_PROGRAM_BASE,
        "size": LOADER_PROGRAM_SIZE,
    },
    {
        "name": "TRAMPOLINE_IMAGE",
        "base": TRAMPOLINE_IMAGE_BASE,
        "size": TRAMPOLINE_IMAGE_SIZE,
    },
    {
        "name": "CONTAINER_IMAGE",
        "base": CONTAINER_IMAGE_BASE,
        "size": CONTAINER_IMAGE_SIZE,
    },
]
