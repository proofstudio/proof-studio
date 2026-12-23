# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

import importlib
import pkgutil

import pytest

import daw_services
from daw_services.__main__ import main

MODULES = sorted(
    module.name
    for module in pkgutil.walk_packages(daw_services.__path__, "daw_services.")
    if not module.name.endswith("__main__")
)


@pytest.mark.parametrize("name", MODULES)
def test_a_module_imports_alone(name: str) -> None:
    """Every module, with what the repository carries and the base environment only."""
    module = importlib.import_module(name)
    assert module.__doc__


def test_every_service_is_there() -> None:
    assert {f"daw_services.{name}" for name in ("copilot", "mcp", "rpc", "stems", "voice")} <= set(MODULES)


def test_version_is_set() -> None:
    assert daw_services.__version__


def test_main_runs() -> None:
    assert main([]) == 0
