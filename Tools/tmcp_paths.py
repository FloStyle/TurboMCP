# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
#
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Resolve paths from this checkout and an explicitly configured Unreal engine root.
The environment wins over ignored workspace.local.json. No launcher or drive discovery is performed.
"""

from __future__ import annotations

import os
import json
from typing import List, Optional, Tuple

#: The engine version this project is built against. A fork on another engine changes this one value.
EXPECTED_ENGINE_VERSION = "5.8.3"

#: The repository root, derived from this file's own location. ``Tools/`` sits directly under it.
REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
with open(os.path.join(REPO, "engine.lock.json"), encoding="utf-8") as _lock_file:
    EXPECTED_ENGINE_VERSION = json.load(_lock_file)["version"]

#: The engine targets that engine.lock.json can name. ``baseline`` is the supported pin. ``compatibility`` is
#: the next engine under test, in the optional ``compatibility_target`` entry. It is never supported, and a run
#: on it does not certify support.
ENGINE_TARGETS = ("baseline", "compatibility")

#: The MCP port of an editor that a person starts. It is the engine default.
DEFAULT_MCP_PORT = 8000

#: The MCP port of the editor that the test runner starts. Other MCP clients on a machine poll the default
#: port. While a native test holds the game thread, their late requests make the engine log
#: `socket_send_failure`, and the automation framework counts that line as an error of the test.
#: ``TURBOMCP_RUNNER_MCP_PORT`` replaces it for a second checkout on the same machine, because two runner
#: editors cannot bind one port.
RUNNER_MCP_PORT = 18000
_runner_port_text = os.environ.get("TURBOMCP_RUNNER_MCP_PORT", "").strip()
if _runner_port_text:
    if not _runner_port_text.isdigit() or not 1 <= int(_runner_port_text) <= 65535:
        raise ValueError("TURBOMCP_RUNNER_MCP_PORT must be a port number from 1 to 65535, not %r" % _runner_port_text)
    RUNNER_MCP_PORT = int(_runner_port_text)

#: The environment variable that gives one MCP port to the editor launcher and to every client tool.
MCP_PORT_VARIABLE = "TURBOMCP_MCP_PORT"


def mcp_port() -> int:
    """The MCP port in ``TURBOMCP_MCP_PORT``, or ``DEFAULT_MCP_PORT`` when the variable is empty.

    Raises:
        ValueError: when the variable is not a port number from 1 to 65535.
    """
    text = os.environ.get(MCP_PORT_VARIABLE, "").strip()
    if not text:
        return DEFAULT_MCP_PORT
    if not text.isdigit() or not 1 <= int(text) <= 65535:
        raise ValueError("%s must be a port number from 1 to 65535, not %r" % (MCP_PORT_VARIABLE, text))
    return int(text)


def mcp_url() -> str:
    """The MCP endpoint of the editor on ``mcp_port()``.

    The engine server listens on 127.0.0.1 only. On Windows, "localhost" resolves to ::1 first, and the
    refused IPv6 connect costs about 2 s on each request before the IPv4 retry.
    """
    return "http://127.0.0.1:%d/mcp" % mcp_port()


def expected_engine(target: str = "baseline") -> Tuple[str, str]:
    """The version and the commit that engine.lock.json names for an engine target.

    Raises:
        ValueError: for an unknown target, or for ``compatibility`` when the lock names no compatibility target.
    """
    if target not in ENGINE_TARGETS:
        raise ValueError("unknown engine target %r; use one of %s" % (target, ", ".join(ENGINE_TARGETS)))
    with open(os.path.join(REPO, "engine.lock.json"), encoding="utf-8") as handle:
        lock = json.load(handle)
    entry = lock if target == "baseline" else lock.get("compatibility_target")
    if entry is None:
        raise ValueError("engine.lock.json names no compatibility target; use the baseline engine target")
    return entry["version"], entry["commit"]


def engine_version(engine: str) -> Optional[str]:
    """The engine's own version, read from ``Engine/Build/Build.version``, or ``None``."""
    path = os.path.join(engine, "Engine", "Build", "Build.version")
    if not os.path.isfile(path):
        return None
    try:
        import json

        with open(path, "r", encoding="utf-8") as handle:
            data = json.load(handle)
        return "%s.%s.%s" % (
            data.get("MajorVersion"),
            data.get("MinorVersion"),
            data.get("PatchVersion"),
        )
    except Exception:
        return None


def engine_candidates() -> List[str]:
    """Explicit environment, then ignored local workspace configuration; never guess a different engine."""
    import json
    for var in ("TURBOMCP_ENGINE", "UE_ROOT"):
        if os.environ.get(var):
            return [os.path.abspath(os.environ[var])]
    config = os.path.join(REPO, "workspace.local.json")
    if os.path.isfile(config):
        with open(config, encoding="utf-8-sig") as handle:
            value = json.load(handle).get("engineRoot")
        if value:
            return [os.path.abspath(os.path.join(REPO, value))]
    return []


def find_engine(any_version: bool = False, expected_version: Optional[str] = None) -> str:
    """The engine install, preferring the one whose version matches ``expected_version``.

    ``expected_version`` defaults to the version of the engine target in ``TURBOMCP_ENGINE_TARGET``, which
    only ``Tools/execute-tests.py`` sets for its steps, and otherwise to the baseline pin. A suite that the
    runner starts on the compatibility engine therefore finds that engine.

    Raises:
        RuntimeError: when nothing resolves, naming everything that was tried. A wrong engine produces a
            build failure in the engine's own files, which reads as a defect in this plugin, so guessing
            is worse than stopping.
    """
    candidates = [c for c in engine_candidates() if os.path.isdir(c)]
    wanted = expected_version or expected_engine(os.environ.get("TURBOMCP_ENGINE_TARGET", "baseline"))[0]

    if not any_version:
        for candidate in candidates:
            if engine_version(candidate) == wanted:
                return candidate

    if candidates:
        if not any_version:
            found = ", ".join(
                "%s (%s)" % (c, engine_version(c) or "unknown") for c in candidates
            )
            raise RuntimeError(
                "no installed engine is version %s, which is what this project targets. Found: %s\n"
                "Set TURBOMCP_ENGINE, or call find_engine(any_version=True) to accept one anyway."
                % (wanted, found)
            )
        return candidates[0]

    raise RuntimeError(
        "no Unreal Engine install could be found. Tried the TURBOMCP_ENGINE and UE_ROOT environment "
        "variables and workspace.local.json.\n"
        "Copy workspace.example.json to workspace.local.json and set engineRoot, or set TURBOMCP_ENGINE."
    )
