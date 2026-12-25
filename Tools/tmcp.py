"""Call a TurboMCP tool through the running MCP server and print its answer.

The fast verify loop: build, restart the editor, then run this.

Usage:
    python Tools/tmcp.py                                   # start, describe, index
    python Tools/tmcp.py --tool ReadTurboMCPStatus
    python Tools/tmcp.py --tool ReadTurboMCPToolHelp --args '{"ToolsetName":"TurboMCP.TurboMCPReadToolset","ToolName":"ReadTurboMCPToolIndex"}'
    python Tools/tmcp.py --raw --tool ReadTurboMCPToolIndex
    python Tools/tmcp.py --tool ReadTurboMCPToolHelp --args '{"ToolsetName":"TurboMCP.TurboMCPEditToolset","ToolName":"names"}'
    python Tools/tmcp.py --tool ReadTurboMCPToolHelp --args '{"ToolsetName":"TurboMCP.TurboMCPEditToolset","ToolName":"schema:EditTurboMCPGraphAppend"}'

ToolName=names lists every tool of one toolset with one line. ToolName=schema:<tool> returns the full
schema of one tool. The engine meta-tool describe_toolset answers for a whole toolset, which is about
130000 characters for the Edit toolset.

Exits non-zero when the server is unreachable, the tool errors, or the answer
looks like an error line, so it can be used as a check rather than read by eye.

Exit codes: 0 completed, 1 refusal/failure, 2 unknown outcome or protocol failure.

*** A MUTATION IS NEVER REPLAYED AFTER A LOST RESPONSE. ***

Release finding R02 was confirmed against this file's own control flow and with a mocked-I/O probe
(`Release/Audit/audit_retry_probe.py`, `DEFECT_CONFIRMED`): `rpc` caught every exception, cleared the session
id, reconnected, and repeated the original request - including a request that had already changed an asset
and whose response was merely lost. One lost response produced TWO effects. Repeating an edit is not a
recovery; it is a second edit, and for a tool like `EditTurboMCPWidgetPreview` it can be a second execution of
project code.

Protocol initialization and tool discovery may reconnect and retry once. Tool calls do not
replay by default: Read/Look names do not prove absence of project-code execution or other
effects. A lost response raises UnknownOutcomeError (exit 2); inspect the asset/operation
before requesting another call. Callers may explicitly assert mutates=False (CLI --mutates no)
only when they have established that replay is safe for that exact request.

"""

import argparse
import datetime
import json
import re
import sys
import time
import urllib.error
import urllib.request

from tmcp_paths import mcp_url

URL = mcp_url()
PROTOCOL_VERSION = "2025-11-25"

#: The start of the Unreal 5.9 server's answer when an editor slow task blocks a tool call. The server
#: adds that the call made no changes.
SLOW_TASK_REFUSAL = "Not run: the Unreal Editor is running a slow task"
#: How long one tool call waits for a slow task to end before it returns the refusal.
SLOW_TASK_WAIT_SECONDS = 60.0

# The toolset that owns the agent help tools. TurboMCP's toolsets are reached
# through call_tool, so every call needs the real toolset name.
READ_TOOLSET = "TurboMCP.TurboMCPReadToolset"
LOOK_TOOLSET = "TurboMCP.TurboMCPLookToolset"
PREVIEW_TOOLSET = "TurboMCP.TurboMCPPreviewToolset"
EDIT_TOOLSET = "TurboMCP.TurboMCPEditToolset"

#: Exit code for "the outcome could not be established". Distinct from 1, which means a refusal or a
#: failure that WAS established.
EXIT_UNKNOWN = 2

#: ARC02's exit codes, imported from the contract module so there is ONE definition of each. Kept as module
#: attributes too, because callers and tests read them from the client.
EXIT_OK = 0
EXIT_FAILED = 1
EXIT_UNKNOWN = 2


def _load_result_module():
    """The result contract, imported by path so the client needs no package layout.

    A FALLBACK IS DELIBERATELY ABSENT. If `tmcp_result.py` cannot be imported then no answer can be classified,
    and a client that silently degrades to text would certify an outcome it cannot read - which is the defect
    the contract exists to remove.
    """
    import importlib.util
    import os

    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "tmcp_result.py")
    spec = importlib.util.spec_from_file_location("tmcp_result", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


tmcp_result = _load_result_module()


class StructuredAnswer:
    """One tool answer, decoded: every text block in order, the body, and the TurboMCP result if any.

    `blocks` is kept because ARC02 requires the structured method to extract ALL MCP text blocks IN ORDER - the
    engine splits a long answer across blocks, and a client that reads only the first one sees a partial answer.
    """

    def __init__(self, blocks, result, is_error=False, tool="", toolset="", media=()):
        self.blocks = list(blocks)
        # Non-text content blocks (image, audio, resource_link), in answer order. Unreal 5.9 puts each
        # FToolsetImage of a result in its own image block after the text block, and the text holds a
        # reference in place of the image. Unreal 5.8 sends text blocks only, so this list stays empty.
        self.media = list(media)
        self.result = result
        self.is_error = bool(is_error)
        self.tool = tool
        self.toolset = toolset

    @property
    def is_turbomcp(self):
        """Whether this answer carries a TurboMCP result line.

        A native engine tool never does, and that is what keeps the two adapters separate (C07). This is a
        statement about what the answer CONTAINS, not a guess about which toolset name was used.
        """
        return self.result is not None

    @property
    def body(self):
        """The answer without the metadata line - the compatibility view.

        *** IT IS COMPUTED FROM `unwrapped_text()`, NOT FROM `text()`, AND THAT WAS A REAL DEFECT. *** MEASURED:
        with `text()`, an FString-wrapped answer kept its `{"returnValue": ...}` wrapper in the body, because the
        wrapper and the metadata line are the same single JSON line - so there was no line to strip and the whole
        wrapper came back as the "body". Every wrapped migrated tool would have shown its answer as raw JSON to
        the compatibility method while the structured method decoded it correctly, which is the kind of split
        personality this contract exists to remove.
        """
        text = self.unwrapped_text()
        return text if self.result is None else tmcp_result.body_of(text)

    def text(self):
        """Every block joined, which is what a reader sees."""
        return "".join(self.blocks)

    def unwrapped_text(self):
        """The joined text with the engine's return-value wrapper removed, when present.

        *** THE WRAPPER ARRIVES IN TWO SHAPES AND BOTH MUST BE HANDLED. *** The engine supplies an FString tool's
        answer as JSON around the string, and it does so either as an object (`{"returnValue": "..."}`) or as a
        JSON-ENCODED STRING OF THAT OBJECT (`"{\\"returnValue\\": \\"...\\"}"`). MEASURED while writing this:
        only the first shape was unwrapped, so the second reached the result parser as a quoted blob and every
        migrated FString tool would have looked like a protocol failure. Both shapes decode to the same answer, so
        this tries the object form and then the string form, and stops as soon as the text stops changing.
        """
        text = self.text()
        for _ in range(3):
            try:
                parsed = json.loads(text)
            except (ValueError, TypeError):
                return text
            if isinstance(parsed, dict) and "returnValue" in parsed:
                text = parsed["returnValue"] if isinstance(parsed["returnValue"], str) else json.dumps(
                    parsed["returnValue"])
                continue
            if isinstance(parsed, str) and parsed.strip() != text.strip():
                # A JSON string that decodes to DIFFERENT text is a wrapper layer. A string that decodes to
                # itself would loop, and the guard above stops that.
                text = parsed
                continue
            return text
        return text

    def require_result(self):
        """The result, or a protocol failure - for a tool that is KNOWN to be migrated.

        The distinction this preserves is the whole of C04 versus C07: an answer with no line from a migrated
        tool is a protocol failure (exit 2), while the same absence from a native tool is normal.
        """
        if self.result is None:
            raise tmcp_result.ResultProtocolError(
                "the TurboMCP tool '%s' answered without a %s line, so its outcome cannot be established"
                % (self.tool, tmcp_result.PREFIX))
        return self.result

    def suggest_exit_code(self):
        """ARC02's exit code: 0 completed, 1 refusal/failure/partial, 2 unknown or protocol failure."""
        if self.result is None:
            return EXIT_UNKNOWN
        return self.result.suggest_exit_code()


class UnknownOutcomeError(RuntimeError):
    """A mutation's request may or may not have been applied. Do not repeat it.

    Attributes:
        tool: the tool that was called.
        transport: the transport failure that made the outcome ambiguous.
    """

    def __init__(self, tool, transport, diagnostic=None):
        self.diagnostic = dict(diagnostic or {})
        super().__init__(
            "the request for '%s' failed after it may have been applied (%s). The outcome is UNKNOWN and the "
            "request was NOT repeated. Establish the outcome independently: read the asset or the dirty "
            "package list, or inspect the operationId in the result line if one was recorded. Do not simply "
            "call the tool again." % (tool, transport)
        )
        self.tool = tool
        self.transport = transport
        if self.diagnostic:
            self.args = (str(self) + "\nIncident: " + json.dumps(self.diagnostic, sort_keys=True) + "\nPreserve editor logs around this UTC time and the last ReadTurboMCPStatus build identity. Reconnect success does not establish the original result or disconnect cause.",)


def is_mutation(tool, override=None):
    """Conservative replay classification for callers outside Session.

    Only protocol initialization/discovery is implicitly repeatable. Tool labels
    and unresolved call envelopes cannot establish absence of side effects.
    An explicit False is the caller's assertion that this exact request is safe.
    """
    if override is not None:
        return bool(override)
    return tool not in ("initialize", "tools/list")


class RpcError(RuntimeError):
    """A JSON-RPC error that the server gave in an HTTP 200 answer."""

    def __init__(self, error):
        super().__init__(json.dumps(error))
        self.error = error


def rejection_text(failure):
    """The server text when the server rejected the request before the tool ran, else None.

    Read in the Unreal 5.9 server (ModelContextProtocolServer.cpp): it validates the request, the session and
    the tool name before it starts the tool, and it gives a 4xx status or a JSON-RPC error for each of them.
    InternalError (-32603) is the exception. The server also uses it, with status 400, when it cannot form the
    response of a tool that ran, so that code establishes nothing. A 408 of a proxy establishes nothing either.
    """
    if isinstance(failure, RpcError):
        code = failure.error.get("code") if isinstance(failure.error, dict) else None
        rejected = isinstance(code, int) and -32700 <= code <= -32600 and code != -32603
        return str(failure) if rejected else None
    if not isinstance(failure, urllib.error.HTTPError) or not 400 <= failure.code < 500 or failure.code == 408:
        return None
    try:
        body = failure.read().decode("utf-8", "replace")
    except OSError:
        return None
    try:
        code = json.loads(body)["error"]["code"]
    except (ValueError, TypeError, KeyError):
        code = None
    return None if code == -32603 else ("HTTP %d: %s" % (failure.code, body[:400] or failure.reason))


class Session:
    def __init__(self):
        self.id = None
        self.last_failure = None
        # TRUE WHILE A RE-CONNECT IS IN PROGRESS, SO A FAILURE INSIDE IT PROPAGATES INSTEAD OF RE-ENTERING THE
        # RETRY. `connect()` calls `rpc()` and `rpc()` calls `connect()` on failure, so without this flag an
        # unreachable server recurses - each level waiting out a full request timeout - which is what made
        # `check-probe-graphs` run past 600 seconds.
        self._connecting = False

    def rpc(self, method, params=None, request_id=1, mutates=None):
        """One JSON-RPC call, with ONE reconnect - and NO replay when the request can mutate.

        The reconnect exists because a fixture rebuild stops the editor and starts a new one with a new
        `Mcp-Session-Id`, while a suite still holds the old one; measured, that is the cause of a class of
        failures that cost six rounds. The reconnect is exactly one, deliberately: a loop here would turn a
        genuinely dead editor into a run that appears to hang.

        `mutates` decides whether the original request may be repeated after the reconnect. See the module
        docstring: a repeated mutation is a second mutation, not a recovery. `None` means "do not replay tool calls; allow protocol discovery".
        """
        tool = None
        if isinstance(params, dict):
            arguments = params.get("arguments")
            if isinstance(arguments, dict):
                tool = arguments.get("tool_name")
            if not tool:
                tool = params.get("name")
        # Decide from the RPC method, not a nested tool name that could look
        # like a protocol method. Every tools/call is non-replayable by default.
        mutation = is_mutation(method, mutates)

        try:
            return self._rpc_once(method, params, request_id)
        except Exception as transport:
            if self._connecting:
                raise
            # *** A MUTATION IS NOT REPEATED, AND THIS IS THE WHOLE OF FINDING R02. ***
            #
            # The reconnect still happens, because leaving the session id pointing at an editor that no
            # longer exists would break every later call. What does NOT happen is the second `_rpc_once`.
            if mutation:
                rejection = rejection_text(transport)
                # Record only bounded identifiers and failure classes, never arguments,
                # raw session IDs or exception text that might contain credentials.
                incident = {
                    "utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
                    "tool": str(tool or method)[:160],
                    "method": str(method)[:64],
                    "failure_type": type(transport).__name__[:80],
                    "outcome": "unknown" if rejection is None else "not_run",
                    "replayed": False,
                    "server_cause": "unknown; correlate editor/server logs",
                    "build_identity": "not inferred; retain last ReadTurboMCPStatus",
                    "reconnect": "not_attempted",
                }
                if isinstance(transport, urllib.error.HTTPError):
                    incident["http_status"] = transport.code
                self.last_failure = incident
                self.id = None
                self._connecting = True
                try:
                    self.connect()
                    incident["reconnect"] = "succeeded"
                except Exception as reconnect_error:
                    incident["reconnect"] = "failed"
                    incident["reconnect_failure_type"] = type(reconnect_error).__name__[:80]
                finally:
                    self._connecting = False
                if rejection is not None:
                    raise RuntimeError("the server rejected '%s' before the tool ran, so nothing changed: %s"
                                       % (incident["tool"], rejection)) from transport
                raise UnknownOutcomeError(incident["tool"], incident["failure_type"], incident)

            # Only protocol discovery or an explicitly replay-safe request reaches here.
            self.id = None
            self._connecting = True
            try:
                self.connect()
            finally:
                self._connecting = False
            return self._rpc_once(method, params, request_id)

    def _rpc_once(self, method, params=None, request_id=1):
        payload = {"jsonrpc": "2.0", "id": request_id, "method": method}
        if params is not None:
            payload["params"] = params

        headers = {
            "Content-Type": "application/json",
            "Accept": "application/json, text/event-stream",
        }
        if self.id:
            headers["Mcp-Session-Id"] = self.id

        req = urllib.request.Request(
            URL, data=json.dumps(payload).encode(), headers=headers, method="POST"
        )
        with urllib.request.urlopen(req, timeout=120) as resp:
            raw = resp.read().decode("utf-8", "replace")
            self.id = resp.headers.get("Mcp-Session-Id") or self.id

        body = raw
        if raw.lstrip().startswith("event:") or "\ndata:" in raw:
            chunks = [l[5:].strip() for l in raw.splitlines() if l.startswith("data:")]
            if chunks:
                body = chunks[-1]

        msg = json.loads(body)
        if "error" in msg:
            raise RpcError(msg["error"])
        return msg.get("result")

    def call(self, toolset, tool, args=None, mutates=None):
        """Call one TurboMCP tool and return its text - the COMPATIBILITY method.

        `arguments` is sent as a JSON object, not as a string. That was verified against the running server:
        sending a string makes the engine answer "input params Json is empty", because it feeds the value
        straight into the function's parameter struct.

        This method returns the BODY, which for a migrated tool is the answer without its metadata line. ARC02
        requires the human-readable body to survive, and it requires the metadata to be read by the structured
        method rather than inferred from this text.

        Raises:
            UnknownOutcomeError: when a mutating tool's response was lost. The request was not repeated.
        """
        blocks, is_error = fetch_blocks(self, toolset, tool, args, mutates)
        answer = StructuredAnswer(blocks, None, is_error, tool=tool, toolset=toolset)
        if not is_turbomcp_toolset(toolset):
            return answer.unwrapped_text()
        answer.result = tmcp_result.parse_answer(answer.unwrapped_text())
        return answer.body

    def connect(self):
        r = self.rpc(
            "initialize",
            {
                "protocolVersion": PROTOCOL_VERSION,
                "capabilities": {},
                "clientInfo": {"name": "tmcp", "version": "1"},
            },
        )
        return r


#: The MCP meta-tool that describes toolsets. It takes a toolset_names list and include_schemas, and answers with
#: one JSON text block: {"toolsets": {name: description}, "errors": {name: message}}. Each description has a
#: "tools" list whose entries carry "inputSchema" when include_schemas is true.
DESCRIBE_TOOLSETS = "describe_toolsets"


def describe_toolset(session, toolset_name):
    """The JSON description of one toolset, with the input schema of each tool.

    Returns the parsed object with its "tools" list. Raises RuntimeError when the server reports an error for
    the toolset. The call is read-only, so a reconnect may repeat it.
    """
    reply = session.rpc("tools/call", {"name": DESCRIBE_TOOLSETS, "arguments": {
        "toolset_names": [toolset_name], "include_schemas": True}}, mutates=False)
    data = json.loads(reply["content"][0]["text"])
    errors = data.get("errors") or {}
    if toolset_name in errors:
        raise RuntimeError("%s refused %s: %s" % (DESCRIBE_TOOLSETS, toolset_name, errors[toolset_name]))
    return data["toolsets"][toolset_name]


def toolset_for(tool):
    """The toolset that owns a tool, from its name prefix."""
    if tool.startswith("Look"):
        return LOOK_TOOLSET
    if tool.startswith("Preview"):
        return PREVIEW_TOOLSET
    if tool.startswith("Edit"):
        return EDIT_TOOLSET
    return READ_TOOLSET


def fetch_blocks(session, toolset, tool, args=None, mutates=None):
    """The text blocks of one answer, in order, plus the transport's error flag.

    The non-text blocks are left out. Use `fetch_content` to get them too.
    """
    blocks, is_error, _media = fetch_content(session, toolset, tool, args, mutates)
    return blocks, is_error


def is_turbomcp_toolset(toolset):
    """Whether TurboMCP serves this toolset.

    Only a TurboMCP tool can state a TurboMCP outcome. A native tool can return asset text that ends with a
    copied result line, so its text is never read as metadata.
    """
    return str(toolset).startswith("TurboMCP.")


def split_content(result):
    """Split one `tools/call` result into (text blocks, error flag, media blocks).

    A text block gives its `text` value. Every other block type is kept whole in the media list, so a
    5.9 image result is not lost. A block of an unknown shape becomes a visible text marker instead of
    an empty string.
    """
    if not isinstance(result, dict) or "content" not in result:
        # Not an answer at all. The caller gets a single synthetic block so the failure is visible rather than
        # becoming an empty string that a classifier might read as "nothing happened".
        return (["(no content) %s" % json.dumps(result)[:400]],
                bool(result.get("isError")) if isinstance(result, dict) else False, [])

    blocks = []
    media = []
    for block in result.get("content") or []:
        if isinstance(block, dict):
            kind = block.get("type", "text")
            if kind == "text":
                # *** THE BLOCK'S `text` IS TAKEN AS ITS VALUE, NOT AS `str()` OF ITS DICT. ***
                # MEASURED: `str(block.get("text", ""))` was written as `str(block)` by mistake in the first
                # version, which turned every block into the Python repr of the whole content object -
                # `"{'type': 'text', 'text': 'changed: ...'}"` - so a wrapped FString could never be unwrapped and
                # every later parse saw a repr instead of an answer.
                blocks.append(str(block.get("text", "") or ""))
            else:
                media.append(block)
        elif isinstance(block, str):
            blocks.append(block)
    return blocks, bool(result.get("isError")), media


def describe_media(block):
    """One short line for a non-text block, without its base64 data."""
    kind = block.get("type", "?")
    if kind in ("image", "audio"):
        data = block.get("data") or ""
        return "[%s %s, %d base64 chars]" % (kind, block.get("mimeType", "?"), len(data))
    if kind == "resource_link":
        return "[resource_link %s]" % block.get("uri", "?")
    return "[%s block]" % kind


def fetch_content(session, toolset, tool, args=None, mutates=None):
    """The text blocks of one answer in order, the transport's error flag, and the media blocks.

    Split out from `Session.call` so BOTH the text method and the structured method read the same blocks. ARC02
    requires the structured method to extract every block in order; having two code paths extract them
    differently is how one of them ends up seeing a partial answer.
    """
    deadline = time.monotonic() + SLOW_TASK_WAIT_SECONDS
    while True:
        result = session.rpc(
            "tools/call",
            {
                "name": "call_tool",
                "arguments": {
                    "toolset_name": toolset,
                    "tool_name": tool,
                    "arguments": args or {},
                },
            },
            2,
            mutates=mutates,
        )
        blocks, is_error, media = split_content(result)
        # The 5.9 server refuses every tool while an editor slow task runs, for example the asset
        # validation after a save, and states that the call made no changes. So a repeat is not a second
        # write. A modal dialog refusal is not repeated: only a person can close the dialog.
        if not (blocks and blocks[0].startswith(SLOW_TASK_REFUSAL)) or time.monotonic() >= deadline:
            return blocks, is_error, media
        time.sleep(0.5)


def call_structured(session, toolset, tool, args=None, mutates=None, requires_result=None):
    """Call one tool through the structured result method (ARC02).

    `requires_result` answers the question the client cannot answer alone: does this toolset serve a MIGRATED
    tool? A native engine tool legitimately carries no result line (C07), so the default is decided by the
    toolset name - a `TurboMCP.*` toolset is migrated, and anything else is native - and the caller can override
    it when it knows better.
    """
    if requires_result is None:
        requires_result = is_turbomcp_toolset(toolset)
    blocks, is_error, media = fetch_content(session, toolset, tool, args, mutates)
    answer = StructuredAnswer(blocks, None, is_error, tool=tool, toolset=toolset, media=media)
    text = answer.unwrapped_text()
    if requires_result or is_turbomcp_toolset(toolset):
        answer.result = tmcp_result.parse_answer(text)
    if requires_result and answer.result is None:
        raise tmcp_result.ResultProtocolError(
            "the TurboMCP tool '%s' answered without a %s line, so its outcome cannot be established. Its "
            "answer was: %s" % (tool, tmcp_result.PREFIX, text[:200].replace("\n", " | ")))
    return answer


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tool", help="tool name, for example ReadTurboMCPStatus")
    parser.add_argument("--args", default="{}", help="JSON object of arguments")
    parser.add_argument("--toolset", help="override the toolset")
    parser.add_argument("--raw", action="store_true", help="do not decode returnValue")
    parser.add_argument(
        "--no-error-check",
        action="store_true",
        help="do not treat an 'error:' answer as a failure",
    )
    parser.add_argument(
        "--mutates",
        choices=("yes", "no"),
        help="force the mutation classification for a tool whose name this file does not know. "
             "Default: never replay tool calls. Use no only after establishing that this exact request is safe to repeat.",
    )
    args = parser.parse_args()
    mutates = {"yes": True, "no": False, None: None}[args.mutates]

    session = Session()
    try:
        session.connect()
    except urllib.error.URLError as exc:
        print("FAIL cannot reach %s: %s" % (URL, exc))
        print("Is the editor running with the MCP server up?")
        return EXIT_UNKNOWN

    calls = (
        [(args.tool, args.toolset, json.loads(args.args))]
        if args.tool
        else [
            ("ReadTurboMCPStatus", None, {}),
            ("ReadTurboMCPToolIndex", None, {}),
        ]
    )

    worst = EXIT_OK
    for tool, toolset, tool_args in calls:
        toolset = toolset or toolset_for(tool)
        print("=" * 74)
        print("CALL %s / %s  args=%s" % (toolset, tool, json.dumps(tool_args)))
        print("-" * 74)
        try:
            answer = call_structured(session, toolset, tool, tool_args, mutates=mutates,
                                     requires_result=False)
        except UnknownOutcomeError as exc:
            # *** NOT A FAILURE AND NOT A SUCCESS: AN UNKNOWN OUTCOME. ***
            # Printing "error:" here would be wrong: the edit may well have applied. The caller is told
            # exactly what to do instead, and the exit code says the outcome is not established.
            print("outcome_unknown: %s" % exc)
            worst = max(worst, EXIT_UNKNOWN)
            continue
        except tmcp_result.ResultProtocolError as exc:
            # A migrated tool answered with metadata no client can read. That is a PROTOCOL failure, which
            # ARC02 separates from a refusal: exit 2, never 0. Saying "error" here would collapse it into the
            # exit code a caller gets for a tool that refused on purpose, and the two need different responses.
            print("protocol_failure: %s" % exc)
            worst = max(worst, EXIT_UNKNOWN)
            continue
        except urllib.error.HTTPError as exc:
            print("HTTP %s: %s" % (exc.code, exc.read().decode()[:400]))
            worst = max(worst, EXIT_FAILED)
            continue
        except RuntimeError as exc:
            print("server error: %s" % exc)
            worst = max(worst, EXIT_FAILED)
            continue

        text = answer.body if not args.raw else answer.unwrapped_text()
        print(text)
        for block in answer.media:
            print(describe_media(block))
        if answer.result is not None:
            # *** THE METADATA DECIDES, AND THE PROSE DOES NOT. *** C03's whole point: a body full of alarming
            # words with a `changed` line exits 0, and a reassuring body with a `refused` line exits 1.
            worst = max(worst, answer.result.suggest_exit_code())
            if answer.result.outcome not in ("read", "planned", "unchanged", "changed"):
                print("; outcome %s (code %s) -> exit %d"
                      % (answer.result.outcome, answer.result.code, answer.result.suggest_exit_code()))
        elif not args.no_error_check and (
                answer.is_error or re.search(r"(^|\n)\s*(error|!!)", text or "")
                or (is_turbomcp_toolset(toolset) and tmcp_result.LEGACY_REFUSAL.match(answer.body))):
            # The server flags a call that it refused before the tool ran, for example during a play session
            # or a modal dialog. That text has no fixed first word, so the flag decides first.
            # Some TurboMCP edit tools refuse without a result line, so their refusal text decides.
            # A NATIVE tool carries no metadata, so its text is all the evidence there is. This is the
            # documented limitation ARC02 records rather than a gap to be closed by pretending the text is
            # metadata: engine-native tools keep their separate adapter.
            worst = max(worst, EXIT_FAILED)
        print()

    return worst


if __name__ == "__main__":
    sys.exit(main())
