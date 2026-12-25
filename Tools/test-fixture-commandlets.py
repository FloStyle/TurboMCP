# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
#
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Run each fixture commandlet on the committed fixtures and check the files that it writes.

The kit commandlet has its own suite, test-kit-ta17-ta19. The suite runner restores the fixtures.
"""

import tmcp_paths
import os
import re
import subprocess
import sys
import tempfile

import tmcp_editor

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EDITOR_CMD = os.path.join(tmcp_paths.find_engine(), "Engine", "Binaries", "Win64", "UnrealEditor-Cmd.exe")
PROJECT = os.path.join(REPO, "TestProject", "TurboMCPTest.uproject")
FIXTURES = os.path.join(REPO, "TestProject", "Content", "Tests")

#: Commandlet, the files that it writes, and a line that its log must contain.
CASES = (
    ("TurboMCPMaterialFixtureCommandlet", ("TurboMCPMaterialFixture.uasset",), r"TurboMCP: wrote "),
    ("TurboMCPAcceptanceAssetCommandlet",
     ("TurboMCPAcceptance.uasset", "TurboMCPGraphReaderChild.uasset"), r"TurboMCP: wrote "),
)

#: Unreal 5.9 has no Python `BlueprintTools`, so the script of the test map cannot author its Blueprint.
#: The commandlet must then keep both files. When the script has a 5.9 writer, move this case to CASES.
MAP_FILES = ("TurboMCPTestMap.umap", "BP_TurboMCPTestLog.uasset")

failures = []


def check(name, ok, detail=""):
    print("  %-4s %s%s" % ("ok" if ok else "FAIL", name, "" if ok else "  " + str(detail)))
    if not ok:
        failures.append(name)


def run_commandlet(name):
    # A commandlet can keep an inherited pipe open, so the output goes to a file.
    with tempfile.TemporaryFile() as output:
        done = subprocess.run(
            [EDITOR_CMD, PROJECT, "-run=TurboMCP." + name, "-unattended", "-nullrhi", "-culture=en"],
            stdout=output, stderr=subprocess.STDOUT, cwd=REPO, timeout=300)
        output.seek(0)
        return done.returncode, output.read().decode("utf-8", "replace")


def content(name):
    with open(os.path.join(FIXTURES, name), "rb") as handle:
        return handle.read()


def main():
    tmcp_editor.stop_editor()
    for commandlet, names, pattern in CASES:
        print("=== %s ===" % commandlet)
        before = {name: os.stat(os.path.join(FIXTURES, name)).st_mtime_ns for name in names}
        code, log = run_commandlet(commandlet)
        errors = [line for line in log.splitlines() if "LogTurboMCP: Error" in line]
        check("%s exits with 0" % commandlet, code == 0, "exit %s %s" % (code, errors or log[-600:]))
        check("%s reports its result" % commandlet, re.search(pattern, log) is not None, errors)
        for name in names:
            path = os.path.join(FIXTURES, name)
            check("%s is a new file" % name, os.path.isfile(path) and os.stat(path).st_mtime_ns != before[name])

    print("=== TurboMCPTestMapCommandlet ===")
    before = {name: content(name) for name in MAP_FILES}
    code, log = run_commandlet("TurboMCPTestMapCommandlet")
    check("the test map commandlet reports the script failure",
          code == 3 and "the script wrote no Blueprint. Previous file restored: yes" in log, "exit %s %s" % (code, log[-600:]))
    for name in MAP_FILES:
        check("%s is not changed" % name, os.path.isfile(os.path.join(FIXTURES, name)) and content(name) == before[name])

    left = [name for name in os.listdir(FIXTURES) if name.endswith(".previous")]
    check("no temporary file stays", not left, left)
    print("RESULT: %s" % ("PASS" if not failures else "FAIL (%d) -> %s" % (len(failures), ", ".join(failures))))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
