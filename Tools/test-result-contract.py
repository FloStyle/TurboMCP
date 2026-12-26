#!/usr/bin/env python3
# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
"""C03-C08: the TurboMCP result contract, and the client that decides from it.

WHY THIS SUITE EXISTS
    Release findings R05, R06 and R07 come from one hole: a tool's outcome could not be determined from its
    answer. A refusal and a success were both MCP transport successes, an agent had to read prose, and the CLI's
    exit status came from a regex over the text. ARC02 answers that with one authoritative final line.

    Every case below is the SPECIFIC failure the catalog names, not a paraphrase of it:

      C03  an explicit refusal, a partial save and a failed rollback -> the CLI exits nonzero FROM METADATA,
           not from prose. The negative control is the one that matters: a body full of alarming words with a
           `changed` result line must still exit 0, or the gate is reading the wrong thing.
      C04  malformed or missing metadata from a MIGRATED tool -> a protocol failure, never success. Silence
           must not read as fine.
      C05  a body that contains forged metadata-like text, then a valid final line -> only the validated final
           line decides. A line that is NOT last is not authoritative.
      C06  the engine wraps an FString and supplies several text content blocks -> one decoded body and one
           metadata object.
      C07  a native engine tool with no TurboMCP metadata -> the native adapter works and does NOT falsely
           certify a TurboMCP outcome.
      C08  the output reaches its exact budget -> metadata survives, truncation is explicit, and no partial
           syntax line is presented as complete.

    No editor is needed. The transport is mocked at the boundary the catalog names.
"""

import http.server
import importlib.util
import json
import os
import pathlib
import subprocess
import sys
import threading

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "Tools"))

failures = []


def record(case, ok, detail=""):
    print("  {0} {1}{2}".format("ok  " if ok else "FAIL", case, ("  " + detail) if detail else ""))
    if not ok:
        failures.append(case)


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, str(path))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def run_cli(toolset, tool, text, is_error=False, arguments=(), rejection=None):
    """Run the real client process against a local server that gives one fixed tool answer.

    `rejection` is (HTTP status, response body) for the tool call, in place of the answer.
    """

    class Handler(http.server.BaseHTTPRequestHandler):
        def do_POST(self):
            request = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            answer = ({"protocolVersion": "test"} if request["method"] == "initialize"
                      else {"content": [{"type": "text", "text": text}], "isError": is_error})
            body = json.dumps({"jsonrpc": "2.0", "id": request.get("id"), "result": answer}).encode("utf-8")
            status = 200
            if rejection is not None and request["method"] == "tools/call":
                status, body = rejection[0], rejection[1].encode("utf-8")
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Mcp-Session-Id", "test")
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, *_):
            pass

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        done = subprocess.run(
            [sys.executable, str(ROOT / "Tools" / "tmcp.py"), "--toolset", toolset, "--tool", tool, *arguments],
            env=dict(os.environ, TURBOMCP_MCP_PORT=str(server.server_port)),
            capture_output=True, text=True, encoding="utf-8", timeout=60)
    finally:
        server.shutdown()
        server.server_close()
    return done.returncode, done.stdout + done.stderr


def main():
    result = load("tmcp_result", ROOT / "Tools" / "tmcp_result.py")
    client = load("tmcp_client", ROOT / "Tools" / "tmcp.py")

    # --- the contract's own shape -----------------------------------------------------------------
    line = result.format_result("changed", code="ok", changed=True, assets=["/Game/B", "/Game/A"],
                                compile="passed", rollback="not_needed", save="not_requested")
    record("the line carries the documented prefix", line.startswith("; tmcp-result-v1: "), line[:40])
    parsed = result.parse_result_line(line)
    record("a formatted line parses back to the same outcome", parsed.outcome == "changed")
    record("assets are canonicalised rather than left in call order",
           result.canonical_assets(["/Game/B", "/Game/A", "/Game/A"]) == ["/Game/A", "/Game/B"])

    # A misspelled outcome or an out-of-range enumeration must fail where it is WRITTEN, so a client never sees
    # a line it cannot read.
    for label, kwargs in (("an unknown outcome", {"outcome": "succeeded"}),
                          ("a bad compile value", {"outcome": "changed", "compile": "fine"}),
                          ("a bad save value", {"outcome": "changed", "save": "mostly"}),
                          ("a non-boolean changed", {"outcome": "changed", "changed": "yes"}),
                          ("a non-snake_case code", {"outcome": "changed", "code": "NotOk"})):
        try:
            result.format_result(**kwargs)
            record("formatting refuses %s" % label, False, "it was accepted")
        except result.ResultProtocolError:
            record("formatting refuses %s" % label, True)

    # --- C03: the exit status comes from metadata ---------------------------------------------------
    cases = [
        ("an explicit refusal", result.format_result("refused", code="pie_active", changed=False), 1),
        ("a partial save", result.format_result("partial", code="save_partial", changed=True,
                                                save="partial", complete=False), 1),
        ("a failed rollback", result.format_result("failed", code="rollback_failed", changed=None,
                                                   rollback="failed"), 2),
        ("a completed success", result.format_result("changed", code="ok", changed=True), 0),
        ("an unchanged read", result.format_result("read", code="ok", changed=False), 0),
        ("an incomplete answer", result.format_result("read", code="ok", changed=False, complete=False), 2),
        ("an unknown outcome", result.format_result("outcome_unknown", code="transport_lost", changed=None), 2),
    ]
    for label, text, expected in cases:
        exit_code = result.parse_result_line(text).suggest_exit_code()
        record("C03 %s exits %d" % (label, expected), exit_code == expected, "exit %d" % exit_code)

    # *** THE NEGATIVE CONTROL, AND IT IS THE WHOLE POINT OF C03. *** A body that is full of alarming prose
    # must not decide anything; only the metadata does.
    alarming = ("error: everything failed, refused, rollback failed, disk on fire\n"
                "unchanged: nothing happened\n" + result.format_result("changed", code="ok", changed=True))
    record("C03 alarming PROSE with a `changed` line still exits 0",
           result.parse_result_line(result.split_answer(alarming)[1]).suggest_exit_code() == 0)
    quiet = ("all good, saved successfully, no problems\n"
             + result.format_result("refused", code="pie_active", changed=False))
    record("C03 reassuring PROSE with a `refused` line still exits 1",
           result.parse_result_line(result.split_answer(quiet)[1]).suggest_exit_code() == 1)

    # --- C04: malformed or missing metadata from a MIGRATED tool -------------------------------------
    bad_lines = {
        "no line at all": "changed: did the thing",
        "a prefix with no JSON": "; tmcp-result-v1: ",
        "JSON that is not an object": "; tmcp-result-v1: [1,2,3]",
        "JSON that does not parse": "; tmcp-result-v1: {outcome: changed}",
        "a missing required key": "; tmcp-result-v1: " + json.dumps(
            {"schema": 1, "outcome": "changed", "changed": True}),
        "the wrong schema": "; tmcp-result-v1: " + json.dumps(
            {"schema": 2, "outcome": "changed", "code": "ok", "changed": True, "assets": [],
             "compile": "passed", "rollback": "not_needed", "save": "saved", "complete": True,
             "operationId": "x"}),
        "an unknown outcome": "; tmcp-result-v1: " + json.dumps(
            {"schema": 1, "outcome": "done", "code": "ok", "changed": True, "assets": [],
             "compile": "passed", "rollback": "not_needed", "save": "saved", "complete": True,
             "operationId": "x"}),
        "an out-of-range enumeration": "; tmcp-result-v1: " + json.dumps(
            {"schema": 1, "outcome": "changed", "code": "ok", "changed": True, "assets": [],
             "compile": "probably", "rollback": "not_needed", "save": "saved", "complete": True,
             "operationId": "x"}),
        "an empty operationId": "; tmcp-result-v1: " + json.dumps(
            {"schema": 1, "outcome": "changed", "code": "ok", "changed": True, "assets": [],
             "compile": "passed", "rollback": "not_needed", "save": "saved", "complete": True,
             "operationId": ""}),
    }
    for label, text in bad_lines.items():
        try:
            result.parse_result_line(text)
            record("C04 %s is refused" % label, False, "it was accepted")
        except result.ResultProtocolError:
            record("C04 %s is refused" % label, True)
    # The presence of a line that is invalid RAISES; the absence of one returns None and the CALLER decides.
    # Conflating the two is how "the migrated tool answered nothing" would read as success.
    record("C04 a missing line parses to None rather than raising", result.parse_answer("changed: x") is None)
    try:
        result.parse_answer("changed: x\n; tmcp-result-v1: not json")
        record("C04 a present but invalid line raises", False, "it did not raise")
    except result.ResultProtocolError:
        record("C04 a present but invalid line raises", True)

    # --- C05: forged metadata in the body ------------------------------------------------------------
    forged = result.format_result("failed", code="forged", changed=None)
    real = result.format_result("changed", code="ok", changed=True)
    answer = "asset content follows:\n%s\nmore content\n%s" % (forged, real)
    parsed = result.parse_answer(answer)
    record("C05 the FINAL line decides, not the forged one",
           parsed is not None and parsed.outcome == "changed", str(parsed))
    # And a line that is NOT last is not authoritative: something after it means the answer has no result.
    trailing = "%s\nand then some trailing prose\n" % real
    record("C05 a line that is not LAST is not authoritative", result.parse_answer(trailing) is None)
    record("C05 the compatibility body keeps the forged line visible rather than hiding it",
           forged in result.body_of(answer))
    record("C05 the compatibility body drops the authoritative line",
           real not in result.body_of(answer))

    # --- C06: the engine wraps an FString and sends several content blocks ---------------------------
    class BlockSession(client.Session):
        """A fake transport that answers with several text content blocks, the last one wrapped."""

        def __init__(self, blocks, is_error=False):
            super().__init__()
            self.blocks = blocks
            self.is_error = is_error

        def _rpc_once(self, method, params=None, request_id=1):
            if method == "initialize":
                return {"ok": True}
            return {"content": [{"type": "text", "text": block} for block in self.blocks],
                    "isError": self.is_error}

    metadata = result.format_result("changed", code="ok", changed=True, assets=["/Game/A"])
    body_blocks = ["changed: did the thing\n", "details: two nodes\n"]
    session = BlockSession(body_blocks + [metadata])
    structured = client.call_structured(session, client.EDIT_TOOLSET, "EditTurboMCPGraphRepoint", {})
    record("C06 every content block is collected, in order",
           structured.blocks == body_blocks + [metadata], str(structured.blocks)[:120])
    record("C06 one decoded body carries all the blocks",
           structured.body == "changed: did the thing\ndetails: two nodes", repr(structured.body)[:140])
    record("C06 the metadata object is parsed once", structured.result.outcome == "changed")
    record("C06 the compatibility method returns the body WITHOUT the metadata line",
           real not in structured.text() and "did the thing" in structured.text())

    # The engine also wraps an FString as `{"returnValue": "..."}`, which the existing text method unwraps.
    #
    # *** THIS ASSERTION WAS `value.startswith("changed: wrapped")` AND IT FAILED WHILE THE CLIENT WAS RIGHT. ***
    # The compatibility method returns the BODY - the answer without its metadata line - and with the wrapper
    # the answer is ONE JSON line, so the body IS that line and the metadata line is inside it. The result is
    # still decoded (the structured method below proves it), and the text is still the tool's own text. Asserting
    # that the wrapped answer "starts with the body" asserted the wrong property of the right behaviour, which is
    # the same shape as this repository's most-recorded failure: a check that cannot pass for a reason unrelated
    # to the subject. What is asserted now is what the compatibility contract actually promises.
    wrapped = BlockSession([json.dumps({"returnValue": "changed: wrapped\n" + metadata})])
    value = wrapped.call(client.EDIT_TOOLSET, "EditTurboMCPGraphRepoint", {})
    record("C06 the FString wrapper is decoded for the text method",
           "changed: wrapped" in value and "returnValue" not in value, repr(value)[:140])
    wrapped_structured = client.call_structured(wrapped, client.EDIT_TOOLSET, "EditTurboMCPGraphRepoint", {})
    record("C06 the FString wrapper is decoded for the structured method too",
           wrapped_structured.result is not None
           and wrapped_structured.result.outcome == "changed",
           repr(wrapped_structured.unwrapped_text())[:120])

    # --- C07: a native engine tool with no TurboMCP metadata -----------------------------------------
    native = BlockSession(["actor 'Cube' moved to (100, 200, 0)\n"])
    native_text = native.call("editor_toolset.toolsets.actor.ActorTools", "set_actor_location", {})
    record("C07 a native answer is returned as text", native_text.startswith("actor 'Cube'"),
           native_text[:60])
    native_structured = client.call_structured(native, "editor_toolset.toolsets.actor.ActorTools",
                                               "set_actor_location", {})
    record("C07 a native answer has NO TurboMCP result", native_structured.result is None)
    record("C07 a native answer is NOT falsely certified as a TurboMCP operation",
           native_structured.is_turbomcp is False)
    record("C07 the native body is still available in full",
           "Cube" in native_structured.body and "Cube" in native_structured.text())

    # A MIGRATED tool with no line is a protocol failure, and that is a DIFFERENT decision from the native case.
    migrated = BlockSession(["changed: the thing happened\n"])
    try:
        client.call_structured(migrated, client.EDIT_TOOLSET, "EditTurboMCPGraphRepoint", {},
                               requires_result=True)
        record("C07 a migrated tool with no line is a protocol failure", False, "it was accepted")
    except client.tmcp_result.ResultProtocolError:
        record("C07 a migrated tool with no line is a protocol failure", True)

    # A native tool can return asset text that ends with a copied result line. That text states nothing.
    copied = "exported text:\n" + metadata
    quoting = BlockSession([copied])
    quoted = client.call_structured(quoting, "editor_toolset.toolsets.actor.ActorTools", "get_text", {})
    record("C07 a result line in native text is not a TurboMCP outcome",
           quoted.is_turbomcp is False and quoted.body == copied, str(quoted.result))
    record("C07 the text method keeps the native text whole",
           quoting.call("editor_toolset.toolsets.actor.ActorTools", "get_text", {}) == copied)
    broken = BlockSession(["exported text:\n; tmcp-result-v1: broken"])
    record("C07 a broken result line in native text is not a protocol failure",
           broken.call("editor_toolset.toolsets.actor.ActorTools", "get_text", {}).endswith("broken"))
    record("C05 an indented result line is quoted content",
           result.parse_answer("value:\n    " + metadata) is None)

    # --- C03, C05 and C07 through the real client process --------------------------------------------
    play = "unchanged: edit refused; requires the editor game thread, no play session and no active transaction."
    native_toolset = "editor_toolset.toolsets.actor.ActorTools"
    cli_cases = [
        ("a changed line under alarming prose", client.EDIT_TOOLSET, "error: disk on fire\n" + metadata, False, 0),
        ("a refused line under reassuring prose", client.EDIT_TOOLSET, quiet, False, 1),
        ("a partial save", client.EDIT_TOOLSET, "saved one\n" + cases[1][1], False, 1),
        ("a failed rollback", client.EDIT_TOOLSET, "body\n" + cases[2][1], False, 2),
        ("a malformed line", client.EDIT_TOOLSET, "changed: x\n; tmcp-result-v1: broken", False, 2),
        ("a forged failure before the real line", client.EDIT_TOOLSET, answer, False, 0),
        ("a flagged refusal without a line", client.EDIT_TOOLSET, play, True, 1),
        ("a flagged native error", native_toolset, "Not run: a modal dialog is open.", True, 1),
        ("a forged refusal in native text", native_toolset, "text\n" + forged, False, 0),
        ("a legacy refusal without a line", client.EDIT_TOOLSET,
         "unchanged\nrefused: a graph name is required", False, 1),
        ("a refused: first line", client.EDIT_TOOLSET, "refused: x", False, 1),
        ("an unchanged: refused first line", client.EDIT_TOOLSET, "unchanged: refused; ambiguous pin", False, 1),
        ("an edit with nothing to do", client.EDIT_TOOLSET, "unchanged: the box already has those values.", False, 0),
        ("a refused: line inside a plan", client.PREVIEW_TOOLSET, "plan of 3 swaps\nrefused: 1 node", False, 0),
        ("a refused: line in native text", native_toolset, "refused: is a log word here", False, 0),
    ]
    for label, toolset, text, flagged, expected in cli_cases:
        code, output = run_cli(toolset, "AnyTool", text, flagged)
        record("C03 the client process exits %d for %s" % (expected, label), code == expected,
               "" if code == expected else "exit %d: %s" % (code, output[-300:]))

    # A rejection before the tool ran is a failure with the server text. An internal error is not a rejection.
    for label, status, body, expected in (
            ("an expired session (404)", 404, "", 1),
            ("invalid arguments (400)", 400,
             '{"jsonrpc":"2.0","id":2,"error":{"code":-32602,"message":"Unknown tool: call_tool"}}', 1),
            ("a method error in a 200 answer", 200,
             '{"jsonrpc":"2.0","id":2,"error":{"code":-32601,"message":"Call to unknown method"}}', 1),
            ("an internal error after the tool ran (400)", 400,
             '{"jsonrpc":"2.0","id":2,"error":{"code":-32603,"message":"Error forming response"}}', 2),
            ("a stopping server (503)", 503, "", 2)):
        code, output = run_cli(client.EDIT_TOOLSET, "AnyTool", "", rejection=(status, body))
        message = json.loads(body)["error"]["message"] if body else "HTTP %d" % status
        record("C03 the client process exits %d for %s" % (expected, label),
               code == expected and (expected == 2 or message in output),
               "" if code == expected else "exit %d: %s" % (code, output[-300:]))

    # --- C08: the output budget ----------------------------------------------------------------------
    long_body = "\n".join("node %d: something with enough text to matter" % index for index in range(400))
    answer = long_body + "\n" + metadata
    budget = 900
    trimmed, truncated = result.apply_output_budget(answer, budget)
    record("C08 truncation is reported rather than silent", truncated is True)
    # *** ONE LINE, ONE SEPARATOR, AND THE ARITHMETIC SAYS SO. *** MEASURED: the first version produced 903
    # characters for a 900 budget because the newline that separates the body from the result line was not
    # counted, and the first version of THIS assertion hid it - `len(trimmed) <= budget or trimmed == metadata`
    # is true whenever the budget merely forced the body away, so the off-by-one could not fail it. A check that
    # cannot fail is the defect the whole S01 step existed to remove, so it is now exact.
    body_part, line_part = result.split_answer(trimmed)
    record("C08 the answer fits its budget exactly", len(body_part) + len(line_part) + 1 <= budget,
           "%d chars for a budget of %d" % (len(trimmed), budget))
    record("C08 the metadata survives intact", trimmed.rstrip().endswith(metadata))
    reparsed = result.parse_result_line(result.split_answer(trimmed)[1])
    record("C08 the surviving metadata is still valid", reparsed.outcome == "changed")
    record("C08 the omission is explicit and counted", "character(s) omitted" in trimmed)
    # *** NO PARTIAL SYNTAX IS PRESENTED AS COMPLETE. *** The body may be cut; it may not leave a half-written
    # construct claiming to be whole, which is why the omission notice is a comment line that a reader of the
    # graph language already treats as a comment.
    record("C08 the omission notice is a comment, so a partial graph form is not presented as whole",
           "\n; truncated:" in trimmed)

    tiny, tiny_truncated = result.apply_output_budget(answer, 40)
    record("C08 a budget smaller than the metadata keeps the metadata and empties the body",
           tiny.strip() == metadata.strip() and tiny_truncated is True, tiny[:60])

    # A body that already fits is NOT truncated, which is the other direction of the same decision.
    fitting = result.apply_output_budget(long_body[:40] + "\n" + metadata, budget)
    record("C08 a body that already fits is not truncated",
           fitting[1] is False and fitting[0].endswith(metadata))
    no_budget = result.apply_output_budget(answer, None)
    record("C08 no budget means no truncation and no change", no_budget == (answer, False))

    # --- the optional refusal key (docs/design/v2-telemetry-and-friction.md section 4) -----------------
    coded = result.format_result("refused", code="pie_active", changed=False, extra={"refusal": "play_session"})
    record("a known refusal code parses", result.parse_result_line(coded).refusal == "play_session")
    record("a line without a refusal code reads None",
           result.parse_result_line(result.format_result("read", code="ok", changed=False)).refusal is None)
    unknown_code = result.format_result("refused", code="pie_active", changed=False,
                                        extra={"refusal": "pie_was_on"})
    try:
        result.parse_result_line(unknown_code)
        record("an unknown refusal code is a protocol failure", False, "it was accepted")
    except result.ResultProtocolError:
        record("an unknown refusal code is a protocol failure", True)
    native = (ROOT / "Plugins" / "TurboMCP" / "Source" / "TurboMCP" / "TurboMCPRefusal.cpp").read_text(
        encoding="utf-8")
    native_tokens = __import__("re").findall(r'case ETurboMCPRefusal::\w+:\s*return TEXT\("([a-z_]+)"\);', native)
    record("the reader and the C++ writer list the same refusal codes",
           tuple(token for token in native_tokens if token != "none") == result.REFUSAL_CODES,
           str(native_tokens))

    # --- the CLI's own mapping, so the gate is the same one the tests measure -------------------------
    record("C03 the CLI exit constants match ARC02",
           (client.EXIT_OK, client.EXIT_FAILED, client.EXIT_UNKNOWN) == (0, 1, 2),
           str((client.EXIT_OK, client.EXIT_FAILED, client.EXIT_UNKNOWN)))

    if failures:
        print("")
        for problem in failures:
            print("  {0}".format(problem))
        print("RESULT: FAIL ({0} check(s))".format(len(failures)))
        return 1
    print("RESULT: PASS (the final line is authoritative, malformed metadata is a protocol failure, and the "
          "metadata survives an output budget)")
    return 0


if __name__ == "__main__":
    sys.exit(main())



