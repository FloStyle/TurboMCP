# Session report item format

One item is one JSON object on one line of a `.items.jsonl` file. The schema is closed: a key that
is not in the tables below makes the item invalid. Every text value is one line of printable ASCII
and follows the confidentiality boundary of the skill. `Tools/feedback-items.py validate` checks
these rules and the lint rules of `scripts/check_report.py`.

## Required keys

| Key | Value |
| --- | --- |
| `schema` | The integer 1 |
| `id` | Registered prefix and at least two digits, for example `AD-05` |
| `report` | The report ID, `YYYY-MM-DD_S<n>` |
| `title` | Generic title, at most 120 characters |
| `type` | `defect`, `limitation`, `usability`, `proposal` or `positive` |
| `severity` | `high`, `medium`, `low` or `positive`; a `positive` item has severity `positive` |
| `tool` | A public TurboMCP tool name, `engine` for a stock tool, or `none` |
| `refusal_code` | A code of the closed set below, or `none` |
| `reproduction` | `observed_once`, `repeated` or `not_reproduced` |
| `observed` | What the session showed |
| `expected` | The expected behavior and its basis |
| `impact` | Lost work, blocked workflow, manual steps, or `Unknown.` |
| `state_after` | Memory, compile, save and recovery state, or `Unknown.` |
| `workaround` | Generic action, or `None observed.` |
| `workaround_result` | `worked`, `failed`, `not_tried` or `none` |

## Optional keys

| Key | Value |
| --- | --- |
| `steps` | 1 to 10 prose steps, without code or project identifiers |
| `proposed` | Design suggestion only |
| `recurrence` | Earlier item IDs, for example `["AD-02"]` |
| `occurrences` | Observed count, an integer of 1 or more. Leave it out when unknown |

## Refusal codes

`policy`, `play_session`, `foreign_transaction`, `unsafe_scope`, `unknown_tool`, `unknown_field`,
`invalid_argument`, `not_found`, `ambiguous_id`, `stale_state`, `read_only_file`,
`checkout_required`, `budget`, `unsupported_kind`, `verify_failed`, `engine_error`, `other`.

A TurboMCP 2.0.0 answer can carry the code in the `refusal` key of its final `tmcp-result-v1`
line. When the answer shows no code, use `other` for a refusal and `none` for a success.

## Example

```json
{"schema": 1, "id": "AD-05", "report": "2026-12-19_S1", "title": "Delete refuses a read-only file", "type": "defect", "severity": "medium", "tool": "EditTurboMCPAssetDelete", "refusal_code": "checkout_required", "reproduction": "repeated", "observed": "The delete refused a read-only file until the agent checked it out.", "expected": "The refusal names the checkout as the missing step.", "impact": "One manual checkout per file.", "state_after": "No dirty package left.", "workaround": "Check the file out first", "workaround_result": "worked"}
```

The signature of an item is `tool|refusal_code`. Items with the same signature share one issue draft.
