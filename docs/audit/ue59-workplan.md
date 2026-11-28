# Unreal 5.9 work plan

[5.9.0-preview-2 audit](ue59-preview2-comparison-2026-11-28.md) | [Unreal 5.9 planning](../engine-compatibility.md)

The maintainer approved this plan on 2026-11-29. Each item uses the IDs of the audit (C1 to C10, B1 to B6). Do the phases in order. Each phase unblocks the next phase.

## Phase 1: changes that work on 5.8.4 and 5.9

Do these changes on the 5.8.4 baseline. They do not need a 5.9 engine. For each change, run `python Tools/validate.py` and compile the plugin on 5.8.4.

| Order | Change | Reason |
| --- | --- | --- |
| 1 | B1: add `AIAccessMode` to all 196 tools. `Read*`, `Look*` and `Preview*` tools are `Read`. `Edit*` tools are `Write`. Decide `Execute` for the play, console and asset removal tools. Add a test that every tool has a mode. | Users see this change. Without it, 5.9 clients ask for approval on every read. |
| 2 | C8: write the MCP configuration under both section names, in the test project and in `Tools/package_consumer.py`. | Without it, 5.9 ignores the port and auto-start values and shows no error. |
| 3 | C1: the call recorder matches toolsets by name, not by `GetToolsetClass`. | The 5.9 compile fails without it. This is the core of R14. |
| 4 | C3 and C9: remove the `GetToolsetVersion` overrides and the `SemanticSearchToolset` entry. | Small removals. |

Item 1 gets its own pull request. Items 2 to 4 can share one pull request.

## Phase 2: version adapters

Write the code and test it on 5.8.4. These items go in one pull request. A reviewer approves each adapter (R14 rule).

| Order | Change |
| --- | --- |
| 5 | C5: for engine 5.9 or later, `TurboMCP.Build.cs` adds `ToolsetRegistryEditor`, `ToolsetCore` and `AsyncFunctionResult`. |
| 6 | C4: one header selects `ToolCallAsyncResultString` or `UAsyncFunctionResultString` and declares a type alias. |
| 7 | C2: the recorder declares both signatures of `ExecuteToolInternal` and `GetJsonSchemaInternal` behind a version macro. |

## Phase 3: 5.9 compile and tests

| Order | Step |
| --- | --- |
| 8 | Make a separate source checkout of tag `5.9.0-preview-2` under `C:/Dev`. Build the engine. Plan for 100 to 150 GB of disk. The full engine build takes several hours. The maintainer starts it at night. |
| 9 | Compile the plugin. Fix the breaks that the audit did not find, for example in macros, templates and other modules. |
| 10 | Do the tests on both engines: recorder lifecycle, discovery, image results (B2), JSON `null` (B3), child actor refusal (B4), undo and dirty state. |

## Phase 4: product and release

| Order | Step |
| --- | --- |
| 11 | For each overlap row of the audit, choose adopt, adapter, retain or defer. Start with BlueprintToolsets, EditorToolset and the new widget toolsets. |
| 12 | Update the tool help, the trap data, the documentation and the site. |
| 13 | Make the package for an installed 5.9 engine. This step joins the precompiled plugin goal. |
| 14 | Set `engine.lock.json` to 5.9 and `supported: true` only after the full matrix passes. |

## Notes

- `5.9.0-preview-2` is a preview. If Epic releases 5.9.0 during this work, do a short new comparison. Most changes stay valid.
- Keep 5.8.4 as the pin until step 14.
