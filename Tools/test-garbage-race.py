# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
"""Repeat the release of temporary Blueprints under garbage collection, in a separate editor process.

The process makes 50 Blueprints, puts them in the undo buffer, releases them and compiles another Blueprint, 200 times.
The release of docs/architecture.md, section ARC10, must finish. Set GARBAGE_RACE_OLD=1 to run the old release first, which
marks each Blueprint as garbage. The old release can stop that process with an access violation in
FlushQueuedReferences. The suite reports the end of the old run and does not judge it, because the crash is a race.
"""
import os
import re
import subprocess
import sys
import tempfile

import tmcp_paths

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EDITOR_CMD = os.path.join(tmcp_paths.find_engine(), "Engine", "Binaries", "Win64", "UnrealEditor-Cmd.exe")
PROJECT = os.path.join(REPO, "TestProject", "TurboMCPTest.uproject")
NAME = "TurboMCP.GarbageCollection.ReleaseRace"
MARKS = re.compile(r"LogTurboMCPGarbageTest|EXCEPTION_ACCESS_VIOLATION|FlushQueuedReferences|CompileSynchronouslyImpl|LogAutomationController: Error")


def run(mode):
    print("=== release: %s ===" % mode, flush=True)
    # A process that stops can leave a child with an inherited pipe, so the output goes to a file.
    with tempfile.TemporaryFile() as output:
        done = subprocess.run(
            [EDITOR_CMD, PROJECT, "-ExecCmds=Automation RunTests %s;Quit" % NAME, "-TestExit=Automation Test Queue Empty",
             "-TurboMCPGarbageRace=" + mode, "-unattended", "-nullrhi", "-nosplash", "-nosound", "-culture=en", "-stdout"],
            stdout=output, stderr=subprocess.STDOUT, cwd=REPO, timeout=1500)
        output.seek(0)
        log = output.read().decode("utf-8", "replace")
    lines = [line for line in log.splitlines() if MARKS.search(line)]
    for line in lines[:8] + ["  ..."] + lines[-14:]:
        print(line[:260])
    rounds = len(re.findall(r"race mode=%s round=" % mode, log))
    finished = re.search(r"race finished mode=%s .*errors=(\d+)" % mode, log)
    crashed = "EXCEPTION_ACCESS_VIOLATION" in log
    print("mode=%s exit=%s rounds=%d finished=%s access_violation=%s" % (mode, done.returncode, rounds, bool(finished), crashed))
    if not lines:
        print(log[-3000:])
    return finished is not None and finished.group(1) == "0" and not crashed


def main():
    if os.environ.get("GARBAGE_RACE_OLD") == "1":
        run("old")
    ok = run("new")
    print("RESULT: " + ("PASS" if ok else "FAIL"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
