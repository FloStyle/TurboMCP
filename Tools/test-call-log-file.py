# ACCEPTANCE ROW THIS SUITE CLAIMS TO PROVE: NONE (T-DBG-1 is claimed by `test-call-log`; this adds the file-level
# invariants T02 asks for, which no row names)
"""The call log file: a size is never a 0 that means "unknown", and a start with no end is still a record.

WHY THIS IS A SUITE AND NOT A READING
    T02's report was "Agent calls show 0 characters and 0 tokens", and the fix was to make an unmeasured size `null`
    in the log rather than a default `0` that reads as a measurement. *** THE LOG FILE IS THE ONE ARTEFACT A SUITE CAN
    READ THAT THE EDITOR'S OWN CODE WRITES, SO THIS CHECKS THE FILE RATHER THAN THE FUNCTIONS AROUND IT. ***

    AND IT IS THE CRASH CASE THAT MAKES IT WORTH RUNNING: *** A `start` RECORD WITH NO `end` IS THE CALL THAT WAS IN
    FLIGHT WHEN SOMETHING WENT WRONG. THE FILE MUST KEEP IT - a log that only records completed calls cannot name the
    call that killed the session, which is the whole reason the start record exists. ***

WHAT IT CHECKS
    1. THE FILE EXISTS AND HAS RECORDS. *** THE CALLS ARE MADE BY THIS SUITE, SO AN EMPTY FILE IS A FAILURE AND NOT A
       SKIP - A CHECK THAT PASSES WHEN IT FOUND NOTHING TO CHECK IS THE PASS THIS PROJECT BLOCKS SUITES FOR. ***
    2. every line is a JSON object, because the file is appended line by line and one malformed line would make every
       reader of it unreliable.
    3. NO ENGINE-SOURCED RECORD CARRIES A ZERO SIZE. `null` is the honest value for a size the engine's event does not
       carry; `0` is the value this suite exists to catch. *** THE CHECK IS CONDITIONAL ON AN ENGINE RECORD EXISTING
       AND THE SUITE SAYS SO RATHER THAN PASSING QUIETLY WHEN THERE IS NONE. ***
    4. Each plugin `start` of this run has its own `end`, with the same session, toolset and tool.
"""

import json
import os
import pathlib
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from tmcp import READ_TOOLSET, Session  # noqa: E402

ROOT = pathlib.Path(__file__).resolve().parents[1]
LOG_NAME = "TurboMCPCalls.jsonl"
ASSET = "/Game/Tests/BP_NodeTest"

failures = []


def check(name, ok, detail=""):
    print("  %-4s %s%s" % ("ok" if ok else "FAIL", name, ("  " + detail) if detail else ""))
    if not ok:
        failures.append(name)


def find_log():
    """The log, wherever the project put it. The path is `Saved/Logs/TurboMCPCalls.jsonl` under the project."""
    for candidate in ROOT.glob("*/Saved/Logs/" + LOG_NAME):
        return candidate
    return None


def unpaired(records):
    """The plugin records of `records` without a partner: (starts without an end, ends without a start).

    The engine writes only ends, so its records take no part.
    """
    waiting, startless = {}, []
    for record in records:
        if record.get("source") != "plugin":
            continue
        key = (record.get("session"), record.get("toolset"), record.get("tool"))
        if record.get("phase") == "start":
            waiting.setdefault(key, []).append(record)
        elif record.get("phase") == "end":
            if waiting.get(key):
                waiting[key].pop()
            else:
                startless.append(record)
    return [record for left in waiting.values() for record in left], startless


def main():
    sample = [dict(source="plugin", phase=phase, tool=tool)
              for phase, tool in (("start", "A"), ("start", "B"), ("end", "B"))]
    check("the pair rule finds a lost end before the end of another call",
          unpaired(sample) == ([sample[0]], []) and unpaired(sample[1:]) == ([], []))

    session = Session()
    # The 5.9.0 MCP server answers a tools/call without an initialized session with HTTP 400.
    session.connect()

    # Records of earlier runs prove nothing about this run.
    log = find_log()
    offset = log.stat().st_size if log else 0

    # Make the calls this suite then reads. Five, as T02's verify step asks, and each one is a real tool call.
    for index in range(5):
        session.call(READ_TOOLSET, "ReadTurboMCPBlueprintLoad",
                     {"assets": ASSET, "detail": "manifest", "graphFilter": "",
                      "format": "json", "tokenBudget": ""})

    log = find_log()
    check("the log file exists where the code says it writes", log is not None,
          str(log) if log else "looked for */Saved/Logs/" + LOG_NAME)
    if log is None:
        print("")
        print("RESULT: FAIL (no log file, so nothing below could be checked)")
        return 1

    # A smaller file means that the log rotated during the calls, so this run started in the previous file.
    data = log.read_bytes()
    data = data[offset:] if len(data) >= offset else log.with_name(LOG_NAME + ".1").read_bytes()[offset:] + data
    lines = [line for line in data.decode("utf-8", errors="replace").splitlines() if line.strip()]
    check("this run added records to the file", len(lines) > 0, "%d line(s)" % len(lines))
    if not lines:
        print("")
        print("RESULT: FAIL (the log is empty after five calls)")
        return 1

    records = []
    malformed = 0
    for line in lines:
        try:
            records.append(json.loads(line))
        except ValueError:
            malformed += 1
    check("every line is a JSON object", malformed == 0, "%d malformed" % malformed)

    # 3. The fix: an engine-sourced record has no size, and says so with null.
    engine = [r for r in records if r.get("source") == "engine"]
    zero_sizes = [r for r in engine
                  if r.get("result_chars") == 0 or r.get("token_estimate") == 0]
    if engine:
        check("no engine-sourced record reports a size of zero", not zero_sizes,
              "%d with a zero out of %d" % (len(zero_sizes), len(engine)))
        check("and the engine-sourced records carry null instead",
              all(r.get("result_chars") is None for r in engine),
              "result_chars values: %s" % sorted({repr(r.get("result_chars")) for r in engine}))
    else:
        # Not a silent pass: the run says which half of the check it could not make.
        print("  --   no engine-sourced record in this file, so the null-instead-of-zero check was not exercised")

    # 4. Each start has its own end, and each end its own start.
    orphans, startless = unpaired(records)
    names = lambda rows: "; ".join("%s.%s" % (row.get("toolset"), row.get("tool")) for row in rows[:3])
    check("each plugin start has its own end", not orphans, names(orphans))
    # The call that switches recording on writes only its end, because the log was off at its start.
    startless = [row for row in startless if row.get("tool") != "EditTurboMCPCallLog"]
    check("each plugin end has its own start", not startless, names(startless))
    for phase in ("start", "end"):
        own = [row for row in records if row.get("source") == "plugin" and row.get("phase") == phase
               and row.get("tool", "").endswith("ReadTurboMCPBlueprintLoad")]
        check("the five calls of this suite left five %s records" % phase, len(own) == 5, "%d" % len(own))

    # *** AND THE RECORD THE AGENT'S PATH COULD NOT PRODUCE BEFORE THIS ROUND. *** A start record with
    # the arguments is the whole of `T02`'s `done when` 1, and asserting its PRESENCE is what stops
    # this suite passing on a build where the recorder silently did not install - the failure mode a
    # purely conditional check cannot see.
    plugin_starts = [r for i, r in enumerate(records)
                     if r.get("phase") == "start" and r.get("source") == "plugin"]
    check("a plugin start record exists, which is what the agent's path now writes",
          len(plugin_starts) > 0, "%d plugin start(s)" % len(plugin_starts))
    check("and it carries the arguments, which is what the record is for",
          all(r.get("arguments") for r in plugin_starts),
          "%d of %d with arguments" % (sum(1 for r in plugin_starts if r.get("arguments")),
                                       len(plugin_starts)))
    # The plugin's own end record carries a REAL size, where the engine's carries `null` - that
    # difference is `done when` 2, measured at the tool boundary.
    plugin_ends = [r for i, r in enumerate(records)
                   if r.get("phase") == "end" and r.get("source") == "plugin"]
    check("a plugin end record carries a measured size rather than null",
          len(plugin_ends) > 0 and all(r.get("result_chars") is not None for r in plugin_ends),
          "%d plugin end(s)" % len(plugin_ends))

    print("")
    if failures:
        print("RESULT: FAIL (%d check(s) failed: %s)" % (len(failures), ", ".join(failures)))
        return 1
    print("RESULT: PASS (%d record(s): every line parses, no zero stands for an unknown size, and no start was lost)"
          % len(records))
    return 0


if __name__ == "__main__":
    sys.exit(main())
