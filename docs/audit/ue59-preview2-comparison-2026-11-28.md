# Unreal 5.9.0-preview-2 compatibility audit

[Unreal 5.9 planning](../engine-compatibility.md)

This record completes step 1 of the [5.9 preparation queue](../engine-compatibility.md#preparation-queue--2026-11-14). It also gives the source facts for steps 2, 3 and 4. It is a source audit only. We did not build the plugin on 5.9, start the 5.9 editor, or do tests on 5.9. Support stays `supported: false`.

## Correction of 2026-12-19

This audit is correct for 5.9.0-preview-2 only. In the 5.9.0 release (tag `5.9.0-release`, commit `3eff67728f3af055923319b71972e86b39cc77bd`), the `UMGEditor` module registers the widget tools of the old `UMGToolSet` as two toolsets: `UMGEditor.WidgetBlueprintEditorSubsystem` (47 tools, tree editing and widget animations included) and `UMGEditor.UMGDebuggerSubsystem` (6 tools). The statements below that TurboMCP has the only widget tree editing tools on 5.9 are therefore not true for 5.9.0. The preview-2 `WidgetAnimationToolset` is not in 5.9.0. The source facts, the toolsets of 5.9.0 and the overlap table are in [the safety and overlap review](ue59-safety-and-overlap-review.md#correction-of-2026-12-19-widget-tools-in-unreal-590). From 2.0.0, 5.9.0 is the pinned engine.

## Compared revisions

| Role | Ref | Commit |
| --- | --- | --- |
| Baseline (engine.lock.json) | `5.8.4-release` | `f45729c0b6f097038e72b52d366a62baeca3275b` |
| Proposed target | tag `5.9.0-preview-2` | `2f66b3f91297f7ad9261f18a70c836fa5472d645` |
| Old target (engine.lock.json) | ue5-main snapshot | `5789fc07f00643fb37f85ede9894cd08f1cebcef` |

The tag object is `3d1e8f9edfce2c8a8c397e448aa82c0e0858146a`. Build.version at the tag says 5.9.0. The maintainer selected this tag on 2026-11-28 because a tag does not move and is closer to the 5.9 release than the old snapshot. The lock file is not changed in this record.

## Method

1. We fetched the commit into the existing engine clone with `git fetch --depth 1 --filter=blob:none origin tag 5.9.0-preview-2`.
2. We collected all `#include` lines in `Plugins/TurboMCP/Source`. 389 headers are not plugin headers. We found the engine path of each header in both trees. Then we compared the blob hashes.
3. We made a diff of the 131 changed headers. We searched the plugin source for each removed or changed declaration. Then we read each match by hand.
4. We listed the AI-callable functions of the native toolsets from their headers.

Result of step 2: 257 headers are identical, 131 changed, 1 removed. Many of the 131 changes do not affect the plugin, for example new functions or comment edits. The heuristic in step 3 can miss changes in macros, templates and inline bodies. The first 5.9 compile is the final test.

## Required code changes

Each item below breaks the 5.9 compile or changes behavior. "Both" means one change works on 5.8.4 and 5.9. "Adapter" means the code needs a version switch, because 5.8.4 does not have the new API.

| # | Change in 5.9 | Plugin use | Fix | Kind |
| --- | --- | --- | --- | --- |
| C1 | `FToolset::GetToolsetClass()` removed. The replacement `GetManifestEntry()` returns a struct from a private header. | `TurboMCPCallRecorder.cpp` overrides and calls it (4 lines). | Match toolsets by `GetToolsetName()` against `TurboMCPToolsets::GetToolsetName(Class)`. Both engines build the name with the same `GetToolsetClassName` body. Remove the override. | Both |
| C2 | `FToolset::ExecuteToolInternal` takes a new `FToolCallContext` argument. `GetJsonSchemaInternal` returns `FToolsetJsonSchema` instead of `FString`. | The recorder overrides both. | Two override signatures behind a version macro. Pass the context through to the inner toolset. | Adapter |
| C3 | `UToolsetDefinition::GetToolsetVersion()` removed. `FToolset::GetToolsetVersion()` stays. | 2 uses, both on `FToolset` in the call recorder. | No change. Correction of 2026-11-29: the first version of this audit asked to remove the overrides, but they are on `FToolset`. | None |
| C4 | `ToolCallAsyncResultString.h` removed. The result classes moved to the new runtime module `AsyncFunctionResult` (`UAsyncFunctionResultString`, `Void`, `FutureHandler`). `UToolsetRegistry::ExecuteTool` now returns `UAsyncFunctionResultString*`. | 2 includes, 9 lines, 3 `ExecuteTool` calls. The editor panel holds a `TStrongObjectPtr` to the result. | One header with an include switch and a type alias. Add the `AsyncFunctionResult` module for 5.9. | Adapter |
| C5 | `ToolsetRegistrySubsystem.h`, `ToolsetLibrary.h` and `SandboxLibrary.h` moved to the new module `ToolsetRegistryEditor`. `UToolsetDefinition` now implements `IToolsetProvider` from the new runtime module `ToolsetCore`. | 7 subsystem includes, 1 library include. | For engine 5.9 or later, add `ToolsetRegistryEditor` and `ToolsetCore` to `TurboMCP.Build.cs`. The include paths do not change. | Adapter (Build.cs only) |
| C6 | `UToolsetRegistry::RegisterToolsetClass`, `UnregisterToolsetClass`, `IsToolsetClassRegistered` and `GetToolsetJsonSchema` take `TSubclassOf<UObject>` instead of `TSubclassOf<UToolsetDefinition>`. | 8 calls. | No change expected, because the old type converts. Make sure that it compiles. | Both |
| C7 | `FModelContextProtocolServer::StartServer`, `StopServer`, `IsServerRunning`, `GetServerPort` renamed to `Start`, `Stop`, `IsRunning`, `GetPort`. Epic marks the old names as deprecated, and 6.0 removes them. | 1 `GetServerPort` call. | Keep the old name now. It compiles with a deprecation warning. After 5.8 support ends, use the new names. | Adapter later |
| C8 | `UModelContextProtocolSettings` moved from module `ModelContextProtocolEngine` to `ModelContextProtocol`. The fields keep their names. | 2 uses. The config section `[/Script/ModelContextProtocolEngine.ModelContextProtocolSettings]` is in `TestProject/Config/DefaultEditorPerProjectUserSettings.ini` and `Tools/package_consumer.py`. | Write the section under both names, or choose by engine version. Without this, the port and auto-start values are silently ignored on 5.9. | Both |
| C9 | `SemanticSearchToolset` plugin removed with no replacement toolset. The `SemanticSearch` plugin remains, without a toolset. | Enabled only in `TestProject/TurboMCPTest.uproject`. No test or tool uses it. | Remove the entry. Then make sure that the 5.8.4 tests pass. | Both |
| C10 | `FToolsetImage::SetFrom...` deprecated in 5.9 and replaced by `SetFromImageView`. | Not called directly. | No change. Make sure that the plugin compiles. | None |

## Behavior changes

| # | Change in 5.9 | Effect on TurboMCP | Required work |
| --- | --- | --- | --- |
| B1 | New tool access modes. The engine writes `meta=(AIAccessMode="Read"\|"Write"\|"Execute")` into each schema as `annotations.accessMode`. A host reads this value to know which calls need approval from the user. A function without the key defaults to `Execute`. | All 196 TurboMCP tools have no `AIAccessMode`. On 5.9 they all report `execute`, so clients can ask for approval on every read. | Add `AIAccessMode` to every tool. `Read*`, `Look*` and `Preview*` tools are `Read`. `Edit*` tools are `Write`. Review `EditTurboMCPPlayInvoke`, `EditTurboMCPPlayInput`, `EditTurboMCPDiagnosticConsole` and `EditTurboMCPAssetDelete` for `Execute`. 5.8.4 ignores the key, so this works on both. |
| B2 | MCP media envelope. The editor adapter turns `FToolsetImage` values into native image content blocks. | Capture tools and `Tools/tmcp.py` can receive non-text blocks. | Test mixed text and image results. Keep 5.8.4 behavior. |
| B3 | JSON `null` for null object references instead of the `"None"` string. | Wrappers and result tests that compare with `"None"`. | Add null fixtures. |
| B4 | Child actor guard in `SetObjectProperties`. | The engine refuses edits on child actor instances. | Expect the refusal and target the template. Do not work around the guard. |
| B5 | New `IToolsetPermissionProvider`, blocked and allowed name lists, and `UndoCaptureParticipant`. | TurboMCP has its own policy and undo guards. | Review in step 4 so that the two systems do not conflict. |
| B6 | `SlateInspectorToolset` fields are read-only, and Epic removed `ToModifierKeysState()`. | TurboMCP depends on this plugin and uses its types. | Make sure that the plugin compiles. |

## Native toolset inventory

The engine has 32 toolset plugins in 5.8.4 and 55 in 5.9.0-preview-2.

Removed: `SemanticSearchToolset` and `UMGToolSet`. `UMGToolSet` had 23 widget tools in 5.8.4 (for example `AddWidget`, `MoveWidget`, `RenameWidget`, `WrapWidgets`, `CompileWidgetBlueprint`). On 5.9, TurboMCP widget tools are the only widget tree editing tools in the engine.

Epic removed `UMGToolSet` in commit [c1cfff0043](https://github.com/EpicGames/UnrealEngine/commit/c1cfff0043) on 2026-11-02 (CL 60010680, Dev-5.9 branch). The commit message gives no product reason. It says that a UE6 main branch removed or moved the files. The commit removes the full plugin, and `ue5-main` does not have the folder. We found no moved copy in 5.9.0-preview-2. Epic changed the toolset in 2026-05 and 2026-06 (UE-373601, an agent skill for `CreateEditorUtilityWidget`). The editor helper `UMGEditor/Public/WidgetBlueprintOperationUtils.h` stays in 5.9. Epic can add these tools again under a different name in a later release.

The engine adds 25 toolsets.

- Editor and code: AgentPluginToolset, BlueprintToolsets, CheatsToolset, ConsoleToolset, FileSystemToolset, KnowledgeBaseToolset, PerfToolset, RewindDebuggerToolset.
- User interface and input: CommonUIToolset, InputToolset, WidgetAnimationToolset, WidgetStaticAnalysisToolset.
- Capture and media: CaptureManagerToolset, MediaToolset, MovieRenderPipelineToolset, SceneCaptureToolset.
- Content: GeometryToolset, MetaSoundToolset, NavMeshToolset, TextureGraphToolset.
- MetaHuman: AllMetaHumanToolsets, MetaHumanAnimatorToolset, MetaHumanCalibrationProcessingToolset, MetaHumanDepthGeneratorToolset, MetaHumanToolsetCore.

Tools removed from toolsets that 5.9 keeps:

| Toolset | Removed tool | Replacement in 5.9 |
| --- | --- | --- |
| EditorToolset | `GetLogCategories`, `GetLogEntries`, `GetVerbosity`, `SetVerbosity`, `SearchCVars` | Moved to ConsoleToolset, with the same names |
| EditorToolset | `CaptureViewport` | `CaptureEditorViewport` and `CaptureActiveEditorView` in SceneCaptureToolset |
| GASToolsets | `FindCueNotifyAssets` | Not found. `ListCues`, `GetCueInfo` and `FindCueTagsWithoutNotifies` are new. |
| SemanticSearchToolset | `Search`, `FindSimilar` | None |
| UMGToolSet | 23 widget tree tools | None in the engine. TurboMCP widget tools do the same work. |

The other 24 kept toolsets remove no AI-callable tool. This list compares function names only. A tool that keeps its name can change its parameters.

Kept toolsets with large growth:

| Toolset | 5.8.4 tools | 5.9 tools |
| --- | --- | --- |
| EditorToolset | 25 | 294 |
| SlateInspectorToolset | 14 | 30 |
| MVVMToolset | 9 | 31 |
| NiagaraToolsets | 56 | 57 |

## Overlap with TurboMCP

TurboMCP has 196 tools in 4 toolsets: `TurboMCPReadToolset`, `TurboMCPLookToolset`, `TurboMCPPreviewToolset` and `TurboMCPEditToolset`. Most edit tools have a preview twin. The table compares by name and domain only. A decision for each row needs the schemas and a runtime test.

| Domain | Native 5.9 tools | TurboMCP tools | Overlap |
| --- | --- | --- | --- |
| Blueprint graph editing | BlueprintToolsets (81). Node tools: `CreateNode`, `ConnectPins`, `DeleteNode`, `SetPinValue`, `ArrangeGraphLayered`, `FindNodes`, `DiffGraphs`, `CompileBlueprint`. A Blueprint DSL: `Read`, `Write`, `Edit`, `Schema`, `Docs`. | Graph load, patch, append, connect, replace, repoint, swap call, knots, tidy, collapse, sequence, transfer, dead code, pin default, node find, node resolve, compile, BP lint | High. Native tools cover single node edits and auto layout. TurboMCP adds preview, batch, tidy and replace plans, safety guards, and graph-level fixes. |
| Blueprint members | BlueprintToolsets: variables, functions, params, event dispatchers, interfaces, components events, parent | Variable, function, local variable, dispatcher, interface, override, struct and enum tools, reparent | High. |
| Comments and notes | BlueprintToolsets: comment boxes, node notes | Comment and comment list | Medium. |
| Materials | EditorToolset: `CreateMaterial`, `AddExpression`, `ConnectExpressions`, `LayoutExpressions`, `DeleteUnusedExpressions`, parameters, `DiffMaterial` | Material load, trace, blocks, labels, tidy, instance set | Medium. TurboMCP focuses on reading, layout and labels. |
| Assets, actors, levels | EditorToolset: find, load, save, duplicate, remove, references, actors, components, data layers, collections, transactions, PIE | Asset search, describe, refs, remove, revert, undo, save, dirty list, data assets, data tables, play tools | High. |
| Widgets | WidgetAnimationToolset (10), WidgetStaticAnalysisToolset (5), CommonUIToolset (16), MVVMToolset (31). No widget tree editing after UMGToolSet removal. | Widget tree, inventory, property, add, remove, rename, retarget, subtree copy, bind, event, preview, CommonUI button style | Low for tree editing (TurboMCP only). New native coverage for animation, MVVM, static analysis and CommonUI runtime state. |
| Capture | SceneCaptureToolset (5): `CaptureActiveEditorView`, `CaptureEditorViewport`, viewport list. EditorToolset: `CaptureAssetImage`, `CaptureEditorImage` | Capture, widget preview, layout report | Medium. |
| Diagnostics | ConsoleToolset with LogsToolset, FileSystemToolset (10), PerfToolset (5) | Editor log, diagnostic console, status, call log, call cost | Medium. |
| Knowledge | KnowledgeBaseToolset (6): `CreateMarkdownKnowledgeBase`, `QueryKnowledgeBase`, `WriteKnowledge`, tags | Tool help, tool index, tool schema | Low today. Relevant to the planned code vector database design. |

The repository rule applies to every row: choose adopt, adapter, retain or defer. Do not remove a useful TurboMCP workflow only because a native tool has a similar name.

## Work order for full 5.9 compatibility

1. Make the "Both" changes on the 5.8.4 baseline first (C1, C8, C9, B1). Do the 5.8.4 test suites. These changes reduce the 5.9 work without risk to the pin.
2. Add the version adapters (C2, C4, C5) behind one engine version macro.
3. Make a separate 5.9.0-preview-2 source checkout under C:/Dev and compile the plugin. Fix the breaks that this audit did not find.
4. Do the recorder lifecycle, discovery, media and null, and undo and dirty-state fixtures on both engines (B2, B3, B4).
5. Decide adopt, adapter, retain or defer for each overlap row. Update the help and trap data and the site.
6. Package for the installed engine (R12, R16). Then change `engine.lock.json` and set `supported: true` only after the full matrix passes.

R14 stays `needs_reconciliation` until a reviewer approves these adapters, one at a time.
