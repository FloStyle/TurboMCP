"""Measure whether a native DataTableToolset row write over MCP leaves an undo entry.

The 5.9.0 source says no: `DataTableToolset.cpp` opens no transaction and calls no `Modify()`, and
the MCP server opens no transaction around a tool call (`docs/audit/ue59-release-overlap-2026-12-19.md`,
section 5). TurboMCP blocks the native AddRows, SetRows and RenameRows, so this suite uses RemoveRows.

Steps, on the engine table that test-datatable-rows also uses:
  1. EditTurboMCPDataTableRows adds a scratch row. It opens one TurboMCP transaction.
  2. UndoHistoryToolset.GetRecentTransactions gives the newest transaction.
  3. DataTableToolset.RemoveRows removes the scratch row, so the table is as before.
  4. GetRecentTransactions again. The same newest transaction means no undo entry.
The reader confirms each row change. The suite fails when the native write leaves an entry, because
the overlap record then states a wrong fact.
"""
import json
import sys

from tmcp import EDIT_TOOLSET, READ_TOOLSET, Session

TABLE = "/DatasmithContent/Datasmith/AreaLightsTable"
TABLE_OBJECT = TABLE + ".AreaLightsTable"
SCRATCH = "TURBOMCP_NativeUndoProbeRow"
DATA_TABLE_TOOLSET = "EditorToolset.DataTableToolset"
UNDO_TOOLSET = "EditorToolset.UndoHistoryToolset"

failures = []


def check(name, ok, detail=""):
    print("  %-4s %s%s" % ("ok" if ok else "FAIL", name, ("  " + detail) if detail else ""), flush=True)
    if not ok:
        failures.append(name)


def decoded(answer):
    """The return value of a native tool: JSON text, which 5.9.0 can wrap in returnValue."""
    try:
        value = json.loads(answer)
    except (TypeError, ValueError):
        return None
    if isinstance(value, dict) and "returnValue" in value:
        value = value["returnValue"]
    return value


def rows(session):
    """The row names that ReadTurboMCPDataTable lists."""
    text = session.call(READ_TOOLSET, "ReadTurboMCPDataTable",
                        {"asset": TABLE, "include": "schema", "columns": "none", "textMode": "lossless",
                         "offset": 0, "limit": 60, "rowFilter": "", "revision": ""})
    names, started = set(), False
    for line in (text or "").splitlines():
        stripped = line.strip()
        if stripped.startswith("rows:"):
            started = True
            continue
        if started and stripped.startswith(("page:", ";")):
            break
        if started and stripped and stripped != "(the table has no rows)":
            names.add(stripped)
    return text, names


def first_field(text):
    """The first field name of the row struct, from the reader's `fields:` section."""
    lines = (text or "").splitlines()
    for index, line in enumerate(lines):
        if line.strip().startswith("fields:"):
            for candidate in lines[index + 1:]:
                stripped = candidate.strip()
                if " : " in stripped:
                    return stripped.split(" : ", 1)[0].strip()
            return None
    return None


def newest_transaction(session):
    """(label, id) of the newest transaction in the editor undo buffer, or (None, None)."""
    answer = session.call(UNDO_TOOLSET, "GetRecentTransactions", {"count": 1, "offset": 0}, mutates=False)
    value = decoded(answer)
    if not isinstance(value, list):
        raise SystemExit("RESULT: FAIL (GetRecentTransactions did not return a list: %s)" % str(answer)[:300])
    if not value:
        return None, None
    entry = value[0]
    return entry.get("label"), entry.get("transactionId")


def main():
    session = Session()
    session.connect()

    text, before = rows(session)
    field = first_field(text)
    if SCRATCH in before:
        session.call(EDIT_TOOLSET, "EditTurboMCPDataTableRows", {"asset": TABLE, "rows": ["- %s" % SCRATCH]})
        text, before = rows(session)
    check("the table is readable and has no scratch row", field is not None and SCRATCH not in before,
          "field=%s" % field)
    if field is None:
        print("RESULT: FAIL (%d) -> %s" % (len(failures), ", ".join(failures)))
        return 1

    added = session.call(EDIT_TOOLSET, "EditTurboMCPDataTableRows",
                         {"asset": TABLE, "rows": ["%s = %s=None" % (SCRATCH, field)]})
    _, with_row = rows(session)
    check("the TurboMCP write added the scratch row", SCRATCH in with_row, (added or "")[:200].replace("\n", " | "))
    label_before, id_before = newest_transaction(session)
    print("    newest transaction after the TurboMCP write: %s %s" % (label_before, id_before))
    check("the TurboMCP write left an undo entry", id_before is not None)

    removed = session.call(DATA_TABLE_TOOLSET, "RemoveRows",
                           {"dataTable": {"refPath": TABLE_OBJECT}, "rowNames": [SCRATCH]})
    print("    RemoveRows answer: %s" % str(removed)[:200])
    _, after = rows(session)
    check("the native RemoveRows removed the scratch row", SCRATCH not in after)
    check("the table has its first row set again", after == before)

    label_after, id_after = newest_transaction(session)
    print("    newest transaction after the native write: %s %s" % (label_after, id_after))
    check("the native RemoveRows left no undo entry", id_after == id_before,
          "before %s, after %s (%s)" % (id_before, id_after, label_after))

    if SCRATCH in after:
        session.call(EDIT_TOOLSET, "EditTurboMCPDataTableRows", {"asset": TABLE, "rows": ["- %s" % SCRATCH]})

    print()
    if failures:
        print("RESULT: FAIL (%d) -> %s" % (len(failures), ", ".join(failures)))
        return 1
    print("RESULT: PASS (a native DataTableToolset row write over MCP leaves no undo entry on this engine)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
