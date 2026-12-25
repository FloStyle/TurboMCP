# Unreal 5.9 planning

[Documentation](README.md)

Current baseline from 2.0.0: Unreal 5.9.0, tag `5.9.0-release`, commit 3eff67728f3af055923319b71972e86b39cc77bd (engine.lock.json).

## Status for 2.0.0 (2026-12-19)

The owner decided on 2026-12-19 that TurboMCP 2.0.0 is a major version whose only supported engine is Unreal 5.9.0.

| Engine | State from 2.0.0 |
| --- | --- |
| Unreal 5.9.0 source build, commit 3eff67728f3a | Pinned in `engine.lock.json`. The build and test evidence is in [the 2.0.0 record](release-2.0.0.md). |
| Unreal 5.8.4 | Not supported. The 5.8 branches of the version adapters are removed. `TurboMCP.Build.cs` stops the build on an engine older than 5.9 and names the engine version. |
| Installed (Launcher) 5.9.0 | Not verified. |

TurboMCP 1.0.0 stays the released version for Unreal 5.8.4. See [the 1.0.0 record](release-1.0.0.md).

The plugin calls the 5.9 API directly. `Public/TurboMCPEngineCompat.h` and the macro `TURBOMCP_UE59_OR_LATER` are removed. `Public/TurboMCPWidgetOps.h` keeps `RenameWidget` and `ToggleWidgetAsVariable`: these two functions need the instance of `UWidgetBlueprintEditorSubsystem`, which can be null, for example in a commandlet. The two functions make that check in one place. `Tools/test-engine-compat.py` checks that no version branch returns.

`engine.lock.json` names no compatibility target. `python Tools/execute-tests.py --engine-target compatibility` therefore refuses, and names the missing entry. A later change can add a `compatibility_target` entry for the next engine under test.

## Correction of 2026-12-19: widget toolsets in 5.9.0

The 5.9 audits said that after the removal of `UMGToolSet`, TurboMCP is the only widget tree editor on 5.9. That was true for 5.9.0-preview-2 and is not true for 5.9.0.

- The `UMGEditor` module registers `UMGEditor.WidgetBlueprintEditorSubsystem` (47 tools: tree editing, named slots, event bindings, widget animations, UI components, palette, compile, preview image) and `UMGEditor.UMGDebuggerSubsystem` (6 widget lifetime log tools).
- No native widget tool writes slot properties. TurboMCP `EditTurboMCPWidgetAdd` and `EditTurboMCPWidgetProperty` do.
- `UE59-DISABLED.md` of the engine names CommonUIToolset, CaptureManagerToolset, MetaHumanToolsetCore, MetaHumanAnimatorToolset, AllMetaHumanToolsets, MetaHumanGenerator, FabToolset, MassGameplayToolset and CrashDiagnosticsToolset as not in 5.9, and SemanticSearchToolset and UMGToolSet as not in the release. For CommonUIToolset the source of the same tag disagrees: `AllToolsets.uplugin` enables it, and its `CommonUIDebugging` dependency exists. Whether a 5.9.0 editor registers it is not verified.

These facts come from the 5.9.0 source, not from a running editor. The source facts and the overlap table for each TurboMCP widget tool are in [the safety and overlap review](audit/ue59-safety-and-overlap-review.md#correction-of-2026-12-19-widget-tools-in-unreal-590). The table is a proposal for the owner.

## History

The text below is the 5.9 preparation record before 2.0.0. It keeps the state of each date.

Proposed target (2026-11-28): tag 5.9.0-preview-2 at 2f66b3f91297f7ad9261f18a70c836fa5472d645. See the [5.9.0-preview-2 source comparison](audit/ue59-preview2-comparison-2026-11-28.md). The lock file stays at 5.8.4 for now.

Native toolset overlap on tag 5.9.0-release (2026-12-19): see the [5.9.0-release overlap audit](audit/ue59-release-overlap-2026-12-19.md).

The first source comparison below used 5.8.3 at 396c9f059903aed5fec78ecd3d437a40c6415368. The 5.9.0-preview-2 audit replaces it for the current baseline.

The first forward inspection used ue5-main at 5789fc07f00643fb37f85ede9894cd08f1cebcef (Build.version says 5.9.0). That commit is a development snapshot. It is not a supported release and not a full migration audit of the engine.

## Status on 2026-12-02

The target is tag `5.9.0-preview-2`. The source checkout is in `C:/Dev/UnrealEngine-5.9`. The work plan is [ue59-workplan.md](audit/ue59-workplan.md).

The branch `codex/ue59-preparation` joins all the 5.9 branches for one build and one test session. The [candidate branch record](audit/ue59-candidate.md) gives its contents and build results.

| Item | State |
| --- | --- |
| B1 tool access modes | Done in its own pull request. |
| C1, C8, C9 recorder identity, MCP settings, SemanticSearchToolset | Done in its own pull request. |
| C2, C4, C5 version adapters | Done on branch `feat/ue59-adapters`. Compiles on 5.8.4. |
| Manifest entry of the recorder wrapper | Done on the same branch. This item is not in the audit. |
| B2, B3 image blocks and JSON null in the clients | Done on the same branch. `Tools/test-mcp-media-blocks.py` tests them. |
| B5 safety systems, native filter names | Filters fixed on the same branch. The maintainer made the S1, S3 and S4 decisions on 2026-12-01. The S1 capture guard is done on the same branch and is not tested on 5.9. See [the safety and overlap review](audit/ue59-safety-and-overlap-review.md). |
| S7 Live Coding replacement of the recorder wrapper | Fix done on the same branch, not tested on 5.9. See the same review. |
| Step 11 overlap decisions | The maintainer moved these decisions to later in the 5.9 work. |
| 5.9 compile | Done on 2026-12-02. The candidate branch `codex/ue59-preparation` compiles and links on 5.9.0-preview-2. 5.9 marks `FWidgetBlueprintOperationUtils` as deprecated, which gives 106 warnings in 18 files. |
| 5.9 runtime tests | Not done. |

At that date the adapters were in `Public/TurboMCPEngineCompat.h`. The macro `TURBOMCP_UE59_OR_LATER` selected the 5.9 code.

5.9 finds a toolset by name in `IsBakedParamNullable` and asserts that the toolset has a manifest entry. The call recorder replaces each TurboMCP toolset with a wrapper, so the wrapper gives the manifest entry of the inner toolset. Without this, the editor stops on the first tool call that converts an object reference. On 5.9 the wrapper also gives the `IsValid` and `AnswersUnattributedCalls` results of the inner toolset.

A source check against the 5.9 tree found these results. The check does not replace a compile.

- All 495 headers that the plugin includes exist in 5.9. The only exception is `ToolCallAsyncResultString.h`, which only the 5.8 branch of the adapter header includes.
- All the engine modules and plugins that the plugin uses exist in 5.9.
- All 196 tools are static. The 5.9 tool validation refuses a tool that is not static, unless its class opts into instance dispatch.
- The toolset name rule (`FFunctionLibraryToolset::GetToolsetClassName`) is the same in both versions.
- The Slate inspector functions that the plugin calls keep their signatures.

## Tests on the 5.9 engine

Before 2.0.0, `engine.lock.json` kept 5.8.4 as the supported pin. Its `compatibility_target` entry named the 5.9 engine under test: first tag `5.9.0-preview-2` at commit 2f66b3f91297f7ad9261f18a70c836fa5472d645, then tag `5.9.0-release`, with `supported: false`. From 2.0.0 the lock pins 5.9.0 and names no compatibility target, so the steps below apply only after a new target is added.

To build and test on that engine, use a separate checkout whose `workspace.local.json` names the 5.9 engine. Then run the normal runner with one more option:

```
python Tools/execute-tests.py --profile engine --engine-target compatibility --suites <suites> --execute
```

The option works only with the build, engine and fixture profiles. `Tools/doctor.py` then checks the engine commit against the compatibility target instead of the pin. The run report records `engine_target: compatibility` and states that the run does not certify support. Packages and consumer checks always use the pin. `Tools/test-engine-target.py` tests these rules.

## Source differences from the first comparison

1. Call recorder compile break. 5.9 removes `FToolset::GetToolsetClass()`. TurboMCPCallRecorder.cpp overrides it and uses it to match toolsets. The fix is a small version adapter with recorder registration and unregistration tests. Do not use a private manifest API before you know its contract.
2. Plugin dependency discovery. The SemanticSearchToolset descriptor is not at its old Experimental/Toolsets location, but TestProject enables it. Find the replacement, or remove the test-only dependency, before you build 5.9. The removal at the old path does not prove that the full feature is removed.
3. MCP media envelope. The editor adapter changes schema-marked `FToolsetImage` values into native image content blocks. It puts references in the structured content. Test the screenshot and capture results, and keep the non-text blocks in clients. Do not expect that every response is one text block.
4. Null values. `ReferenceConverter` writes JSON `null` for a null UObject reference, not the old `None` string. Add null fixtures where wrappers or schema consumers expect a string value.
5. Child actors. `SetObjectProperties` adds a guard against edits to a single child actor instance. Expect a clear refusal. If the edit is necessary, edit the supported template. Do not go around safety checks.
6. Tool registry and overlap. Manifests, async result types and new engine toolsets make the surface larger. Compare the TurboMCP discovery, help and trap data with the real 5.9 schemas. Compare the native enum, struct, source control and widget animation tools before you add duplicate roadmap features.

The compared folders contain 63 changed files in ToolsetRegistry, 41 in ModelContextProtocol and 128 in Experimental/Toolsets. These counts include additions, removals and changes with no effect. They do not count breaking API changes. For example, the change to the SlateInspectorToolset public header was only documentation.

Keep 5.8.4 as the pin for current fixes. Use a separate engine checkout and a separate branch for 5.9. Do not share build outputs between the two engines. Before you declare support, run these checks:

- compiler
- discovery and schema
- result envelope
- rollback, undo and dirty state
- fixture acceptance

You must have access to the Epic repository to open these sources:

- [pinned engine tree](https://github.com/EpicGames/UnrealEngine/tree/5789fc07f00643fb37f85ede9894cd08f1cebcef)
- [registry API removal](https://github.com/EpicGames/UnrealEngine/commit/1abce413e7)
- [MCP media adapter](https://github.com/EpicGames/UnrealEngine/commit/258762f0f19db17c85b9ab282ff824d4365bd0ab)
- [child actor guard](https://github.com/EpicGames/UnrealEngine/commit/8e6196da2c790c6842b38ce5f183b08fd6a43ad1)

## Preparation queue of 2026-11-14

This queue uses the completed source audit of R13 and the open adapter task R14. These items are not new fixes from field reports. R14 stays `needs_reconciliation` until a reviewer approves the exact API replacements and file scopes. The target above is the recorded snapshot, not the current head of the Epic branch.

| Order | Preparation | Completion evidence |
| --- | --- | --- |
| 1 | Compare the pinned 5.8.4 source with the selected fixed 5.9 commit. Make sure that the Epic branch is correct. Record a target change before you change the lock. | Exact engine commits, public API signatures, dependency locations, and adopt, adapter or retain decisions. No assumed runtime parity. |
| 2 | Specify the replacement for the recorder identity. Solve the SemanticSearchToolset dependency. | Supported replacement contract, exact files and version limits, negative lifecycle tests and one reviewed assignment for each adapter. |
| 3 | Test client image blocks, structured references and UObject null values. | Small synthetic result fixtures, with mixed text and image responses and real JSON `null`. Keep the 5.8.4 behavior. |
| 4 | Compare the native tool schemas and the safety behavior. | Discovery and help differences, child actor refusals and native overlap decisions. Keep stock Unreal and the current guards. Check the related engine proposals again, and do not expect that Epic fixed them. |
| 5 | Compile the plugin and run the related fixtures on the separate checkout. | Separate engine and binary identity. Results for recorder lifecycle, discovery, media, null values, undo and dirty state. Do one build or editor run at a time. Do not rebuild the full engine unless it is necessary. |
| 6 | Review packaging and support with R12 and R16. | Separate evidence for a source build and an installed engine. Keep `supported=false` until the required matrix passes. Record each blocked case. |

The 2026-11-14 update did not include a 5.9 build, a runtime test, a new fetch of the Epic branch or a support certification. Current bug fixes continue on 5.8.4. DSH stays paused. A change to the recorded engine commit does not change old release evidence.
