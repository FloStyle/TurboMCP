"""Static guard for the epic_5_9 routing statuses in docs/audit/tool-routing.json.

Rules checked here:
- every epic_5_9 status is a known value, and the status legend defines it;
- a source-mapped row names native tools and has reviewable evidence;
- a native tool name is a bare MCP meta-tool or <Module>.<Class>.<Tool>;
- no row claims a preference without evidence;
- the validator in Tools/validate-repo.py refuses an unknown status.
"""

import importlib.util
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ROUTING = ROOT / "docs/audit/tool-routing.json"
VALIDATOR = ROOT / "Tools/validate-repo.py"
STATUSES = {"unverified", "no-native-tool-found", "partial-native-tools-found", "source-mapped"}
META_TOOLS = {"list_toolsets", "describe_toolsets", "describe_tools", "call_tool"}
NAME_RE = re.compile(r"^[A-Za-z_]\w*\.[A-Za-z_]\w*\.[A-Za-z_]\w*$")

failures = []


def check(label, condition):
    print("  %s %s" % ("ok  " if condition else "FAIL", label))
    if not condition:
        failures.append(label)


def main():
    data = json.loads(ROUTING.read_text(encoding="utf-8"))
    rows = data["tools"]
    legend = data["source_comparison"]["status_legend"]

    unknown = sorted(r["tool"] for r in rows if r["epic_5_9"]["status"] not in STATUSES)
    check("every epic_5_9 status is a known value", not unknown)
    undefined = sorted({r["epic_5_9"]["status"] for r in rows} - set(legend))
    check("the status legend defines every status in use", not undefined)

    mapped = [r for r in rows if r["epic_5_9"]["status"] == "source-mapped"]
    check("source-mapped rows exist (%d)" % len(mapped), len(mapped) > 0)
    check("every source-mapped row names native tools and has evidence",
          all(r["epic_5_9"]["equivalent_tools"] and r.get("evidence") for r in mapped))

    bad_names = sorted({n for r in mapped for n in r["epic_5_9"]["equivalent_tools"]
                        if n not in META_TOOLS and not NAME_RE.match(n)})
    check("every source-mapped native name is <Module>.<Class>.<Tool> or a meta-tool", not bad_names)
    for name in bad_names[:10]:
        print("       %s" % name)

    check("no row claims a preference without evidence",
          all(r["preference"] not in ("prefer-turbomcp", "prefer-native") or r.get("evidence") for r in rows))

    validator = VALIDATOR.read_text(encoding="utf-8")
    check("validate-repo.py checks the epic_5_9 status against the known values and the legend",
          "'source-mapped'" in validator and "status not in legend" in validator)

    # Load the validator to make sure the file still compiles after the change.
    spec = importlib.util.spec_from_file_location("validate_repo", VALIDATOR)
    module = importlib.util.module_from_spec(spec)
    try:
        spec.loader.exec_module(module)
        loaded = hasattr(module, "main")
    except Exception as exc:  # A syntax error must fail this test, not crash it.
        print("       %s" % exc)
        loaded = False
    check("validate-repo.py loads", loaded)
    if loaded:
        native = "".join('IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTest,\n "%s", Flags)' % name
                         for name in ("TurboMCP.A.Whole", "TurboMCP.B.Joined", "TurboMCP.C.Missing"))
        scripts = ['run("TurboMCP.A.Whole")', '["TurboMCP.B." + name for name in ("Joined",)]', '"Missing"']
        check("a native test that no suite starts is found",
              module.unreached_native_tests(native, scripts) == ["TurboMCP.C.Missing"])

    if failures:
        print("FAIL: %d check(s)" % len(failures))
        return 1
    print("PASS: %d routing rows, %d source-mapped" % (len(rows), len(mapped)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
