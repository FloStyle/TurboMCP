# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
"""Friction statistics per tool from the local TurboMCP call log, offline.

The call log is Saved/Logs/TurboMCPCalls.jsonl and its backup .1 in the project directory. The
rules are those of docs/design/v2-telemetry-and-friction.md (sections 3.1, 4.4, 5.3 and 5.4), so a
user without Horde gets the same counts that the telemetry sends. The script reads files only and
prints counts. It never prints arguments, results or paths. Engine tool names are hashed unless
--show-engine-names is given, because a project toolset name can be confidential.

Usage:
    python Tools/friction-report.py --project <project directory> [--json] [--show-engine-names]
    python Tools/friction-report.py --log <file> [--log <file> ...] [--json]
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import tmcp_result  # noqa: E402

SCHEMA = 1

#: Section 5.3 bounds, the same as FTurboMCPTelemetryLimits.
LIMITS = {
    "fallback_max_calls": 5,
    "fallback_max_seconds": 120.0,
    "retry_max_calls": 5,
    "retry_max_seconds": 120.0,
    "oversize_chars": 20000,
}

#: Section 5.4, the same rows as FamilyRules in TurboMCPTelemetryCore.cpp. The test compares them.
FAMILY_RULES = (
    ("material", "Material"), ("material", "Materials"),
    ("widget", "Widget"), ("widget", "Widgets"), ("widget", "UMG"), ("widget", "CommonUI"),
    ("widget", "MVVM"), ("widget", "Slate"), ("widget", "Menu"),
    ("vision", "Capture"), ("vision", "Screenshot"), ("vision", "Viewport"),
    ("play", "Play"), ("play", "PIE"), ("play", "Input"),
    ("diagnostics", "Log"), ("diagnostics", "Logs"), ("diagnostics", "Trace"), ("diagnostics", "Stat"),
    ("diagnostics", "Stats"), ("diagnostics", "Diagnostic"), ("diagnostics", "Diagnostics"),
    ("diagnostics", "Console"), ("diagnostics", "Perf"), ("diagnostics", "Profiler"),
    ("asset-and-data", "Asset"), ("asset-and-data", "Assets"), ("asset-and-data", "DataTable"),
    ("asset-and-data", "DataAsset"), ("asset-and-data", "Enum"), ("asset-and-data", "Struct"),
    ("asset-and-data", "SourceControl"), ("asset-and-data", "Vcs"), ("asset-and-data", "Checkout"),
    ("asset-and-data", "Save"), ("asset-and-data", "Package"), ("asset-and-data", "Refs"),
    ("asset-and-data", "Redirector"),
    ("graph", "Graph"), ("graph", "Blueprint"), ("graph", "Node"), ("graph", "Nodes"), ("graph", "Pin"),
    ("graph", "Pins"), ("graph", "Function"), ("graph", "Variable"), ("graph", "Variables"), ("graph", "Vars"),
    ("graph", "Event"), ("graph", "Knot"), ("graph", "Knots"), ("graph", "Comment"), ("graph", "Comments"),
    ("graph", "Tidy"),
)

#: Section 4.3, the same rows as ResultCodeRules and SuffixRules in TurboMCPRefusal.cpp.
RESULT_CODE_RULES = (
    ("invalid_request", "invalid_argument"), ("graph_name_required", "invalid_argument"),
    ("pie_active", "play_session"), ("simulating", "play_session"),
    ("unsafe_edit_context", "unsafe_scope"), ("undo_unavailable", "unsafe_scope"),
    ("source_protected", "unsafe_scope"), ("compile_baseline_required", "unsafe_scope"),
    ("compile_in_progress", "unsafe_scope"), ("busy", "unsafe_scope"), ("shutting_down", "unsafe_scope"),
    ("stale_readers", "stale_state"), ("target_not_created", "verify_failed"),
    ("rollback_failed", "verify_failed"), ("constructor_changed_live_state", "verify_failed"),
    ("transaction_already_open", "engine_error"), ("transaction_not_open", "engine_error"),
    ("compile_required", "unsafe_scope"), ("editor_busy", "unsafe_scope"), ("editor_not_idle", "unsafe_scope"),
    ("registry_busy", "unsafe_scope"), ("source_connections_remaining", "verify_failed"),
    ("connection_refused", "engine_error"), ("inventory_registry_failed", "engine_error"),
    ("widget_replace_unsafe", "unsafe_scope"), ("widget_class_incompatible", "unsupported_kind"),
)
SUFFIX_RULES = (
    ("_missing", "not_found"), ("_unresolved", "not_found"), ("_not_found", "not_found"),
    ("_ambiguous", "ambiguous_id"), ("_mismatch", "verify_failed"), ("_unverified", "verify_failed"),
    ("_incomplete", "verify_failed"),
)
PREFIX_RULES = (("invalid_", "invalid_argument"), ("stale_", "stale_state"))

#: Section 4.4, the same rows in the same order as TextRules in TurboMCPRefusal.cpp. The first phrase
#: found in the first line of a refusal text decides. The test compares the two tables.
TEXT_RULES = (
    ("no tool named", "unknown_tool"), ("no available tool named", "unknown_tool"),
    ("unknown tool", "unknown_tool"), ("no policy entry", "unknown_tool"), ("unknown field", "unknown_field"),
    ("unknown query field", "unknown_field"), ("unknown or case-duplicate field", "unknown_field"),
    ("unknown or output-only parameter", "unknown_field"), ("option:", "unknown_field"),
    ("matches more than one", "ambiguous_id"), ("while connected", "invalid_argument"),
    ("rejected the literal", "invalid_argument"), ("are supported", "unsupported_kind"),
    ("default read-only", "unsupported_kind"), ("not literal defaults", "unsupported_kind"),
    ("is orphaned", "unsupported_kind"), ("compiling", "unsafe_scope"), ("undo unavailable", "unsafe_scope"),
    ("undo is unavailable", "unsafe_scope"), ("transaction unavailable", "unsafe_scope"),
    ("acquire an owned", "unsafe_scope"),
    ("editor transaction is active", "foreign_transaction"), ("during a play session", "play_session"),
    ("session is running or queued", "play_session"),
    ("idle editor", "unsafe_scope"), ("blocked for this editor session", "unsafe_scope"),
    ("undo capture of the host", "unsafe_scope"), ("discovery is still running", "unsafe_scope"),
    ("still scanning", "unsafe_scope"), ("game thread", "unsafe_scope"),
    ("not initialized", "unsafe_scope"), ("prevent deletion", "unsafe_scope"),
    ("references remain", "unsafe_scope"), ("did not finish", "unsafe_scope"),
    ("unsaved changes", "unsafe_scope"), ("tool-held input", "unsafe_scope"),
    ("active tool input", "unsafe_scope"), ("wait for", "unsafe_scope"),
    ("close the asset editor", "unsafe_scope"), ("compile the", "unsafe_scope"),
    ("compile successfully", "unsafe_scope"), ("compile and", "unsafe_scope"),
    ("live world object", "unsafe_scope"), ("is referenced by", "unsafe_scope"),
    ("is used by", "unsafe_scope"), ("references this function", "unsafe_scope"),
    ("overrides this function", "unsafe_scope"), ("dependent map", "unsafe_scope"),
    ("manual dependency review", "unsafe_scope"), ("cannot classify", "unsafe_scope"),
    ("cannot safely", "unsafe_scope"), ("inconsistent", "unsafe_scope"), ("would remove", "unsafe_scope"),
    ("would cross", "unsafe_scope"), ("would overlap", "unsafe_scope"), ("would create", "unsafe_scope"),
    ("would redirect", "unsafe_scope"), ("would change", "unsafe_scope"), ("would move", "unsafe_scope"),
    ("would split", "unsafe_scope"), ("would leave", "unsafe_scope"), ("would partially", "unsafe_scope"),
    ("must retain", "unsafe_scope"), ("is disabled", "unsafe_scope"), ("rendering editor", "unsafe_scope"),
    ("not available yet", "unsafe_scope"), ("is not ready", "unsafe_scope"), ("is inactive", "unsafe_scope"),
    ("an editor is required", "unsafe_scope"), ("requires exactly one live", "unsafe_scope"),
    ("requires exactly one local player", "unsafe_scope"), ("no mapped input device", "unsafe_scope"),
    ("belongs to another pie", "unsafe_scope"), ("outside the pie viewport", "unsafe_scope"),
    ("focus is required", "unsafe_scope"), ("visible geometry", "unsafe_scope"),
    ("already has player input", "unsafe_scope"), ("cannot work here", "unsafe_scope"),
    ("nothing to render", "unsafe_scope"), ("file is read-only", "read_only_file"),
    ("is read-only. check out", "read_only_file"), ("check out the asset", "checkout_required"),
    ("source-control state", "checkout_required"), ("stale", "stale_state"), ("preview again", "stale_state"),
    ("after planning", "stale_state"), ("changed since", "stale_state"), ("changed during", "stale_state"),
    ("restart at", "stale_state"), ("restart with", "stale_state"), ("no longer", "stale_state"),
    ("expired", "stale_state"), ("latest transaction", "stale_state"), ("latest undo entry", "stale_state"),
    ("disappeared", "stale_state"), ("became occupied", "stale_state"), ("unrelated", "unsafe_scope"),
    ("verification failed", "verify_failed"), ("failed verification", "verify_failed"),
    ("did not confirm", "verify_failed"), ("not verified", "verify_failed"), ("rollback", "verify_failed"),
    ("checks failed", "verify_failed"), ("not all applied", "verify_failed"), ("read-back", "verify_failed"),
    ("readback", "verify_failed"), ("differ from the request", "verify_failed"),
    ("changed live state", "verify_failed"), ("changed the requested name", "verify_failed"),
    ("inspect target", "verify_failed"), ("inspect the target", "verify_failed"),
    ("did not change", "verify_failed"), ("cannot recheck", "verify_failed"),
    ("unreal refused", "engine_error"), ("unreal did not", "engine_error"),
    ("could not reserve", "engine_error"), ("did not contain", "engine_error"),
    ("not in an on-screen", "engine_error"), ("ambiguous", "ambiguous_id"),
    ("and so cannot be resolved", "ambiguous_id"), ("matches multiple", "ambiguous_id"),
    ("more than one runtime", "ambiguous_id"), ("in more than one", "ambiguous_id"),
    ("resolve uniquely", "ambiguous_id"), ("must contain only", "invalid_argument"),
    ("not found", "not_found"), ("does not resolve", "not_found"), ("did not resolve", "not_found"),
    ("could not be found", "not_found"), ("could not be loaded", "not_found"), ("could not load", "not_found"),
    ("cannot load", "not_found"), ("did not load", "not_found"), ("is missing", "not_found"),
    ("missing or", "not_found"), ("has no authored graph", "not_found"), ("has no widget named", "not_found"),
    ("has no indexed asset", "not_found"), ("has no node to", "not_found"), ("no graph named", "not_found"),
    ("no graph matches", "not_found"), ("no graph in", "not_found"), ("no node in", "not_found"),
    ("no node with", "not_found"), ("no asset named", "not_found"), ("no asset is named", "not_found"),
    ("no toolset named", "not_found"), ("no check is named", "not_found"), ("matches function", "not_found"),
    ("no runtime button matches", "not_found"), ("implemented interface matches", "not_found"),
    ("not owned by", "not_found"), ("not declared by", "not_found"), ("are not in", "not_found"),
    ("asked for box", "not_found"), ("unknown excluded", "not_found"), ("no saved package", "not_found"),
    ("no undo transaction", "not_found"), ("no data table", "not_found"), ("no blueprint to", "not_found"),
    ("no editor opened", "not_found"), ("not in the asset registry", "not_found"),
    ("has no pin named", "not_found"), ("unknown output", "not_found"), ("does not identify", "not_found"),
    ("not supported", "unsupported_kind"), ("unsupported", "unsupported_kind"),
    ("not implemented", "unsupported_kind"), ("does not support", "unsupported_kind"),
    ("supported only", "unsupported_kind"), ("supports blueprint", "unsupported_kind"),
    ("supports saved", "unsupported_kind"), ("supports materials", "unsupported_kind"),
    ("currently supports", "unsupported_kind"), ("not a blueprint", "unsupported_kind"),
    ("is not a widget blueprint", "unsupported_kind"), ("not a material", "unsupported_kind"),
    ("is not a texture", "unsupported_kind"), ("not a datatable", "unsupported_kind"),
    ("not a user-defined struct", "unsupported_kind"), ("and only", "unsupported_kind"),
    ("a variable can be", "unsupported_kind"), ("these readers take", "unsupported_kind"),
    ("can only", "unsupported_kind"), ("cannot be made const", "unsupported_kind"),
    ("calls a non-const", "unsupported_kind"), ("cannot contain", "unsupported_kind"),
    ("not removable here", "unsupported_kind"), ("is read-only here", "unsupported_kind"),
    ("cannot be renamed", "unsupported_kind"), ("has no editable", "unsupported_kind"),
    ("has no row struct", "unsupported_kind"), ("has no widget tree", "unsupported_kind"),
    ("has no material", "unsupported_kind"), ("has no schema", "unsupported_kind"),
    ("has no package", "unsupported_kind"), ("has no usable package", "unsupported_kind"),
    ("has no parent slot", "unsupported_kind"), ("has no free child slot", "unsupported_kind"),
    ("has no function graphs", "unsupported_kind"), ("has no graphs", "unsupported_kind"),
    ("has no flow nodes", "unsupported_kind"), ("cannot accept a child", "unsupported_kind"),
    ("contains authored logic", "unsupported_kind"), ("class differs", "unsupported_kind"),
    ("signatures differ", "unsupported_kind"), ("has designer bindings", "unsupported_kind"),
    ("has explicit navigation", "unsupported_kind"), ("references a widget outside", "unsupported_kind"),
    ("different type or default", "unsupported_kind"), ("must derive from", "unsupported_kind"),
    ("must be a widget blueprint", "unsupported_kind"), ("must be widget blueprints", "unsupported_kind"),
    ("must be a concrete", "unsupported_kind"), ("must be a blueprint", "unsupported_kind"),
    ("is not a registered", "unsupported_kind"), ("exactly one entry", "unsupported_kind"),
    ("no entry node", "unsupported_kind"), ("choose a blueprint-owned", "unsupported_kind"),
    ("use an executable blueprint", "unsupported_kind"), ("select a successfully", "unsupported_kind"),
    ("select an owned", "unsupported_kind"), ("does not perform", "unsupported_kind"),
    ("support this tool", "unsupported_kind"), ("has no stable", "unsupported_kind"),
    ("only saved assets", "unsupported_kind"), ("their own asset types", "unsupported_kind"),
    ("incompatible", "unsupported_kind"), ("cannot be constructed", "unsupported_kind"),
    ("cycle", "unsupported_kind"), ("cyclic", "unsupported_kind"), ("repair it", "unsupported_kind"),
    ("repair them", "unsupported_kind"), ("not eligible", "unsupported_kind"),
    ("is not an editor kind", "unsupported_kind"), ("budget", "budget"), ("output limit", "budget"),
    ("split the list", "budget"), ("-seed limit", "budget"), ("zoom range", "budget"),
    ("minimum canvas zoom", "budget"), ("minimum zoom", "budget"), ("edge limit", "budget"),
    ("direct candidate packages", "budget"), ("packages refer directly", "budget"), ("do not fit", "budget"), ("must be", "invalid_argument"),
    ("must contain", "invalid_argument"), ("must name", "invalid_argument"),
    ("must equal", "invalid_argument"), ("must have", "invalid_argument"), ("must not", "invalid_argument"),
    ("must omit", "invalid_argument"), ("must resolve", "invalid_argument"),
    ("must exist", "invalid_argument"), ("must exactly", "invalid_argument"),
    ("must identify", "invalid_argument"), ("must list", "invalid_argument"),
    ("must form", "invalid_argument"), ("must keep", "invalid_argument"),
    ("may contain only", "invalid_argument"), ("accepts only", "invalid_argument"),
    ("accepts action", "invalid_argument"), ("invalid", "invalid_argument"), ("malformed", "invalid_argument"),
    ("required", "invalid_argument"), ("requires", "invalid_argument"), ("require ", "invalid_argument"),
    ("needs", "invalid_argument"), ("is not a ", "invalid_argument"), ("is not an ", "invalid_argument"),
    ("is not something", "invalid_argument"), ("is neither", "invalid_argument"),
    ("cannot be a ", "invalid_argument"), ("cannot be an ", "invalid_argument"),
    ("cannot be combined", "invalid_argument"), ("cannot be moved", "invalid_argument"),
    ("conflict", "invalid_argument"), ("collides", "invalid_argument"), ("collision", "invalid_argument"),
    ("already", "invalid_argument"), ("also belongs", "invalid_argument"), ("duplicate", "invalid_argument"),
    ("repeat", "invalid_argument"), ("more than once", "invalid_argument"), ("twice", "invalid_argument"),
    ("exceed", "invalid_argument"), ("is too long", "invalid_argument"), ("is limited to", "invalid_argument"),
    ("oversized", "invalid_argument"), ("overflow", "invalid_argument"), ("outside", "invalid_argument"),
    ("nonnegative", "invalid_argument"), ("given", "invalid_argument"), ("unterminated", "invalid_argument"),
    ("unbalanced", "invalid_argument"), ("never closed", "invalid_argument"),
    ("is not closed", "invalid_argument"), ("expected", "invalid_argument"), ("no `=`", "invalid_argument"),
    ("has no ':'", "invalid_argument"), ("has no type", "invalid_argument"),
    ("has no name", "invalid_argument"), ("has a value and no field", "invalid_argument"),
    ("names no row", "invalid_argument"), ("but names none", "invalid_argument"),
    ("fields are", "invalid_argument"), ("belongs to target", "invalid_argument"),
    ("specify ", "invalid_argument"), ("supply ", "invalid_argument"), ("provide ", "invalid_argument"),
    ("leave asset empty", "invalid_argument"), ("use toolname", "invalid_argument"),
    ("pass an explicit", "invalid_argument"), ("was named", "invalid_argument"),
    ("was provided", "invalid_argument"), ("nothing to do", "invalid_argument"),
    ("is empty", "invalid_argument"), ("empty entry", "invalid_argument"), ("blank entry", "invalid_argument"),
    ("contains an empty", "invalid_argument"), ("may descend", "invalid_argument"),
    ("may traverse", "invalid_argument"), ("at most", "invalid_argument"),
    ("not valid json", "invalid_argument"), ("pass execution=allow", "invalid_argument"),
    ("not finite", "invalid_argument"), ("is not parameter", "invalid_argument"),
    ("is bound to the editor", "invalid_argument"), ("does not start with", "invalid_argument"),
    ("does not say", "invalid_argument"), ("not both", "invalid_argument"),
    ("accept exact", "invalid_argument"), ("use one exact", "invalid_argument"),
    ("no operations", "invalid_argument"), ("cannot connect", "invalid_argument"),
    ("wrong json type", "invalid_argument"), ("has no asset name", "invalid_argument"),
    ("does not belong", "invalid_argument"), ("no mounted", "invalid_argument"),
    ("has to ", "invalid_argument"), ("without `=`", "invalid_argument"), ("has no value", "invalid_argument"),
    ("has no class", "invalid_argument"), ("has no path", "invalid_argument"),
    ("no outputs selected", "invalid_argument"), ("could not ", "engine_error"),
    ("write failed", "engine_error"), ("failed after", "engine_error"), ("copy failed", "engine_error"),
    ("growth failed", "engine_error"), ("promotion failed", "engine_error"),
    ("mapping failed", "engine_error"), ("migration failed", "engine_error"),
    ("migration lost", "engine_error"), ("unavailable", "engine_error"), ("is not available", "engine_error"),
    ("no active top-level", "engine_error"), ("editor refused", "engine_error"),
    ("creator refused", "engine_error"), ("creator returned nothing", "engine_error"),
    ("schema refused", "engine_error"), ("graph refused", "engine_error"), ("did not open", "engine_error"),
    ("gave no", "engine_error"), ("no usable geometry", "engine_error"), ("no measurable", "engine_error"),
    ("no measured bounds", "engine_error"), ("scan is incomplete", "engine_error"),
    ("has no native", "engine_error"), ("did not accept", "engine_error"),
    ("did not allocate", "engine_error"), ("did not retain", "engine_error"),
    ("panel reports no", "engine_error"), ("not rendering", "engine_error"), ("cannot render", "engine_error"),
    ("did not answer", "engine_error"), ("would not parse", "engine_error"),
    ("reported no pins", "engine_error"), ("flat colour", "engine_error"),
    ("cannot be compiled", "unsupported_kind"), ("mounted filename", "engine_error"),
    ("no confirmed", "verify_failed"),
    # Reasons of plans.
    ("names no node, and patch", "invalid_argument"), ("will not guess", "ambiguous_id"),
    ("differ only in letter case", "ambiguous_id"), ("any more", "stale_state"),
    ("at apply time", "stale_state"), ("between the plan and the apply", "stale_state"),
    ("names no node", "not_found"), ("does not exist", "not_found"), ("has no unique", "not_found"),
    ("own keys look like", "not_found"), ("is absent at", "not_found"), ("matched nothing", "not_found"),
    ("refused rather than mutated", "unsupported_kind"), ("cannot accept a literal", "unsupported_kind"),
    ("no complete edit export", "unsupported_kind"), ("cannot be copied", "unsupported_kind"),
    ("latent", "unsupported_kind"), ("no compatible", "unsupported_kind"),
    ("not a uk2node", "unsupported_kind"), ("is not usable here", "unsupported_kind"),
    ("not a call node", "unsupported_kind"), ("cannot create ", "unsupported_kind"),
    ("reader-only", "invalid_argument"), ("no preceding node form", "invalid_argument"),
    ("remove the comment to create", "invalid_argument"), ("writes no pin value", "invalid_argument"),
    ("describes no existing node", "invalid_argument"), ("before the first form", "invalid_argument"),
    ("both a literal and a link", "invalid_argument"), ("replaces the link", "invalid_argument"),
    ("schema refuses", "invalid_argument"), ("does not match the selected graph", "invalid_argument"),
    ("without an explicit deletion", "invalid_argument"), ("omitted input", "invalid_argument"),
    ("to the same graph", "invalid_argument"), ("use a function identifier", "invalid_argument"),
    ("an unselected node", "invalid_argument"), ("no external input or output", "invalid_argument"),
    ("merges two source pins", "invalid_argument"), ("refuses default", "invalid_argument"),
    ("not writable", "invalid_argument"), ("escape", "invalid_argument"), ("not a wire", "invalid_argument"),
    ("empty node or pin", "invalid_argument"), ("no words to match", "invalid_argument"),
    ("did not make the link", "engine_error"), ("protected from deletion", "unsafe_scope"),
    ("blocked by", "unsafe_scope"), ("does not fit", "unsafe_scope"), ("coordinate range", "unsafe_scope"),
    ("in 64 bits", "unsafe_scope"), ("placement refused", "unsafe_scope"),
    ("owned child objects after", "invalid_argument"), ("use numeric property text", "invalid_argument"),
    ("select an existing data asset", "unsupported_kind"), ("out of scope for this tool", "unsupported_kind"),
    ("need manual inspection", "unsupported_kind"), ("structural blueprint changes", "unsupported_kind"),
    ("has no owned child", "not_found"),
    ("has no comment box", "not_found"), ("owner is unresolved", "not_found"),
    ("cannot be inspected yet", "unsafe_scope"), ("no representable position", "unsafe_scope"),
    ("default cannot be read", "engine_error"), ("did not produce an execution", "engine_error"),
    ("cannot parse", "engine_error"), ("changed before", "stale_state"), ("offset is too large", "unsafe_scope"),
    ("no path from", "verify_failed"), ("preflight refused", "verify_failed"),
)
MAX_REFUSAL_TEXT_CHARS = 512

BLOCKING_CODES = ("policy", "play_session", "foreign_transaction", "unsafe_scope")
TURBOMCP_TOOL = re.compile(r"^(Read|Look|Preview|Edit)TurboMCP[A-Za-z0-9]+$")
RESULT_MARKER = "; tmcp-result-v1:"


def split_words(text):
    """CamelCase words, with the boundaries of SplitWords in TurboMCPTelemetryCore.cpp."""
    words = []
    start = None

    def is_upper(c):
        return "A" <= c <= "Z"

    def is_lower(c):
        return "a" <= c <= "z"

    def is_digit(c):
        return "0" <= c <= "9"

    for index, c in enumerate(text):
        if not (is_upper(c) or is_lower(c) or is_digit(c)):
            if start is not None:
                words.append(text[start:index])
                start = None
            continue
        if start is None:
            start = index
            continue
        previous = text[index - 1]
        next_lower = index + 1 < len(text) and is_lower(text[index + 1])
        boundary = ((is_upper(c) and (is_lower(previous) or is_digit(previous)))
                    or (is_upper(c) and is_upper(previous) and next_lower)
                    or (is_digit(c) != is_digit(previous)))
        if boundary:
            words.append(text[start:index])
            start = index
    if start is not None:
        words.append(text[start:])
    return words


def family_of(text):
    words = [word.lower() for word in split_words(text)]
    for family, keyword in FAMILY_RULES:
        needle = [word.lower() for word in split_words(keyword)]
        for start in range(0, len(words) - len(needle) + 1):
            if needle and words[start:start + len(needle)] == needle:
                return family
    return "other"


def bare_name(name):
    return name.rsplit(".", 1)[-1] if name and not name.endswith(".") else name


def family_of_call(origin, toolset, tool):
    if origin == "TurboMCP":
        index = tool.find("TurboMCP")
        return family_of(tool if index < 0 else tool[index + 8:])
    return family_of(bare_name(toolset) + "." + bare_name(tool))


def from_result_code(code):
    if code in tmcp_result.REFUSAL_CODES:
        return code
    for name, refusal in RESULT_CODE_RULES:
        if code == name:
            return refusal
    for suffix, refusal in SUFFIX_RULES:
        if code.endswith(suffix):
            return refusal
    for prefix, refusal in PREFIX_RULES:
        if code.startswith(prefix):
            return refusal
    return "other"


#: SkipNames: a quoted value or a content path. An apostrophe inside a word does not start a quote.
QUOTED_NAME = re.compile(r"(?<![a-z0-9_])'.*?'(?![a-z0-9_])" + r'|"[^"]*"|(?<![^ ])/[^ ]*')


def from_refusal_text(text):
    """FromRefusalText: the first phrase of TEXT_RULES in the first line, without case and names."""
    line = re.split(r"\n|\r|\\[nr]", text or "", maxsplit=1)[0][:MAX_REFUSAL_TEXT_CHARS].lower()
    line = QUOTED_NAME.sub("'", line)
    for phrase, refusal in TEXT_RULES:
        if phrase in line:
            return refusal
    return "other"


#: FindLegacyRefusal: `error:`, `refused:`, `failed:` in any case, and `unchanged` only before `refused`.
LEGACY_REFUSAL = re.compile(r"\s*(?:(?i:error|refused|failed):|unchanged: *refused(?:[;:,. ]|$)"
                            r"|unchanged(?:\r?\n|\\r\\n|\\n)refused:)")


def legacy_refusal_body(text):
    """The text after the refusal token of an answer without a result line, or None."""
    match = LEGACY_REFUSAL.match(text or "")
    return text[match.end():] if match else None


def unwrap_envelope(text):
    """The tool text inside the engine `returnValue` envelope, and whether it is still JSON-escaped.

    The log keeps 4000 characters of a long answer, so a cut envelope does not parse. Its text is
    then read in its escaped form.
    """
    match = re.match(r'\s*\{\s*"returnValue"\s*:\s*"', text)
    if not match:
        return text, False
    try:
        value = json.loads(text)
    except ValueError:
        value = None
    if isinstance(value, dict) and isinstance(value.get("returnValue"), str):
        return value["returnValue"], False
    return text[match.end():], True


def classify_result(text, error):
    """Section 4.4 for a record that has no `refusal` field (a log written before 2.0.0)."""
    text, escaped = unwrap_envelope(text or "")
    marker = text.rfind(RESULT_MARKER)
    if marker >= 0:
        rest = text[marker + len(RESULT_MARKER):]
        if escaped:
            rest = rest.split("\\n", 1)[0].replace('\\"', '"')
        line = rest.split("\n", 1)[0].strip()
        try:
            # raw_decode ignores the tail of the envelope after the object.
            fields, _ = json.JSONDecoder().raw_decode(line)
        except ValueError:
            fields = None
        if isinstance(fields, dict) and isinstance(fields.get("outcome"), str):
            if fields["outcome"] in ("refused", "failed"):
                refusal = fields.get("refusal")
                if refusal in tmcp_result.REFUSAL_CODES:
                    return refusal
                return from_result_code(str(fields.get("code", "")))
            return None
    if error:
        return "engine_error"
    body = legacy_refusal_body(text)
    return None if body is None else from_refusal_text(body)


def args_hash(arguments):
    """First 8 bytes of SHA-1 of the UTF-8 text, as FTurboMCPCallLog::HashArguments."""
    return hashlib.sha1(arguments.encode("utf-8")).hexdigest()[:16]


def hash_name(name):
    """`hash:` and 12 hex digits of SHA-1, as TurboMCPTelemetry::HashName."""
    return "hash:" + hashlib.sha1(name.encode("utf-8")).hexdigest()[:12]


def parse_time(value):
    if not isinstance(value, str) or not value:
        return None
    text = value[:-1] + "+00:00" if value.endswith("Z") else value
    try:
        return datetime.datetime.fromisoformat(text).timestamp()
    except ValueError:
        return None


def default_logs(project):
    folder = pathlib.Path(project) / "Saved" / "Logs"
    return [folder / "TurboMCPCalls.jsonl.1", folder / "TurboMCPCalls.jsonl"]


def read_records(paths):
    """Records in file order. The backup .1 comes before the active file."""
    records = []
    stats = {"files": 0, "records": 0, "malformed": 0}
    for path in paths:
        path = pathlib.Path(path)
        if not path.is_file():
            continue
        stats["files"] += 1
        with path.open("r", encoding="utf-8", errors="replace") as handle:
            for line in handle:
                if not line.strip():
                    continue
                try:
                    record = json.loads(line)
                except ValueError:
                    stats["malformed"] += 1
                    continue
                if not isinstance(record, dict):
                    stats["malformed"] += 1
                    continue
                stats["records"] += 1
                records.append(record)
    return records, stats


def to_call(record):
    """Section 3.1: a counted call, or None."""
    if record.get("phase") != "end":
        return None
    source = record.get("source")
    toolset = str(record.get("toolset") or "")
    tool = str(record.get("tool") or "")
    error = record.get("error") is True
    refusal = record.get("refusal")
    if refusal not in tmcp_result.REFUSAL_CODES:
        refusal = None
    if source == "plugin":
        origin = "TurboMCP"
        if refusal is None:
            refusal = classify_result(record.get("result"), error)
    elif source == "engine":
        # The record of the tool that ran already counts a dispatch.
        if bare_name(toolset).startswith("TurboMCP") or (toolset, tool) == ("(top-level)", "call_tool"):
            return None
        origin = "Engine"
        if refusal is None and error:
            refusal = "engine_error"
    else:
        return None

    digest = record.get("args_hash")
    if not (isinstance(digest, str) and re.match(r"^[0-9a-f]{16}$", digest)):
        digest = None
        omitted = record.get("omitted_utf8_bytes")
        arguments = record.get("arguments")
        if origin == "TurboMCP" and isinstance(arguments, str) and arguments and not (
                isinstance(omitted, dict) and "arguments" in omitted):
            digest = args_hash(arguments)
    chars = record.get("result_chars")
    return {
        "origin": origin,
        "toolset": toolset,
        "tool": tool,
        "refusal": refusal,
        "chars": chars if isinstance(chars, int) else None,
        "hash": digest,
        "time": parse_time(record.get("time")),
    }


def within(now, entry, max_calls, max_seconds, index):
    if index - entry["index"] > max_calls:
        return False
    if now is not None and entry["time"] is not None and now - entry["time"] > max_seconds:
        return False
    return True


def aggregate(records, limits=None):
    """Per-tool statistics with the friction rules of section 5.3."""
    limits = dict(LIMITS, **(limits or {}))
    tools = {}
    recent_refusals = []
    recent_calls = []
    skipped = 0
    index = 0

    def row_of(origin, toolset, tool):
        key = (origin, toolset, tool)
        if key not in tools:
            tools[key] = {"origin": origin, "toolset": toolset, "tool": tool,
                          "family": family_of_call(origin, toolset, tool), "calls": 0, "succeeded": 0,
                          "failed": 0, "blocked": 0, "friction": {}}
        return tools[key]

    def friction_of(row, code):
        key = code or "none"
        if key not in row["friction"]:
            row["friction"][key] = {"refusal_code": key, "refusals": 0, "fallback_to_engine": 0,
                                    "retries": 0, "oversize_responses": 0}
        return row["friction"][key]

    for record in records:
        call = to_call(record)
        if call is None:
            skipped += 1
            continue
        index += 1
        now = call["time"]
        row = row_of(call["origin"], call["toolset"], call["tool"])
        row["calls"] += 1
        code = call["refusal"]
        if code is None:
            row["succeeded"] += 1
        elif code in BLOCKING_CODES:
            row["blocked"] += 1
        else:
            row["failed"] += 1

        recent_refusals = [entry for entry in recent_refusals
                           if within(now, entry, limits["fallback_max_calls"], limits["fallback_max_seconds"], index)]
        if call["origin"] == "Engine":
            family = family_of_call("Engine", call["toolset"], call["tool"])
            if family == "other":
                continue
            for position in range(len(recent_refusals) - 1, -1, -1):
                entry = recent_refusals[position]
                if entry["family"] == family:
                    friction_of(tools[entry["key"]], entry["code"])["fallback_to_engine"] += 1
                    del recent_refusals[position]
                    break
            continue

        key = (call["origin"], call["toolset"], call["tool"])
        if code is not None:
            friction_of(row, code)["refusals"] += 1
            recent_refusals.append({"key": key, "family": row["family"], "code": code, "time": now, "index": index})
        if call["chars"] is not None and call["chars"] >= limits["oversize_chars"]:
            friction_of(row, code)["oversize_responses"] += 1
        if call["hash"] is None:
            continue
        recent_calls = [entry for entry in recent_calls
                        if within(now, entry, limits["retry_max_calls"], limits["retry_max_seconds"], index)]
        for entry in reversed(recent_calls):
            if entry["key"] == key and entry["hash"] == call["hash"]:
                friction_of(row, entry["code"])["retries"] += 1
                break
        recent_calls.append({"key": key, "hash": call["hash"], "code": code, "time": now, "index": index})

    return tools, skipped


def public_name(row, show_engine_names):
    """Section 5.5 without the plugin manager: TurboMCP names in clear, other names hashed by default."""
    if row["origin"] == "TurboMCP":
        tool = row["tool"] if TURBOMCP_TOOL.match(row["tool"]) else hash_name(row["tool"])
        return tool
    if show_engine_names or row["toolset"] == "(top-level)":
        return "engine:" + bare_name(row["toolset"]) + "." + bare_name(row["tool"])
    return "engine:" + hash_name(row["toolset"] + "." + row["tool"])


def build_report(records, stats, show_engine_names=False, limits=None):
    tools, skipped = aggregate(records, limits)
    rows = []
    for row in tools.values():
        friction = sorted(row["friction"].values(), key=lambda item: item["refusal_code"])
        refusals = {item["refusal_code"]: item["refusals"] for item in friction if item["refusals"]}
        rows.append({
            "origin": row["origin"],
            "tool": public_name(row, show_engine_names),
            "family": row["family"],
            "calls": row["calls"],
            "succeeded": row["succeeded"],
            "failed": row["failed"],
            "blocked": row["blocked"],
            "refusals": refusals,
            "fallback_to_engine": sum(item["fallback_to_engine"] for item in friction),
            "retries": sum(item["retries"] for item in friction),
            "oversize_responses": sum(item["oversize_responses"] for item in friction),
            "friction": friction,
        })
    rows.sort(key=lambda item: (item["origin"] != "TurboMCP", -item["calls"], item["tool"]))
    source = dict(stats)
    source["calls"] = sum(item["calls"] for item in rows)
    source["skipped"] = skipped
    return {"schema": SCHEMA, "source": source, "limits": dict(LIMITS, **(limits or {})), "tools": rows}


def render_table(report):
    header = ("Tool", "Calls", "Refusals by code", "Fallback", "Retries", "Oversize")
    lines = []
    for row in report["tools"]:
        refusals = ", ".join("%s=%d" % (code, count) for code, count in sorted(row["refusals"].items())) or "-"
        lines.append((row["tool"], str(row["calls"]), refusals, str(row["fallback_to_engine"]),
                      str(row["retries"]), str(row["oversize_responses"])))
    widths = [max(len(header[column]), *(len(line[column]) for line in lines)) if lines else len(header[column])
              for column in range(len(header))]
    out = ["  ".join(header[column].ljust(widths[column]) for column in range(len(header))).rstrip()]
    out.append("  ".join("-" * width for width in widths))
    for line in lines:
        out.append("  ".join(line[column].ljust(widths[column]) for column in range(len(header))).rstrip())
    source = report["source"]
    out.append("")
    out.append("%d call(s) from %d record(s) in %d file(s); %d record(s) not counted; %d malformed line(s)."
               % (source["calls"], source["records"], source["files"], source["skipped"], source["malformed"]))
    return "\n".join(out)


def main(argv=None):
    parser = argparse.ArgumentParser(description="Friction statistics from the local TurboMCP call log.")
    parser.add_argument("--project", help="project directory that holds Saved/Logs/TurboMCPCalls.jsonl")
    parser.add_argument("--log", action="append", default=[], help="a call log file; repeat in time order")
    parser.add_argument("--json", action="store_true", help="print JSON instead of a table")
    parser.add_argument("--show-engine-names", action="store_true",
                        help="print engine tool names in clear (local diagnosis only)")
    args = parser.parse_args(argv)
    if not args.log and not args.project:
        parser.error("give --project or --log")
    paths = args.log or default_logs(args.project)
    records, stats = read_records(paths)
    if stats["files"] == 0:
        print("FAIL: no call log file was found. Enable the call log in the TurboMCP panel first.")
        return 2
    report = build_report(records, stats, args.show_engine_names)
    if args.json:
        print(json.dumps(report, indent=2, sort_keys=True))
    else:
        print(render_table(report))
    return 0


if __name__ == "__main__":
    sys.exit(main())
