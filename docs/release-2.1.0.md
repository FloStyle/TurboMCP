# 2.1.0 release plan

Status: in development on branch `dev/v2.1.0`. The release is not approved, and `release/status.json` says `not_ready`.

[Releases](https://github.com/FloStyle/TurboMCP/releases) | [Milestone 2.1.0](https://github.com/FloStyle/TurboMCP/milestone/3) | [2.0.0 record](release-2.0.0.md) | [Engine compatibility](engine-compatibility.md)

The only supported engine stays the Unreal Engine 5.9.0 source build of `engine.lock.json` (commit `3eff67728f3af055923319b71972e86b39cc77bd`). 2.1.0 is a minor version: it adds two tools (204 in total) and fixes the open field reports of 2.0.0.

## Decisions

- The unlink directive of GraphPatch is `tmcp-unlink-v1`. Another `tmcp-` directive is refused.
- A DataTable set after a remove of the same row is accepted (ARC08, F02). The row then starts from the struct defaults.
- The rename of an event dispatcher stays out of scope. The refusal names the safe alternative.
- The diagnostic console restores its changes at the end of play.
- Captures keep the newest 200 files. `MaxCaptureFiles` changes the number.
- Tidy builds no general routing model for data wires. It proposes a local variable for a long data handoff.

## Scope

The issues stay open on GitHub until the release. This table does not close them.

| Issue | Change | Main commits |
| --- | --- | --- |
| Refusals | Free refusal texts map to the refusal codes. The help and the tool reference name the required parameters. | `7827199a`, `1f3a8b27`, `66c359fa` |
| Optional parameters | Each parameter that the help calls optional has a default, because Unreal 5.9 requires a parameter without one. | `eab96b9c`, `f73cd3e1`, `5fa48501` |
| [#4](https://github.com/FloStyle/TurboMCP/issues/4), [#5](https://github.com/FloStyle/TurboMCP/issues/5) | The 5.9.0 results of the PIE stop and of the native asset lookup are recorded and tested. | `e5ba0218`, `caf1b06d`, `7167d985` |
| [#6](https://github.com/FloStyle/TurboMCP/issues/6), [#7](https://github.com/FloStyle/TurboMCP/issues/7) | Blocks tidy routes the cascade handoff wires, keeps fan-out wires clear of sibling boxes, reserves comment box space and proposes a local variable. The fix-backward preview lists the wires that the edit leaves. | `fb4af2ed`, `f44f9cfc`, `559e7652`, `81ead735`, `dcfbe060`, `64e193ed` |
| [#8](https://github.com/FloStyle/TurboMCP/issues/8) | A console answer names each other live world that a process-wide change reaches. A two-client probe covers gamepad input. | `80af4e10`, `5cdc3a54`, `052cc5cf` |
| [#9](https://github.com/FloStyle/TurboMCP/issues/9) | New tools: `PreviewTurboMCPWidgetClassReplace` and `EditTurboMCPWidgetClassReplace`. | `515cb041`, `ed0af166` |
| [#12](https://github.com/FloStyle/TurboMCP/issues/12) | Design record only, see [the saved index review](audit/nov13-03-saved-index-ue59.md). | `e5ba0218` |
| [#33](https://github.com/FloStyle/TurboMCP/issues/33) | GraphPatch makes and breaks links between existing nodes. DataTable row operations run in the given order. | `98048400`, `812ef0e7`, `be52f5e1`, `4c553a33` |
| [#64](https://github.com/FloStyle/TurboMCP/issues/64) | One node ID rule and one member name rule for every graph tool, the tidy tools and the captures. | `567ad262`, `c1484d05`, `b2ebc810`, `a80e353d` |
| [#65](https://github.com/FloStyle/TurboMCP/issues/65) | Diagnostic console restore, capture file retention, and a graph capture that does not dispatch user input. | `bc54baf1`, `0cec1bd0`, `96bcabfb`, `2231804d`, `9922dc94` |
| [#69](https://github.com/FloStyle/TurboMCP/issues/69) | The variable remove and rename scans no longer refuse a widely used Blueprint that has no reader. | `89a20491`, `040cdb69` |

## Behavior changes for users

- A graph tool accepts the long node ID, the short node ID and a bare key of six or more hexadecimal digits. An ambiguous ID is refused, and the refusal lists the full IDs. Node resolve and trace refuse a bare key, because they take no graph.
- The variable rename, remove and flags tools ignore letter case. Two declarations that differ only in letter case cause a refusal.
- `EditTurboMCPVariableRemove` and `EditTurboMCPVariableRename` scan the direct referencers, up to 4096 packages. Above the limit, the refusal names the editor step.
- A client can omit each parameter that the help marks `[optional]`.
- More refusals carry an exact code in the call log, instead of `other`.
- Diagnostic console changes do not stay after play. The command `restore` restores them earlier. A value that something else changed is reported, not restored.
- Capture and preview images have the name form `<name>_<GUID>.png` in `Saved/TurboMCP/Captures`. TurboMCP deletes its oldest images above the limit. Graph tidy images moved there from `Saved/TurboMCP/Previews`.
- GraphPatch reads `Pin (-> Node:Pin)` as a link to make. An unknown directive is refused.
- `EditTurboMCPDataTableRows` applies a set and a remove of one row in the given order. The edit refuses a table that changed after planning.
- A failed batch edit inside a host undo capture reports `rollback=host_undo_required` and does not block later edits.
- `EditTurboMCPWidgetClassReplace` needs the confirmation of its preview. It refuses each authored value, reference or child that has no match on the new class.

## Evidence

The plugin tree of the evidence is written in each row. The rows E4, E8 and E11 of [the 2.0.0 record](release-2.0.0.md#evidence) keep their meaning.

| # | Item | Evidence |
| --- | --- | --- |
| E1 | Offline gate: `python Tools/validate.py`. | Pending. |
| E2 | Build on the pin: zero errors, zero warnings. | Pending. |
| E3 | Compiler gate: `python Tools/compile-matrix.py --full` on a clean tree. | Pending. |
| E5 | Engine suites: all 149 catalogued engine suites. | Pending. |
| E6 | The eight V1 gate suites in one request. | Pending. |
| E7 | 5.9 runtime checks: test-host-capture (S1) and test-mcp-media-runtime (B2, B3). | Pending. |
| E9 | Package: `Tools/package-plugin.ps1` on the final commit. | Pending: part of the release. |
| E10 | Clean consumers on that exact archive. | Pending: part of the release. |
| E11 | Owner approval in `release/status.json`. | Pending: part of the release. |
| E12 | Release gate: `python Tools/release-check.py`. | Pending: part of the release. |

## Open items

- #6, #7: the owner has not accepted the layout of the full cascade by eye.
- #8: each console effect is process-wide. No tool limits a console change to one client.
- #9: the migration of entries and selection from a ListView to a DynamicEntryBox is not part of the class replacement.
- #12: a reader of the saved Find-in-Blueprints index needs the owner decisions of its design record.
- test-widget-persistence stays blocked by design until R04-FOLLOWUP-PERSISTENCE.
- The S7 Live Coding probe has evidence on the 2.0.0 plugin tree only.
- The Win64 archive for the Launcher 5.9.0 install is still deferred.
- `Tests/acceptance.json` still records the 2.0.0 release scope.
