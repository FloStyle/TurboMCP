#!/usr/bin/env python3
# Acceptance: T-DBG-2 is partial; pin-value capture is not implemented.
"""Exercise trace controls, disk preservation and an observed hit in the owned PIE fixture.
Does not prove all Blueprint instrumentation, worker-thread delivery or buffer overflow behavior.
"""

import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from tmcp import Session  # noqa: E402

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
READ_TOOLSET = "TurboMCP.TurboMCPReadToolset"
EDIT_TOOLSET = "TurboMCP.TurboMCPEditToolset"

# Arm resolves each ID to a node of a loaded graph (issue #57), so the suite reads real IDs from this fixture
# at run time. The read also loads the asset.
ASSET = "BP_NodeTest"
GRAPH = "EventGraph"
# A complete ID that names no asset. Arm must refuse it rather than record zero hits forever.
UNKNOWN_NODE = "BP_TurboMCPNoSuchTraceAsset:EventGraph:abcdef"

failures = []
checks = 0


def check(name, ok, detail=""):
    global checks
    checks += 1
    if ok:
        print("  ok   %s  %s" % (name, detail))
    else:
        print("  FAIL %s  %s" % (name, detail))
        failures.append(name)


def run_native(session, name):
    """Run one native automation test and check its pinned report."""
    import runpy
    support = runpy.run_path(os.path.join(os.path.dirname(os.path.abspath(__file__)), "test-widget-roundtrip.py"))
    session.call(support["AUTO_TOOLSET"], "DiscoverTests", {})
    raw = session.call(support["AUTO_TOOLSET"], "RunTests", {"testNames": [name]})
    print(str(raw)[:900])
    try:
        support["parse_run_tests_report"](raw, name)
    except (ValueError, TypeError) as exc:
        check("the native test %s passes" % name, False, str(exc)[:240])
    else:
        check("the native test %s passes" % name, True)


def arm(session, node_id):
    return session.call(EDIT_TOOLSET, "EditTurboMCPTrace", {"action": "arm", "nodeId": node_id})


def clear(session, node_id=""):
    return session.call(EDIT_TOOLSET, "EditTurboMCPTrace", {"action": "clear", "nodeId": node_id})


def status(session, action="status"):
    return session.call(READ_TOOLSET, "ReadTurboMCPTrace", {"action": action, "nodeId": ""})


def armed_count(text):
    """The number of armed points, PARSED rather than matched as a sentence."""
    m = re.search(r"(\d+) armed point\(s\)", text)
    return int(m.group(1)) if m else None


def hit_count(text):
    m = re.search(r"(\d+) recorded hit\(s\)", text)
    return int(m.group(1)) if m else None


def parsed_hits(text):
    """
    The hit count, PARSED from the tool's own number rather than matched as a sentence.

    A named alias of `hit_count` because the trace section reads better with it: what is being asserted there
    is that the number is NON-ZERO, and a check that matched the word "hit" would pass on zero.
    """
    return hit_count(text)


def node_ids(session, blueprint_name):
    """
    The short-form node ids of a Blueprint's event graph, in reader order, read through `R-GRAPH-LOAD`.

    THE NODE IDS ARE PARSED FROM THE READER rather than pinned, because a pinned id would break the moment the
    fixture was rebuilt - and a fixture is meant to be rebuilt. The read also loads the asset, which arm needs.

    Returns an empty list when the Blueprint or its graph cannot be read, so the caller can FAIL rather than
    skip: a fixture that went missing must not turn into a silent pass.
    """
    text = session.call(READ_TOOLSET, "ReadTurboMCPGraphLoad",
                        {"asset": blueprint_name, "graphName": "EventGraph",
                         "detail": "bodies", "format": "", "revision": "", "entryFilter": ""})
    if text.startswith("error:"):
        print("    reading %s failed: %s" % (blueprint_name, text[:160]))
        return []
    # The ids look like `BP_TurboMCPTestLog:EventGraph:914137`, alone or inside the long form.
    found = []
    for match in re.findall(r"(%s:EventGraph:[0-9a-fA-F]+)" % re.escape(blueprint_name), text):
        if match not in found:
            found.append(match)
    if not found:
        print("    no node id found in %s: %s" % (blueprint_name, text[:300]))
    return found


def probe_node_id(session, blueprint_name):
    """
    One armable node id out of the PIE fixture's Blueprint, or None.

    The entry node that carries an exec chain is the node that runs when the world starts. The reader
    lists every event, and an event with no exec chain, such as an unused ReceiveActorBeginOverlap, never
    fires in the fixture, so an event that the reader marks as having no exec chain is skipped.
    """
    text = session.call(READ_TOOLSET, "ReadTurboMCPGraphLoad",
                        {"asset": blueprint_name, "graphName": "EventGraph",
                         "detail": "bodies", "format": "", "revision": "", "entryFilter": ""})
    lines = text.splitlines()
    pattern = re.compile(r"(%s:EventGraph:[0-9a-fA-F]+)" % re.escape(blueprint_name))
    for index, line in enumerate(lines):
        match = pattern.search(line)
        if not match or not line.lstrip().startswith("(event"):
            continue
        following = lines[index + 1] if index + 1 < len(lines) else ""
        if "has no exec chain" not in following:
            return match.group(1)
    found = node_ids(session, blueprint_name)
    return found[0] if found else None


def long_form(session, short_id):
    """The long form of a node id, as `ReadTurboMCPNodeResolve` prints it, or None."""
    text = session.call(READ_TOOLSET, "ReadTurboMCPNodeResolve", {"nodeIds": short_id})
    asset, rest = short_id.split(":", 1)
    m = re.search(r"^(/\S*\.%s:%s)\s*$" % (re.escape(asset), re.escape(rest)), text, re.M)
    if not m:
        print("    no long form found for %s: %s" % (short_id, text[:300]))
        return None
    return m.group(1)


def exceptions_reached(text):
    m = re.search(r"(\d+) script exception\(s\) have reached this module", text)
    return int(m.group(1)) if m else None


def asset_fingerprint(path):
    st = os.stat(path)
    with open(path, "rb") as handle:
        import hashlib
        return (st.st_size, st.st_mtime_ns, hashlib.md5(handle.read()).hexdigest())


def main():
    session = Session()
    session.connect()

    # CLEARED ON THE WAY IN AS WELL AS OUT. A suite that owns an in-memory registry must start from a known
    # state, or a run killed part-way leaves points armed and the next run's counts are wrong. This project
    # has recorded that rule three times and paid for it twice.
    drained = clear(session, "")
    print("=== the registry is cleared before anything is judged ===")
    print(drained)
    print()
    check("clearing everything answers with the word cleared",
          drained.startswith("cleared:"), drained[:100])
    # Issue #56: a clear on a fresh editor must not subscribe, because a subscription slows every Blueprint node.
    fresh = status(session)
    check("clear does not subscribe the module to trace events",
          fresh.startswith("trace: not subscribed"), fresh[:120])
    # Issues #56 and #57: subscription lifecycle, both ID forms and collapsed graphs, on a transient fixture.
    run_native(session, "TurboMCP.Trace.SubscriptionLifecycle")
    run_native(session, "TurboMCP.Trace.Attribution")

    asset_path = os.path.join(REPO, "TestProject", "Content", "Tests", "%s.uasset" % ASSET)
    before = asset_fingerprint(asset_path) if os.path.isfile(asset_path) else None

    fixture_ids = node_ids(session, ASSET)
    if len(fixture_ids) < 2:
        check("the fixture Blueprint exposes two node ids to arm", False,
              "found %s in %s" % (fixture_ids, ASSET))
        print("RESULT: FAIL (%d) -> %s" % (len(failures), ", ".join(failures)))
        return 1
    real_node, second_node = fixture_ids[0], fixture_ids[1]
    real_long = long_form(session, real_node)
    check("the reader gives the long form of the fixture node", real_long is not None, str(real_long))

    print()
    print("=== AN ID THAT NAMES NO LOADED NODE IS REFUSED (issue #57) ===")
    unknown = arm(session, UNKNOWN_NODE)
    print(unknown)
    print()
    check("arming an unknown ID is refused and arms nothing",
          unknown.startswith("error:") and "no point was armed" in unknown and UNKNOWN_NODE in unknown,
          unknown[:200])
    check("a refused arm does not subscribe", status(session).startswith("trace: not subscribed"))

    print()
    print("=== ARMING, AND THE CLAIM THAT IT CHANGES NO ASSET ===")
    out = arm(session, real_node)
    print(out)
    print()
    check("arming is accepted", out.startswith("armed:"), out[:120])
    check("arming names the matched long form and the instrumentation limits",
          real_long is not None and real_long in out and "Zero hits do not prove" in out, out)
    check("clear reports irreversible trace-history removal", "cannot be restored with Undo" in drained, drained)
    check("it reports the point it added", "added 1 point" in out, out[:120])
    armed_state = status(session)
    check("an armed point subscribes the module", armed_state.startswith("trace: SUBSCRIBED"), armed_state[:120])
    check("arming describes graph, compile and save effects",
          "no graph nodes were added" in out and "no compile or save was requested" in out, out[-200:])

    # THE FINGERPRINT IS THE INDEPENDENT WITNESS. A tool's own sentence about not writing is not evidence; the
    # asset's size, mtime and hash are.
    if before is not None:
        after = asset_fingerprint(asset_path)
        check("the ASSET is byte-identical after arming, proved by size, mtime and MD5",
              before == after, "before %s after %s" % (before, after))
    else:
        check("the ASSET is byte-identical after arming, proved by size, mtime and MD5",
              False, "asset not found at %s" % asset_path)

    print()
    print("=== ARM IS IDEMPOTENT, so arming twice cannot double-count ===")
    again = arm(session, real_node)
    print(again)
    print()
    check("arming an already-armed point says so rather than adding a second",
          "0 point(s)" in again and "1 were already armed" in again, again[:140])
    if real_long is not None:
        # Issue #57: node find prints the long form. It must name the same point as the short form.
        same = arm(session, real_long)
        check("the long form names the point that the short form armed",
              "0 point(s)" in same and "1 were already armed" in same, same[:140])

    print()
    print("=== THE READ TOOL CANNOT ARM OR CLEAR ===")
    # `R-TRACE` is in the Read toolset, which by this project's design must be unable to change anything. A
    # read tool that silently honoured an arm request would break that promise while looking helpful.
    attempted = status(session, action="arm")
    print(attempted[:400])
    print()
    check("R-TRACE REFUSES an arm request by name rather than performing it",
          attempted.startswith("error:") and "does not perform it" in attempted, attempted[:160])
    check("the refusal points at the tool that CAN do it",
          "EditTurboMCPTrace" in attempted, attempted[:200])
    check("and it returns the current state rather than only an error",
          "armed point(s)" in attempted, attempted[-200:])

    print()
    print("=== THE REFUSALS NAME WHAT IS WRONG ===")
    # EACH ASSERTS ITS OWN SENTENCE. A prefix-only check would pass on a tool that refused everything with one
    # generic message, which is the unfailable-assertion failure this project has recorded.
    invalid_read = status(session, action="wat")
    check("invalid read action recommends the status action",
          invalid_read.startswith("error:") and "Action=status" in invalid_read,
          invalid_read[:200])
    empty_read = status(session, action="   ")
    check("whitespace action reads status", empty_read.startswith("trace:"), empty_read[:200])

    bad_action = session.call(EDIT_TOOLSET, "EditTurboMCPTrace",
                              {"action": "wat", "nodeId": real_node})
    print(bad_action)
    check("an unknown action is refused and the real actions are named",
          bad_action.startswith("error:") and "arm, clear or status" in bad_action, bad_action[:140])

    no_id = session.call(EDIT_TOOLSET, "EditTurboMCPTrace", {"action": "arm", "nodeId": ""})
    print(no_id)
    check("arming with no node ID is refused, and the reason is about the CONSEQUENCE",
          no_id.startswith("error:") and "cannot be matched by anything" in no_id, no_id[:200])

    print()
    print("=== CLEAR IS EXACT: it takes its own point's hits and leaves the other's ===")
    arm(session, second_node)
    two = status(session)
    print(two)
    print()
    check("two points are armed", armed_count(two) == 2, "parsed %s" % armed_count(two))

    # The long form clears the point that the short form armed.
    one = clear(session, real_long or real_node)
    print(one)
    print()
    check("clearing one point removes exactly one",
          one.startswith("cleared:") and "removed 1 of 1" in one, one[:140])
    remaining = status(session)
    check("the OTHER point is still armed", armed_count(remaining) == 1,
          "parsed %s" % armed_count(remaining))
    check("and the cleared point is gone from the report", real_node not in remaining,
          remaining[:200])

    print()
    print("=== WHAT THE TOOL SAYS ABOUT ITS OWN MECHANISM, WHICH IS THE HONEST ZERO ===")
    # THE SUBSCRIPTION STATE IS REPORTED, so a zero can never be ambiguous between "nothing ran" and "the
    # trace is off". This is the check that would have caught a subscription that never registered.
    said = status(session)
    print(said[:600])
    print()
    check("the subscription state is reported, not left to be assumed",
          "SUBSCRIBED" in said or "not subscribed" in said, said[:120])
    check("THE ENGINE HAS NEVER CALLED THIS MODULE, AND THE TOOL SAYS SO PLAINLY",
          exceptions_reached(said) == 0
          and "NOT demonstrated" in said,
          "exceptions reached: %s" % exceptions_reached(said))
    check("the hit count is PARSED and reported as a number",
          hit_count(said) is not None, "parsed %s" % hit_count(said))
    check("it explains what a zero means rather than leaving a bare 0",
          "does not prove the nodes did not execute" in said, said[-300:])

    print()
    print("=== PUT BACK WHAT WAS TAKEN ===")
    final = clear(session, "")
    print(final)
    print()
    check("the registry is empty at the end, so the suite is re-runnable",
          armed_count(status(session)) == 0, status(session)[:160])
    unsubscribed = status(session)
    check("clearing the last point removes the subscription",
          unsubscribed.startswith("trace: not subscribed") and "removed" in final, unsubscribed[:160])

    print()
    print("  THE HIT IS NOW OBSERVABLE, AND THIS SUITE PROVES IT RATHER THAN ASSERTING IT.")
    #
    # MEASURED, BEFORE THE FIXTURE EXISTED: `TestProject/Content` held NO `.umap`, so PIE ran the engine's
    # empty `/Temp/UEDPIE_0_Untitled_1` world, NOTHING executed Blueprint code, and the subscriber was never
    # seen to fire. That is why this suite said so in its own result line.
    #
    # `/Game/Tests/TurboMCPTestMap` NOW EXISTS and carries a Blueprint actor whose `ReceiveBeginPlay` runs a
    # `PrintString` node. The hit was observed by hand first:
    #
    #     1 armed point(s), 2 recorded hit(s)
    #     BP_TurboMCPTestLog:EventGraph:914137 : 2 hit(s)
    #
    # A NATIVE actor can never make the delegate fire - only the Blueprint VM raises the exception - which is
    # the whole reason the fixture needed a Blueprint and not just a placed C++ actor.
    #
    # THE CHECK BELOW IS DELIBERATELY A REAL ONE. It arms a point on a node in that Blueprint, plays the map,
    # and requires a NON-ZERO hit count, so a regression that broke the subscription would fail here instead of
    # being reported as "not observable".
    trace_map = "/Game/Tests/TurboMCPTestMap"
    probe_graph = "BP_TurboMCPTestLog"
    probe_node = probe_node_id(session, probe_graph)

    if probe_node is None:
        check("the trace fixture's Blueprint exposes a node to arm", False,
              "no node id found in %s - the PIE test map fixture is missing" % probe_graph)
    else:
        print("    the fixture node is %s" % probe_node)
        # Issue #57: arm the long form that node find prints. The short form names the same point.
        probe_long = long_form(session, probe_node)
        check("the reader gives the long form of the probe node", probe_long is not None, str(probe_long))
        probe_armed = arm(session, probe_long or probe_node)
        check("the probe node is armed", probe_armed.startswith("armed: added 1 point"), probe_armed[:160])

        started = session.call(READ_TOOLSET, "ReadTurboMCPPlayCheck",
                               {"seconds": "5", "map": trace_map})
        print("    %s" % started.splitlines()[0][:150])
        check("a play session over the fixture map was requested",
              started.startswith("pending:") or "already playing" in started, started[:180])

        # THE ENGINE'S OWN TEARDOWN IS WAITED FOR rather than slept through, because the hits are recorded
        # while the world runs. A fixed sleep would be either too short or wasted.
        import time as _time  # noqa: PLC0415
        final_run = ""
        deadline = _time.time() + 120
        while _time.time() < deadline:
            final_run = session.call(READ_TOOLSET, "ReadTurboMCPPlayCheck", {"seconds": "", "map": ""})
            if "played for" in final_run:
                break
            _time.sleep(2)
        print(final_run[:400])

        after = status(session)
        hits = parsed_hits(after)
        check("THE ARMED NODE RAN, so the subscriber fires", hits is not None and hits > 0,
              "hit count parsed as %s from: %s" % (hits, after[:220]))
        check("the hit names the node it matched", probe_node in after, after[:300])
        check("a tracepoint exception reached this module", "Tracepoint" in after, after[:300])

        check("hits identify the executing instance", "context=" in after and "BP_TurboMCPTestLog" in after, after)
        check("trace output names measurement limits", "pin values are not captured" in after and "not UTC" in after, after)
        clear(session)
        # Issue #56: arm, play, clear must leave no subscription, so play speed returns without a restart.
        played_then_cleared = status(session)
        check("arm, play and clear leave the module unsubscribed",
              played_then_cleared.startswith("trace: not subscribed")
              and exceptions_reached(played_then_cleared) == 0,
              played_then_cleared[:200])

    print()
    if failures:
        print("RESULT: FAIL (%d) -> %s" % (len(failures), ", ".join(failures)))
        return 1
    print("RESULT: PASS (%d check(s) run, 0 SKIPPED)" % checks)
    return 0


if __name__ == "__main__":
    sys.exit(main())
