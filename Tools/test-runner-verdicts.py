#!/usr/bin/env python3
# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
"""H01-H07: the suite runner's verdict and selection decisions, driven by fake children.

WHY THIS SUITE EXISTS
    Release finding R01 was confirmed against the real classifier: `RESULT: PASS` followed by a traceback was
    accepted as a passing suite. Four causes, all of them decisions rather than processes:

      * the child's exit code was discarded;
      * a timeout was a verdict string rather than a state the gate could refuse;
      * a selection that matched nothing only printed a warning, so an empty run looked green;
      * a partly misspelled selection was silently reduced to the names it recognised.

    None of those could be tested while the decisions lived inside `run-suites.ps1`, because the only way to
    reach them was to run the whole harness against a real editor. They now live in `Tools/run-suites-lib.ps1`,
    and this suite drives that file and the real runner with fake children.

WHAT THIS PROVES, AND WHAT IT DOES NOT
    Every case here asserts a NEGATIVE CONTROL as well as the positive: H01 proves that a suite which prints
    `PASS` and exits 7 is REFUSED, and H07 proves that the same suite exiting 0 is ACCEPTED. A classifier that
    rejected everything would pass H01 and fail H07. No editor is started; no real suite runs.

CASES
    H01  child prints PASS then exits 7     -> runner refuses, records exit 7
    H02  only required case reports BLOCKED -> runner refuses, keeps the blocked status
    H03  unknown suite, and valid + unknown -> both refused BEFORE anything starts
    H04  zero cases, and duplicate case ids -> both refused explicitly
    H05  child times out                    -> runner refuses, kills only that child tree, keeps output
    H06  child exits 0 with no verdict      -> runner refuses, names the missing verdict
    H07  child prints a valid verdict, exit 0 -> runner accepts, one executed case
"""

import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parents[1]
RUNNER = ROOT / "Tools" / "run-suites.ps1"
PWSH = shutil.which("pwsh") or shutil.which("powershell")

failures = []


def record(case, ok, detail=""):
    print("  {0} {1}{2}".format("ok  " if ok else "FAIL", case, ("  " + detail) if detail else ""))
    if not ok:
        failures.append(case)


def write_fake(root, name, body):
    path = root / (name + ".py")
    path.write_text(body, encoding="utf-8")
    return path


def run_runner(fake_root, suites, timeout_s=None, log_root=None, extra=None):
    """One real runner invocation against a fake suite root. Returns (exit code, output, manifest).

    The log root is CLEARED first. A manifest left by the previous invocation would otherwise be read as this
    one's result, and "nothing ran" would look like "one suite passed" - which is exactly the kind of stale
    evidence this release is trying to remove.
    """
    env = dict(os.environ)
    env["TURBOMCP_RUNNER_EXTRA_SUITES"] = str(fake_root)
    if timeout_s is not None:
        env["TURBOMCP_RUNNER_SUITE_TIMEOUT"] = str(timeout_s)
    if log_root is not None:
        env["TURBOMCP_RUNNER_LOG_ROOT"] = str(log_root)
        root = pathlib.Path(log_root)
        if root.exists():
            shutil.rmtree(root, ignore_errors=True)
        root.mkdir(parents=True, exist_ok=True)
    if extra:
        env.update(extra)
    args = [PWSH, "-NoProfile", "-File", str(RUNNER)]
    if suites:
        args += ["-Suites", suites]
    done = subprocess.run(args, capture_output=True, text=True, cwd=str(ROOT), env=env, timeout=900)
    out = (done.stdout or "") + (done.stderr or "")
    manifest = None
    candidate = (pathlib.Path(log_root) if log_root else ROOT / ".agent" / "suite-logs") / "manifest.json"
    if candidate.is_file():
        try:
            manifest = json.loads(candidate.read_text(encoding="utf-8"))
        except ValueError:
            manifest = None
    return done.returncode, out, manifest


def suite_entry(manifest, name):
    if not manifest:
        return None
    for entry in manifest.get("suites", []):
        if entry.get("suite") == name:
            return entry
    return None


def main():
    if not PWSH:
        print("RESULT: BLOCKED (no PowerShell host found, so the runner cannot be driven)")
        return 1
    if not RUNNER.is_file():
        print("RESULT: BLOCKED (the runner is missing: %s)" % RUNNER)
        return 1

    work = pathlib.Path(tempfile.mkdtemp(prefix="tmcp-runner-verdicts-"))
    fake = work / "fake suites"  # The space is a case: the runner must quote the path of a suite.
    logs = work / "logs"
    fake.mkdir()
    logs.mkdir()

    # --- the fake children ---------------------------------------------------------------------
    write_fake(fake, "test-fake-pass-exit7", '''\
import sys
print("  ok a check that passed")
print("RESULT: PASS")
sys.exit(7)
''')
    write_fake(fake, "test-fake-blocked", '''\
import sys
print("RESULT: BLOCKED (the fixture is unavailable)")
sys.exit(3)
''')
    write_fake(fake, "test-fake-silent", '''\
import sys
print("did some work and printed no verdict at all")
sys.exit(0)
''')
    write_fake(fake, "test-fake-pass", '''\
import sys
print("  ok a check that passed")
print("RESULT: PASS")
sys.exit(0)
''')
    # The third line is tool output (a wire that the knot preview leaves), not a skipped check.
    write_fake(fake, "test-fake-skip", '''\
print("  ok a check that passed")
print("  SKIP a check that needs a missing fixture")
print("  SKIP  ABC123.then -> DEF456.execute")
print("RESULT: PASS (1 check(s) run, 1 SKIPPED)")
''')
    # Three exit 0 children whose output contains a pass, but whose verdict is not a pass.
    write_fake(fake, "test-fake-fail-then-pass", '''\
print("RESULT: FAIL (1 check)")
print("RESULT: PASS")
''')
    write_fake(fake, "test-fake-fail-quotes-pass", '''\
print("RESULT: FAIL (the child printed RESULT: PASS)")
''')
    write_fake(fake, "test-fake-tool-text", '''\
print("passed: 3 rows")
print("result: PASS")
''')
    write_fake(fake, "test-fake-pass-quotes-blocked", '''\
print("result: image written")
print("RESULT: PASS (a blocked edit was refused; TIMED OUT (0))")
''')
    write_fake(fake, "test-fake-hang", '''\
import sys, time
print("started and will never finish")
sys.stdout.flush()
time.sleep(600)
sys.exit(0)
''')
    # A child that starts a grandchild and then hangs: the timeout must not leave the grandchild running.
    write_fake(fake, "test-fake-hang-tree", '''\
import pathlib, subprocess, sys, time
child = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(600)"])
pathlib.Path(__file__).with_name("grandchild.pid").write_text(str(child.pid))
print("started a grandchild and will never finish")
sys.stdout.flush()
time.sleep(600)
sys.exit(0)
''')

    try:
        # --- H01 and H07: the same suite, differing only in its exit code -----------------------
        code, out, manifest = run_runner(fake, "test-fake-pass-exit7", log_root=logs)
        entry = suite_entry(manifest, "test-fake-pass-exit7")
        record("H01 exit code preserved", entry is not None and entry.get("exitCode") == 7,
               "recorded exit code: %s" % (entry.get("exitCode") if entry else "no manifest"))
        record("H01 PASS-with-exit-7 is refused", entry is not None and entry.get("accepted") is False)
        record("H01 runner exits nonzero", code != 0, "exit %d" % code)
        record("H01 refusal names the exit code",
               any("exited 7" in r for r in (entry or {}).get("reasons", [])),
               str((entry or {}).get("reasons")))

        code, out, manifest = run_runner(fake, "test-fake-pass", log_root=logs)
        entry = suite_entry(manifest, "test-fake-pass")
        record("H07 valid verdict and exit 0 is accepted", entry is not None and entry.get("accepted") is True)
        record("H07 runner exits zero", code == 0, "exit %d" % code)
        record("H07 exactly one case executed", manifest is not None and manifest.get("total") == 1,
               "total: %s" % (manifest or {}).get("total"))

        code, out, manifest = run_runner(fake, "test-fake-skip,test-fake-pass", log_root=logs)
        entry = suite_entry(manifest, "test-fake-skip")
        record("H07 a skipped check is counted in the manifest and the summary",
               code == 0 and entry is not None and entry.get("skippedChecks") == 1
               and manifest.get("skippedChecks") == 1
               and suite_entry(manifest, "test-fake-pass").get("skippedChecks") == 0
               and "[1 check(s) skipped, not passed]" in out and "skipped checks 1" in out,
               str(entry))

        # --- H02: a blocked-only run -------------------------------------------------------------
        code, out, manifest = run_runner(fake, "test-fake-blocked", log_root=logs)
        entry = suite_entry(manifest, "test-fake-blocked")
        record("H02 blocked status preserved", entry is not None and entry.get("kind") == "blocked",
               "kind: %s" % (entry or {}).get("kind"))
        record("H02 blocked-only run exits nonzero", code != 0, "exit %d" % code)
        record("H02 blocked run is not accepted", entry is not None and entry.get("accepted") is False)
        record("H02 blocked counted as blocked, not failed",
               manifest is not None and manifest.get("blocked") == 1,
               "blocked: %s failed: %s" % ((manifest or {}).get("blocked"), (manifest or {}).get("failed")))

        # --- H03: unknown suite names, refused before anything starts ----------------------------
        code, out, manifest = run_runner(fake, "test-fake-nosuchsuite", log_root=logs)
        record("H03 unknown suite refused", code == 2, "exit %d" % code)
        record("H03 refusal names the unknown suite", "test-fake-nosuchsuite" in out)
        record("H03 nothing ran", manifest is None or manifest.get("total") in (0, None),
               "manifest total: %s" % ((manifest or {}).get("total")))

        code, out, manifest = run_runner(fake, "test-fake-pass,test-fake-nosuchsuite", log_root=logs)
        for request in ("all", None):
            refused, _, _ = run_runner(fake, request, log_root=logs)
            record("H03 a request for all suites is refused: %s" % request, refused == 2, "exit %d" % refused)
        record("H03 valid plus unknown refused", code == 2, "exit %d" % code)
        record("H03 valid plus unknown refused before execution",
               manifest is None or manifest.get("total") in (0, None),
               "manifest total: %s" % ((manifest or {}).get("total")))

        # --- H04: zero cases and duplicate ids ---------------------------------------------------
        code, out, manifest = run_runner(fake, "test-fake-nosuchsuite1,test-fake-nosuchsuite2", log_root=logs)
        record("H04 zero matched cases refused", code == 2 and "unknown suite name" in out, "exit %d" % code)

        code, out, manifest = run_runner(fake, "test-fake-pass,test-fake-pass", log_root=logs)
        record("H04 duplicate case ids refused", code == 2, "exit %d" % code)
        record("H04 duplicate refusal names the duplicate", "duplicate" in out.lower())

        # --- H06: exit zero with no verdict ------------------------------------------------------
        code, out, manifest = run_runner(fake, "test-fake-silent", log_root=logs)
        entry = suite_entry(manifest, "test-fake-silent")
        record("H06 missing verdict refused", entry is not None and entry.get("accepted") is False)
        record("H06 refusal names the missing verdict",
               any("not an accepted pass" in r for r in (entry or {}).get("reasons", [])),
               str((entry or {}).get("reasons")))
        record("H06 runner exits nonzero", code != 0, "exit %d" % code)

        for name in ("test-fake-fail-then-pass", "test-fake-fail-quotes-pass", "test-fake-tool-text"):
            code, out, manifest = run_runner(fake, name, log_root=logs)
            entry = suite_entry(manifest, name)
            record("H06 %s is refused with exit 0" % name,
                   code != 0 and entry is not None and entry.get("accepted") is False and entry.get("exitCode") == 0,
                   str((entry or {}).get("verdict")))
        code, out, manifest = run_runner(fake, "test-fake-pass-quotes-blocked", log_root=logs)
        entry = suite_entry(manifest, "test-fake-pass-quotes-blocked")
        record("H07 a pass line that quotes other verdicts is accepted",
               code == 0 and entry is not None and entry.get("accepted") is True, str((entry or {}).get("reasons")))

        # --- H05: the timeout path ---------------------------------------------------------------
        code, out, manifest = run_runner(fake, "test-fake-hang", timeout_s=8, log_root=logs)
        entry = suite_entry(manifest, "test-fake-hang")
        record("H05 timeout is a state", entry is not None and entry.get("timedOut") is True)
        record("H05 timeout refused", entry is not None and entry.get("accepted") is False)
        record("H05 runner exits nonzero", code != 0, "exit %d" % code)
        record("H05 output retained", entry is not None and entry.get("logPath")
               and pathlib.Path(entry["logPath"]).is_file(),
               "logPath: %s" % (entry or {}).get("logPath"))
        if entry and entry.get("logPath") and pathlib.Path(entry["logPath"]).is_file():
            text = pathlib.Path(entry["logPath"]).read_text(encoding="utf-8", errors="replace")
            record("H05 partial output is in the log", "will never finish" in text)

        # --- H05: the catalog gives the deadline of a suite, and the override can only shorten it ---
        rows = [{"id": "test-fake-hang", "timeout_seconds": 2}, {"id": "test-fake-pass", "timeout_seconds": 90}]
        (fake / "catalog.json").write_text(json.dumps({"suites": rows}), encoding="utf-8")
        started = time.monotonic()
        code, out, manifest = run_runner(fake, "test-fake-hang", log_root=logs, timeout_s=500)
        elapsed = time.monotonic() - started
        entry = suite_entry(manifest, "test-fake-hang")
        record("H05 the catalog deadline stops a suite, and a longer override does not extend it",
               code != 0 and entry is not None and entry.get("timedOut") is True and elapsed < 120,
               "%.0f s" % elapsed)
        (fake / "catalog.json").unlink()

        # --- the child tree, not the machine ------------------------------------------------------
        unrelated = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(600)"])
        try:
            code, out, manifest = run_runner(fake, "test-fake-hang-tree", timeout_s=8, log_root=logs)
            pid_file = fake / "grandchild.pid"
            grandchild = int(pid_file.read_text()) if pid_file.is_file() else 0
            record("H05 the grandchild of the timed-out suite is stopped",
                   grandchild > 0 and not process_alive(grandchild), "pid %d" % grandchild)
            record("H05 an unrelated process keeps running", unrelated.poll() is None)
        finally:
            unrelated.kill()
            unrelated.wait()

        # --- the log is preserved for a passing suite too ----------------------------------------
        code, out, manifest = run_runner(fake, "test-fake-pass", log_root=logs)
        entry = suite_entry(manifest, "test-fake-pass")
        record("a passing suite keeps its log",
               entry is not None and entry.get("logPath") and pathlib.Path(entry["logPath"]).is_file())

    finally:
        shutil.rmtree(work, ignore_errors=True)

    if failures:
        print("")
        for problem in failures:
            print("  {0}".format(problem))
        print("RESULT: FAIL ({0} check(s))".format(len(failures)))
        return 1
    print("RESULT: PASS (the runner refuses every non-acceptance shape and accepts a real pass)")
    return 0


def process_alive(pid):
    """Whether a process with this id runs. A failed query is an error, not an absent process."""
    done = subprocess.run(
        [PWSH, "-NoProfile", "-Command",
         "if (Get-Process -Id %d -ErrorAction SilentlyContinue) { 'alive' } else { 'gone' }" % pid],
        capture_output=True, text=True, timeout=60)
    answer = done.stdout.strip()
    if answer not in ("alive", "gone"):
        raise RuntimeError("process query failed: %s" % done.stderr.strip()[:200])
    return answer == "alive"


if __name__ == "__main__":
    sys.exit(main())
