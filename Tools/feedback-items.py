# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
"""Structured session report items: validate, allocate IDs, sign and draft issues, offline.

One item is one JSON object on one line of a `.items.jsonl` file. The closed schema is in
skills/turbomcp-session-report/references/items-format.md. The flow is in docs/feedback-flow.md.
The script reads and writes local files only. It never calls GitHub and never overwrites a file.
An error message names the file, the line and the rule, never the rejected text.

Usage:
    python Tools/feedback-items.py validate <items.jsonl> ...
    python Tools/feedback-items.py next-id <PREFIX> <items.jsonl> ...
    python Tools/feedback-items.py signature <items.jsonl> ...
    python Tools/feedback-items.py drafts --out <folder> [--friction <friction.json>] <items.jsonl> ...
"""

from __future__ import annotations

import argparse
import datetime
import importlib.util
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "Tools"))
import tmcp_result  # noqa: E402

_spec = importlib.util.spec_from_file_location(
    "check_report", ROOT / "skills" / "turbomcp-session-report" / "scripts" / "check_report.py")
check_report = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(check_report)

SCHEMA = 1
ID_PATTERN = re.compile(r"^([A-Z]{2,3})-(\d{2,})$")
REPORT_PATTERN = re.compile(r"^(\d{4})-(\d{2})-(\d{2})_S(\d+)$")
TOOL_PATTERN = re.compile(r"^(?:(?:Read|Look|Preview|Edit)TurboMCP[A-Za-z0-9]+|engine|none)$")

ENUMS = {
    "type": ("defect", "limitation", "usability", "proposal", "positive"),
    "severity": ("high", "medium", "low", "positive"),
    "refusal_code": tmcp_result.REFUSAL_CODES + ("none",),
    "reproduction": ("observed_once", "repeated", "not_reproduced"),
    "workaround_result": ("worked", "failed", "not_tried", "none"),
}
TEXT_FIELDS = ("title", "observed", "expected", "impact", "state_after", "workaround", "proposed")
REQUIRED = ("schema", "id", "report", "title", "type", "severity", "tool", "refusal_code", "reproduction",
            "observed", "expected", "impact", "state_after", "workaround", "workaround_result")
OPTIONAL = ("steps", "proposed", "recurrence", "occurrences")
MAX_TEXT = {"title": 120}
DEFAULT_MAX_TEXT = 1000
SEVERITY_ORDER = {"high": 0, "medium": 1, "low": 2, "positive": 3}
LABELS = {"defect": "bug", "limitation": "enhancement", "usability": "enhancement", "proposal": "enhancement"}


def text_errors(field, value):
    """Sanitization rules of check_report.py applied to one free text value. Names rules, not text."""
    errors = []
    if not isinstance(value, str):
        return [field + ": must be a string"]
    limit = MAX_TEXT.get(field, DEFAULT_MAX_TEXT)
    if not value.strip():
        errors.append(field + ": empty")
    if len(value) > limit:
        errors.append(field + ": longer than %d characters" % limit)
    if any(ord(c) < 32 or ord(c) > 126 for c in value):
        errors.append(field + ": printable-ascii (one line, no control character)")
    for rule, pattern in check_report.RULES.items():
        if re.search(pattern, value):
            errors.append(field + ": " + rule)
    return errors


def item_errors(item):
    """Every rule that one item breaks. An empty list means the item is valid."""
    if not isinstance(item, dict):
        return ["not a JSON object"]
    errors = []
    for key in item:
        if key not in REQUIRED and key not in OPTIONAL:
            errors.append("unknown key: " + (key if re.match(r"^[a-z_]{1,32}$", key) else "(not shown)"))
    for key in REQUIRED:
        if key not in item:
            errors.append("missing key: " + key)
    if "schema" in item and item["schema"] != SCHEMA:
        errors.append("schema: must be 1")
    if "id" in item and not (isinstance(item["id"], str) and ID_PATTERN.match(item["id"])):
        errors.append("id: must be PREFIX-NN, a 2 or 3 letter prefix and at least 2 digits")
    if "report" in item and not (isinstance(item["report"], str) and REPORT_PATTERN.match(item["report"])):
        errors.append("report: must be YYYY-MM-DD_S<n>")
    if "tool" in item and not (isinstance(item["tool"], str) and TOOL_PATTERN.match(item["tool"])):
        errors.append("tool: a public TurboMCP tool name, engine or none")
    for key, allowed in ENUMS.items():
        if key in item and item[key] not in allowed:
            errors.append("%s: not one of the allowed values" % key)
    for key in TEXT_FIELDS:
        if key in item:
            errors.extend(text_errors(key, item[key]))
    if "steps" in item:
        steps = item["steps"]
        if not isinstance(steps, list) or not 1 <= len(steps) <= 10:
            errors.append("steps: a list of 1 to 10 strings")
        else:
            for step in steps:
                errors.extend(text_errors("steps", step))
    if "recurrence" in item:
        earlier = item["recurrence"]
        if not isinstance(earlier, list) or any(not (isinstance(value, str) and ID_PATTERN.match(value))
                                                for value in earlier):
            errors.append("recurrence: a list of earlier item IDs")
    if "occurrences" in item and not (isinstance(item["occurrences"], int) and item["occurrences"] >= 1):
        errors.append("occurrences: an integer of 1 or more")
    if item.get("type") == "positive" and item.get("severity") not in (None, "positive"):
        errors.append("severity: a positive item has severity positive")
    return errors


def load_items(paths):
    """(items, errors). An error is (file name, line, rule). Duplicate IDs are errors."""
    items = []
    errors = []
    seen = {}
    for path in paths:
        path = pathlib.Path(path)
        try:
            lines = path.read_text(encoding="ascii").splitlines()
        except (OSError, UnicodeError):
            errors.append((path.name, 0, "unreadable or not ASCII"))
            continue
        for number, line in enumerate(lines, 1):
            if not line.strip():
                continue
            try:
                item = json.loads(line)
            except ValueError:
                errors.append((path.name, number, "not valid JSON"))
                continue
            problems = item_errors(item)
            errors.extend((path.name, number, problem) for problem in problems)
            if problems:
                continue
            if item["id"] in seen:
                errors.append((path.name, number, "duplicate id " + item["id"]))
                continue
            seen[item["id"]] = True
            items.append(item)
    return items, errors


def next_id(prefix, items, reserved=()):
    if not re.match(r"^[A-Z]{2,3}$", prefix):
        raise ValueError("prefix must be 2 or 3 upper-case letters")
    highest = 0
    for value in [item["id"] for item in items] + list(reserved):
        match = ID_PATTERN.match(value)
        if match and match.group(1) == prefix:
            highest = max(highest, int(match.group(2)))
    return "%s-%02d" % (prefix, highest + 1)


def signature(item):
    return "%s|%s" % (item["tool"], item["refusal_code"])


def tracking_id(item):
    """The issue tracking ID, as `DEC19-AD05` for item AD-05 of report 2026-12-19_S1."""
    year, month, day, _ = REPORT_PATTERN.match(item["report"]).groups()
    date = datetime.date(int(year), int(month), int(day))
    return "%s%s-%s" % (date.strftime("%b").upper(), day, item["id"].replace("-", ""))


def friction_rows(friction, tool, code):
    """The friction statistics of one TurboMCP tool and refusal code, from `friction-report.py --json`."""
    if not friction:
        return None
    for row in friction.get("tools", []):
        if row.get("origin") == "TurboMCP" and row.get("tool") == tool:
            matching = [entry for entry in row.get("friction", []) if entry.get("refusal_code") == code]
            return {
                "calls": row.get("calls", 0),
                "refusals": sum(entry.get("refusals", 0) for entry in matching),
                "fallback_to_engine": row.get("fallback_to_engine", 0),
                "retries": row.get("retries", 0),
                "oversize_responses": row.get("oversize_responses", 0),
            }
    return None


def unique(values):
    """The values in order, each once. Merged items often repeat a step or an expectation."""
    seen = set()
    return [value for value in values if not (value in seen or seen.add(value))]


def render_draft(group, friction):
    """One issue draft in the form of the existing field-report issues."""
    group = sorted(group, key=lambda item: (SEVERITY_ORDER[item["severity"]], item["id"]))
    lead = group[0]
    key = signature(lead)
    title = "[%s] %s" % (tracking_id(lead), lead["title"])
    labels = sorted({LABELS.get(item["type"], "enhancement") for item in group} | {"field-report"})
    lines = ["<!-- title: %s -->" % title, "<!-- labels: %s -->" % ", ".join(labels),
             "<!-- signature: %s -->" % key, ""]
    for item in group:
        lines.append("Tracking ID: `%s` (field report %s, item %s)" % (tracking_id(item), item["report"], item["id"]))
    lines += ["", "## Summary", ""]
    if lead["tool"] == "engine":
        subject = "An engine tool"
    elif lead["tool"] == "none":
        subject = "No single tool"
    else:
        subject = "`%s`" % lead["tool"]
    code = "" if lead["refusal_code"] == "none" else " Refusal code: `%s`." % lead["refusal_code"]
    lines.append("%s: %s.%s" % (subject, lead["title"].rstrip("."), code))
    for item in group:
        reproduction = item["reproduction"].replace("_", " ")
        lines += ["", "## Observed (%s, %s, item %s)" % (reproduction, item["report"][:10], item["id"]), "",
                  "- " + item["observed"]]
        if "occurrences" in item:
            lines.append("- Occurrences: %d." % item["occurrences"])
    steps = unique(step for item in group for step in item.get("steps", []))
    lines += ["", "## Trigger", ""]
    lines += ["%d. %s" % (number, step) for number, step in enumerate(steps, 1)] or ["Not described in the report."]
    expected = unique(item["expected"] for item in group)
    lines += ["", "## Expected", ""] + ["- " + value for value in expected]
    lines += ["", "## Impact", ""] + ["- " + value for value in unique(item["impact"] for item in group)]
    proposed = unique(item["proposed"] for item in group if item.get("proposed"))
    lines += ["", "## Proposed behavior", ""] + (proposed or ["None in the report. See Expected."])
    lines += ["", "## Acceptance", ""] + ["- [ ] " + value for value in expected]
    lines += ["", "## Friction statistics (local call log)", ""]
    stats = friction_rows(friction, lead["tool"], lead["refusal_code"])
    if stats is None:
        lines.append("No friction statistics were supplied for this tool.")
    else:
        lines += ["| Calls | Refusals with this code | Fallbacks to engine | Retries | Oversize responses |",
                  "| --- | --- | --- | --- | --- |",
                  "| %d | %d | %d | %d | %d |" % (stats["calls"], stats["refusals"], stats["fallback_to_engine"],
                                                 stats["retries"], stats["oversize_responses"])]
    lines += ["", "## Field report details (sanitized)", ""]
    for item in group:
        lines.append("**%s workaround:** %s (%s)." % (item["id"], item["workaround"].rstrip("."),
                                                     item["workaround_result"].replace("_", " ")))
        lines.append("")
        lines.append("**%s state after:** %s" % (item["id"], item["state_after"]))
        lines.append("")
        recurrence = ", ".join(item.get("recurrence", [])) or "no earlier item named"
        lines.append("**%s recurrence:** %s." % (item["id"], recurrence))
        lines.append("")
    lines.append("A field report is not a confirmed root cause. Use a synthetic reproduction.")
    return "\n".join(lines) + "\n"


def draft_name(key):
    return re.sub(r"[^A-Za-z0-9_]+", "__", key) + ".md"


def write_drafts(items, friction, folder):
    """(written, skipped) file names. Positive items get no draft. An existing file is never replaced."""
    folder = pathlib.Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    groups = {}
    for item in items:
        if item["type"] == "positive":
            continue
        groups.setdefault(signature(item), []).append(item)
    written, skipped = [], []
    for key in sorted(groups):
        name = draft_name(key)
        try:
            with open(folder / name, "x", encoding="ascii", newline="\n") as handle:
                handle.write(render_draft(groups[key], friction))
            written.append(name)
        except FileExistsError:
            skipped.append(name)
    return written, skipped


def print_errors(errors):
    for name, line, rule in errors:
        print("%s:%d: %s" % (name, line, rule))


def main(argv=None):
    parser = argparse.ArgumentParser(description="Structured TurboMCP session report items.")
    commands = parser.add_subparsers(dest="command", required=True)
    validate = commands.add_parser("validate", help="check items against the closed schema")
    validate.add_argument("items", nargs="+")
    allocate = commands.add_parser("next-id", help="print the next free ID for a prefix")
    allocate.add_argument("prefix")
    allocate.add_argument("items", nargs="*")
    allocate.add_argument("--reserved", action="append", default=[], help="an ID that is reserved elsewhere")
    sign = commands.add_parser("signature", help="print the signature tool|refusal_code of each item")
    sign.add_argument("items", nargs="+")
    drafts = commands.add_parser("drafts", help="write one issue draft per signature")
    drafts.add_argument("items", nargs="+")
    drafts.add_argument("--out", required=True, help="folder for the drafts")
    drafts.add_argument("--friction", help="JSON output of friction-report.py --json")
    args = parser.parse_args(argv)

    items, errors = load_items(getattr(args, "items", []))
    if errors:
        print_errors(errors)
        print("FAIL: %d problem(s). Rejected text is not displayed." % len(errors))
        return 1
    if args.command == "validate":
        print("PASS: %d item(s) match the schema. This is a lint check, not a confidentiality review." % len(items))
        return 0
    if args.command == "next-id":
        for value in args.reserved:
            if not ID_PATTERN.match(value):
                print("FAIL: --reserved needs PREFIX-NN")
                return 1
        try:
            print(next_id(args.prefix, items, args.reserved))
        except ValueError as error:
            print("FAIL: %s" % error)
            return 1
        return 0
    if args.command == "signature":
        for item in items:
            print("%s %s" % (item["id"], signature(item)))
        return 0
    friction = None
    if args.friction:
        try:
            friction = json.loads(pathlib.Path(args.friction).read_text(encoding="utf-8"))
        except (OSError, ValueError):
            print("FAIL: the friction file is unreadable or not JSON")
            return 1
    written, skipped = write_drafts(items, friction, args.out)
    for name in written:
        print("written: " + name)
    for name in skipped:
        print("kept existing: " + name)
    print("%d draft(s) written, %d kept. Nothing was sent to GitHub." % (len(written), len(skipped)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
