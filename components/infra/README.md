# Shared system metadata

This Python package defines the common Carrels Monitor and Protocon infrastructure:

- `engine.py`: Monitor connections, Protocon mappings, and generated configuration.
- `infra.py`: the orchestrator/Monitor/Protocon topology wrapper.
- `vspace.py`: VM layout loading and address calculations.
- `elf.py`: ELF copying and configuration-section updates.

Example metaprograms import these modules through `infra`, for example:

```python
from infra.engine import CarrelsContainerEngine
from infra.vspace import VSpace
```

Run metaprograms with `components/` on `PYTHONPATH`. Example Make rules set this
path and depend on `CARRELS_INFRA_SOURCES`, defined in `mk/components.mk`, so
changes to shared metadata regenerate the system description. Each example
retains its own metaprogram and generated files.
