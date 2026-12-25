"""Offline test: the runner can build and test on the compatibility engine without changing the pin.

engine.lock.json can name two engine targets. The baseline is the supported pin. The optional compatibility
target is the next engine under test. `python Tools/execute-tests.py --engine-target compatibility` selects it
for the build, engine and fixture profiles only. From 2.0.0 the pin is Unreal 5.9.0 and the lock names no
compatibility target. This test makes sure that:

- a lock without a compatibility target refuses the compatibility target by name,
- a lock with a compatibility target keeps it unsupported and different from the pin,
- the request field is optional, so a baseline request is unchanged,
- packages, consumers and the offline profiles refuse the compatibility target,
- the engine lookup and the engine checks read the target only from the runner.

The cases with a compatibility target read a synthetic lock in a scratch folder. The test reads the source and
validates requests. It starts no engine.
"""

import importlib.util
import json
import os
import shutil
import subprocess
import sys
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "Tools"))

import tmcp_paths  # noqa: E402

failures = []


def check(label, condition, detail=""):
    print("  %s %s%s" % ("ok  " if condition else "FAIL", label, ("  " + detail) if detail and not condition else ""))
    if not condition:
        failures.append(label)


def load_runner():
    spec = importlib.util.spec_from_file_location("execute_tests", ROOT / "Tools/execute-tests.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def refused(runner, request):
    try:
        runner.validate_request(request)
    except ValueError as error:
        return str(error)
    return ""


#: A synthetic compatibility target for the cases that need one. It must differ from the pin in version and commit.
SYNTHETIC_TARGET = {"version": "5.10.0", "tag": "synthetic", "commit": "0" * 40, "supported": False}


def main():
    lock = json.loads((ROOT / "engine.lock.json").read_text(encoding="utf-8"))
    check("the lock file names the pin with a version and a full commit",
          isinstance(lock.get("version"), str) and len(lock.get("commit", "")) == 40)
    check("expected_engine gives the pin for the baseline",
          tmcp_paths.expected_engine("baseline") == (lock["version"], lock["commit"]))
    try:
        tmcp_paths.expected_engine("other")
        check("expected_engine refuses an unknown target", False)
    except ValueError:
        check("expected_engine refuses an unknown target", True)

    runner = load_runner()
    commit = subprocess.check_output(["git", "-C", str(ROOT), "rev-parse", "HEAD"], text=True).strip()
    digest = runner.identity(ROOT)
    catalog = json.loads((ROOT / "Tests/catalog.json").read_text(encoding="utf-8"))["suites"]
    suite = next(Path(s["path"]).stem for s in catalog if s["tier"] == "engine")

    def request(profile, suites=(), **extra):
        value = {"schema": 1, "commit": commit, "tree_digest": digest, "profile": profile,
                 "suites": list(suites), "max_seconds": 60}
        value.update(extra)
        return value

    if "compatibility_target" not in lock:
        try:
            tmcp_paths.expected_engine("compatibility")
            check("expected_engine refuses the compatibility target that the lock does not name", False)
        except ValueError as error:
            check("expected_engine refuses the compatibility target that the lock does not name",
                  "no compatibility target" in str(error), str(error))
        message = refused(runner, request("build", engine_target="compatibility"))
        check("the runner refuses the compatibility target that the lock does not name",
              "no compatibility target" in message, message)
        check("a baseline request is valid without a compatibility target", refused(runner, request("build")) == "")

    # The remaining cases need a compatibility target. They read a synthetic lock, or the real one if it names one.
    scratch = ROOT / ".local" / "test-engine-target" / uuid.uuid4().hex
    saved_repo = tmcp_paths.REPO
    if "compatibility_target" not in lock:
        scratch.mkdir(parents=True)
        (scratch / "engine.lock.json").write_text(
            json.dumps(dict(lock, compatibility_target=SYNTHETIC_TARGET)), encoding="utf-8")
        tmcp_paths.REPO = str(scratch)
    try:
        check_target(runner, request, suite)
    finally:
        tmcp_paths.REPO = saved_repo
        shutil.rmtree(scratch.parent, ignore_errors=True)

    source = (ROOT / "Tools/execute-tests.py").read_text(encoding="utf-8")
    drop = source.find("if not k.startswith('TURBOMCP_')")
    sets = source.find("env['TURBOMCP_ENGINE_TARGET']=target")
    check("the runner sets the engine target after it drops inherited TURBOMCP_ variables", 0 <= drop < sets)
    check("the runner report records the target and the missing support",
          "'engine_target':target" in source and "not certified" in source)
    doctor = (ROOT / "Tools/doctor.py").read_text(encoding="utf-8")
    check("doctor checks the commit of the selected target",
          "TURBOMCP_ENGINE_TARGET" in doctor and "expected_engine(target)" in doctor and "sha!=commit" in doctor)
    common = (ROOT / "Tools/common.ps1").read_text(encoding="utf-8")
    check("the PowerShell engine lookup uses the compatibility version only for that target",
          "$env:TURBOMCP_ENGINE_TARGET -eq 'compatibility'" in common
          and "$compatibility.Value.version" in common)
    check("the PowerShell engine lookup refuses a compatibility target that the lock does not name",
          "PSObject.Properties['compatibility_target']" in common and "names no compatibility target" in common)

    if failures:
        print("FAIL: %d check(s)" % len(failures))
        return 1
    print("PASS: the compatibility engine target is optional, explicit, checked and unsupported")
    return 0


def check_target(runner, request, suite):
    """The cases for a lock that names a compatibility target. tmcp_paths.REPO selects the lock file."""
    with open(os.path.join(tmcp_paths.REPO, "engine.lock.json"), encoding="utf-8") as handle:
        lock = json.load(handle)
    target = lock["compatibility_target"]
    check("the compatibility target has a version and a full commit",
          isinstance(target.get("version"), str) and len(target.get("commit", "")) == 40)
    check("the compatibility target is not supported", target.get("supported") is False)
    check("the compatibility target differs from the supported pin",
          target.get("commit") != lock["commit"] and target.get("version") != lock["version"])
    check("expected_engine gives the compatibility target",
          tmcp_paths.expected_engine("compatibility") == (target.get("version"), target.get("commit")))

    # The engine lookup picks the candidate whose version matches the target, and refuses the others.
    fake = ROOT / ".local" / "test-engine-target" / uuid.uuid4().hex
    saved = {name: os.environ.get(name) for name in ("TURBOMCP_ENGINE", "UE_ROOT", "TURBOMCP_ENGINE_TARGET")}
    try:
        (fake / "Engine/Build").mkdir(parents=True)
        major, minor, patch = (target["version"].split(".") + ["0", "0"])[:3]
        (fake / "Engine/Build/Build.version").write_text(json.dumps(
            {"MajorVersion": int(major), "MinorVersion": int(minor), "PatchVersion": int(patch)}), encoding="utf-8")
        os.environ["TURBOMCP_ENGINE"] = str(fake)
        os.environ.pop("UE_ROOT", None)
        os.environ.pop("TURBOMCP_ENGINE_TARGET", None)
        check("find_engine accepts the compatibility engine for its version",
              os.path.normcase(tmcp_paths.find_engine(expected_version=target["version"]))
              == os.path.normcase(str(fake)))
        try:
            tmcp_paths.find_engine()
            check("find_engine refuses the compatibility engine for the baseline", False)
        except RuntimeError as error:
            check("find_engine refuses the compatibility engine for the baseline",
                  str(error).startswith("no installed engine is version %s," % lock["version"]))
        # Suites call find_engine() without arguments. The runner's target variable selects the version.
        os.environ["TURBOMCP_ENGINE_TARGET"] = "compatibility"
        check("find_engine() follows the runner's compatibility target",
              os.path.normcase(tmcp_paths.find_engine()) == os.path.normcase(str(fake)))
        os.environ["TURBOMCP_ENGINE_TARGET"] = "other"
        try:
            tmcp_paths.find_engine()
            check("find_engine() refuses an unknown target", False)
        except ValueError:
            check("find_engine() refuses an unknown target", True)
    finally:
        for name, value in saved.items():
            if value is None:
                os.environ.pop(name, None)
            else:
                os.environ[name] = value
        shutil.rmtree(fake, ignore_errors=True)

    check("a baseline request without the field is valid", refused(runner, request("build")) == "")
    check("an explicit baseline target is valid",
          refused(runner, request("build", engine_target="baseline")) == "")
    check("the compatibility target is valid for a build",
          refused(runner, request("build", engine_target="compatibility")) == "")
    check("the compatibility target is valid for engine suites",
          refused(runner, request("engine", [suite], engine_target="compatibility")) == "")
    for profile, extra in (("package", {}), ("consumer", {"consumer_artifact": "x"}), ("fast", {}), ("offline", {})):
        message = refused(runner, request(profile, engine_target="compatibility", **extra))
        check("the %s profile refuses the compatibility target" % profile, "compatibility" in message, message)
    check("an unknown engine target is refused",
          "Unknown engine target" in refused(runner, request("build", engine_target="other")))


if __name__ == "__main__":
    sys.exit(main())
