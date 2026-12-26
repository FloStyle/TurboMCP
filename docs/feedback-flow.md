# Feedback flow: report to pull request

[Documentation](README.md) | [Design](design/v2-telemetry-and-friction.md)

This flow turns one field session into issue drafts with statistics. Every step is local. No step
sends data to GitHub or to another service; a human publishes an issue after review.

```text
report -> items -> statistics -> issue drafts -> pull request
```

## Steps

1. **Report.** The `turbomcp-session-report` skill writes the sanitized Markdown report of one
   session. The report stays in the local feedback folder and is marked Pending human review.
2. **Items.** The same skill first writes `<report>.items.jsonl`: one JSON object per item, in the
   closed schema of [the item format](../skills/turbomcp-session-report/references/items-format.md).
   Validate the file:

   ```powershell
   python Tools/feedback-items.py validate <report>.items.jsonl
   python Tools/feedback-items.py next-id AD <all items files>
   ```

3. **Statistics.** Keep the call log on in the TurboMCP panel during the session (it is on by default). Then read it:

   ```powershell
   python Tools/friction-report.py --project <project directory> --json > friction.json
   ```

   The JSON holds counts per tool: calls, refusals by code, fallbacks to engine tools, retries and
   oversize responses. It holds no argument, result, path or project tool name.
4. **Issue drafts.** Merge the items and the statistics:

   ```powershell
   python Tools/feedback-items.py drafts --out <drafts folder> --friction friction.json <items files>
   ```

   The script writes one Markdown draft per signature `tool|refusal_code`, in the form of the
   existing field-report issues. It never replaces an existing draft. Each draft starts with HTML
   comments for the title, the labels and the signature.
5. **Pull request.** A maintainer reviews each draft, opens the issue by hand, and links the fix
   pull request to it. The integration owner decides scope and priority.

## Rules

* A human reviews every file before it leaves the machine. A lint pass is not a confidentiality
  review.
* Items keep their IDs. A correction is a new item with `recurrence` that names the earlier ID.
* The drafts and `friction.json` stay out of the repository unless the owner asks to commit a
  sanitized copy.
* Studios that enable telemetry get the same counts on their Horde server. See
  [telemetry](user/telemetry.md).
