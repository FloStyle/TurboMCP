# Unreal 5.9 safety systems and overlap review

[Unreal 5.9 planning](../engine-compatibility.md)

Date: 2026-11-29. Target: tag `5.9.0-preview-2`. This review covers item B5 and step 11 of the 5.9 work plan. It comes from a reading of the engine source. No 5.9 editor ran, so a runtime test must confirm each result.

## Results of the B5 review

5.9 adds three systems that are near to the TurboMCP safety guards: a permission provider, name filters and undo capture. The table gives the result for each one.

| # | 5.9 system | Effect on TurboMCP | State |
| --- | --- | --- | --- |
| S1 | Undo capture. A host can put a `UTransactor` in `FToolCallContext::CaptureBuffer`. `ObjectFunctionToolCall.cpp` then calls `BeginCaptureStep` around the tool function. The `AsyncFunctionResultEditor` module answers that call with an `FTransactionBufferOverride`. If that module is not loaded, no capture occurs. The override sets `GEditor->Trans` to the capture buffer and opens a transaction on it. | If `GEditor->IsTransactionActive()` is true, TurboMCP edit tools refuse to run. The plugin code outside the tests has 63 of these guards. During a captured call this function returns true, so the edit tools refuse every call. The 5.9 AI Assistant sets a capture buffer (`AIAssistantWebApplication.cpp`). The MCP server does not set one, so MCP clients are not affected. | Done on branch `feat/ue59-adapters`. Tested on 5.9.0 on 2026-12-21 (test-host-capture), with one fix and open tools: see [the candidate record](ue59-candidate.md#s1-b2-and-b3-runtime-checks-2026-12-21). See the implementation below. |
| S2 | Name filters. `AddBlockedName` and `SetNameFilters` work as in 5.8. | 5.9 moves the native data table and Blueprint tools from Python to C++ with new names. The old TurboMCP filters did not match the new names. | Fixed. `TurboMCPModule.cpp` also blocks `DataTableToolset.AddRows`, `SetRows`, `RenameRows` and `BlueprintToolset.SetPinValue`, `CompileBlueprint`. |
| S3 | Script tools. 5.9 removes `ProgrammaticToolset.execute_tool_script`. `PythonScriptingTools.execute_python` runs Python, and its runner can call other tools. | TurboMCP blocked the 5.8 script tool, because a script can call native write tools and go around the per-tool filters. On 5.9, `execute_python` gives the same access. | Decided: stays available. |
| S4 | Permission provider `IToolsetPermissionProvider`. A host gives roles. Only some Epic toolsets read them, for example CheatsToolset and EditorAppToolset. | TurboMCP does not read roles, and the registry does not hide TurboMCP tools because of roles. There is no conflict. | No change. |
| S5 | `IUndoCaptureParticipant`. A toolset can keep derived editor state out of a capture, and rebuild it after a rollback. | TurboMCP refreshes asset editors after some edits. If S1 is solved, a captured TurboMCP edit can record editor preview state. A participant is then necessary. | Depends on S1. |
| S6 | `IsValid` and `AnswersUnattributedCalls` on `FToolset`. | The recorder wrapper forwards both to the inner toolset. | Fixed on branch `feat/ue59-adapters`. |
| S7 | Live Coding reinstancing. `FToolsetRegistry::ReplaceReinstancedToolsets` replaces a registered toolset that is not valid with a new `FFunctionLibraryToolset`. 5.8.4 does not have this function. | After a Live Coding reload of a TurboMCP toolset class, the inner toolset is not valid, so the wrapper is not valid. The engine then registers a toolset without the wrapper. Call recording, parameter aliases, the tool policy and the save result capture stop, and no message shows it. | Done on branch `feat/ue59-adapters`, not tested on 5.9. `RegisterToolset` broadcasts the registry change event after the replacement. The recorder listens to this event and wraps the new handler again. It leaves a handler that is not valid for the engine to replace. |

### Options for S1

1. Keep the refusal. TurboMCP edits do not run from the 5.9 AI Assistant. The refusal message must then tell the user to use an MCP client.
2. Accept the capture transaction. TurboMCP finds the transaction that `FTransactionBufferOverride` opened, and does not count it as a user transaction. This needs a supported way to identify the override. The 5.9 source has no public query for it. The transaction title is not a supported contract.
3. Ask Epic for a public query, for example "is a capture override installed". Use option 1 until then.

Recommendation: option 3, with option 1 now. Option 2 depends on private behavior.

Maintainer decision of 2026-12-01: TurboMCP stays an add-on that works with the Epic tools and the toolset subsystem. Use a documented option 2. When Epic adds a public query, change to option 3.

TurboMCP can identify the capture from public data. The recorder receives the call context, and `FToolCallContext::CaptureBuffer` names the buffer. During the call, `GEditor->Trans` is that buffer, and `UTransBuffer::ActiveCount` is 1 before TurboMCP opens its own transaction.

Blocker found on 2026-12-01: the TurboMCP rollback does not work inside a capture. `UTransBuffer::CanUndo` refuses an undo while any transaction is open, so `UndoTransaction` fails. `UTransBuffer::Cancel` cancels the full open transaction, so a TurboMCP `Cancel()` also removes the capture transaction. TurboMCP uses `UndoTransaction(false)` or `Cancel()` for rollback in about 60 places. If TurboMCP only accepts the capture, a failed edit stays partly applied, and the host loses its capture. Option 2 therefore needs a rollback path for captured calls before the guard accepts the capture.

Maintainer decision of 2026-12-01: keep the MCP path safe as it is, and adapt to what the host does.

Implementation on branch `feat/ue59-adapters`:

- `TurboMCPTransactionGuard` holds the logic. The recorder marks a 5.9 call with `FToolCallContext::CaptureBuffer`, only for the synchronous part of the call.
- The 65 edit guards in 44 files use `IsForeignTransactionActive()`. It accepts a transaction if `GEditor->Trans` is the marked buffer and `ActiveCount` is 1. Any other open transaction still blocks the edit.
- The three tool rollbacks that call `Cancel()` use `CancelAfterRestore()`. These tools restore the objects first. Inside a capture the cancel is skipped, so the host keeps its capture.
- Inside a capture, a rollback that uses `UndoTransaction` fails, because the capture keeps a transaction open. The tool then reports a failed rollback, as it does today. The host can undo the full call from its capture.
- MCP clients and 5.8.4 give no mark, so their behavior does not change.

Run these tests on 5.9:

- An AI Assistant edit that succeeds.
- An AI Assistant edit that fails and rolls back.
- The host undo of both edits.
- The same edits from an MCP client.

### Options for S3

1. Block `PythonScriptingTools.execute_python`, as TurboMCP blocked the 5.8 script tool.
2. Keep it available, and record in the help that Python code is not under the TurboMCP guards. The current help already says that direct Python and editor code is not intercepted.

Recommendation: option 2. `execute_python` is a general Python tool, not only a batch of tool calls. A block removes a general engine feature.

Maintainer decision of 2026-12-01: option 2. `execute_python` stays available.

## Overlap decisions for step 11

These are proposals. Maintainer decision of 2026-12-01: all rows are deferred to a later step of the 5.9 work. The words have these meanings:

- Adopt: the help sends users to the native tool. TurboMCP adds no tool for that work.
- Adapter: TurboMCP calls the native tool and adds its guards.
- Retain: TurboMCP keeps its tool.
- Defer: decide after the 5.9 runtime tests.

| Domain | Proposal | Reason |
| --- | --- | --- |
| Blueprint graph editing | Retain | TurboMCP adds preview, batch plans, tidy and graph-level fixes. The native `SetPinValue` and `CompileBlueprint` go around the TurboMCP guards, so TurboMCP blocks them (S2). Review the other native write tools, for example `CreateNode` and `ConnectPins`, for the same block after the runtime tests. |
| Blueprint members | Retain | TurboMCP covers more member types and does preview first. |
| Comments and notes | Retain, adopt node notes | TurboMCP has comment boxes. Native node notes have no TurboMCP twin. |
| Materials | Retain reading and layout, adopt authoring | TurboMCP has no tools that create materials or expressions. The native tools fill that gap. |
| Assets, actors, levels | Retain, defer the native write tools | The native remove and save tools go around the TurboMCP save and dirty-state guards. Decide on a block after the runtime tests. |
| Widgets | Retain tree editing, adopt animation, MVVM, static analysis and CommonUI state | TurboMCP is the only tool set that edits the widget tree. The native toolsets cover areas that TurboMCP does not cover. |
| Capture | Retain | The B2 change keeps the 5.9 image blocks in the clients. Compare the native viewport capture after the runtime tests. |
| Diagnostics | Retain, adopt LogsToolset and PerfToolset | TurboMCP has the call log and the call cost. The native tools add log search and performance data. |
| Knowledge | Defer | KnowledgeBaseToolset is input for the vector database design (priority 3). |

## Next steps

1. S1 is implemented and waits for the 5.9 tests. S3 is decided. The overlap rows are deferred. TurboMCP does not block some native Blueprint write tools, for example `ConnectPins`, `DisconnectPins`, `AddNodePin` and `AddFunctionParam`. These tools stay as they are for now (maintainer decision of 2026-12-01).
2. Test the S7 fix with a Live Coding reload of a TurboMCP toolset class on 5.9. Make sure that the recorder log shows the new wrap, and that the next call writes its start and end records.
3. Run the 5.9 runtime tests. Make sure that S1 works with a captured call, and that S2 works with discovery on 5.9.
4. Update the tool help and the trap data for the decisions.

## Correction of 2026-12-19: widget tools in Unreal 5.9.0

The Widgets rows of this review and of the [preview-2 comparison](ue59-preview2-comparison-2026-11-28.md) say that TurboMCP is the only tool set that edits the widget tree on 5.9. That was true for 5.9.0-preview-2. It is not true for the release: tag `5.9.0-release`, commit `3eff67728f3af055923319b71972e86b39cc77bd`. This correction comes from a reading of the 5.9.0 source. No 5.9.0 editor ran for it.

### Source facts

- 5.9.0 has no `UMGToolSet` plugin. `Engine/Plugins/Experimental/Toolsets/UE59-DISABLED.md` says that its tools now live in the `UMGEditor` module.
- `UMGEditor` is an engine editor module, not a plugin. Two of its editor subsystems implement `IToolsetProvider` with instance dispatch, so their tools take no `instance` argument.
- The registry names a toolset `<module>.<class name without prefix>` (`FFunctionLibraryToolset::GetToolsetClassName`). The two toolset names are therefore `UMGEditor.WidgetBlueprintEditorSubsystem` and `UMGEditor.UMGDebuggerSubsystem`. These names come from the source rule, not from a running editor.
- `UMGEditor.WidgetBlueprintEditorSubsystem` has 47 AI-callable tools:
  - tree: `CreateWidgetBlueprint`, `CreateAndAddWidget`, `MoveWidget`, `RemoveWidget`, `RenameWidget`, `WrapWidgets`, `ReplaceWidgetWithTemplate`, `ReplaceWidgetWithNamedSlot`, `ReplaceWidgetWithChild`, `SetNamedSlotContent`, `ToggleWidgetAsVariable`, `BindToEventProperty`, `CompileWidgetBlueprint`;
  - queries: `GetWidgets`, `GetNamedSlots`, `GetBindWidgetRequirements`, `ListWidgetBlueprints`, `ListWidgetClasses`, `GetWidgetClassInfo`, `GetContainerWidgetNavigationDoc`;
  - images: `ExportWidgetPreviewToPNG`, `CaptureWidgetThumbnail`;
  - UI components: `AddUIComponent`, `RemoveUIComponent`, `MoveUIComponent`;
  - palette: `GetPaletteFavorites`, `AddPaletteFavorite`, `RemovePaletteFavorite`, `GetPaletteCategory`, `SetPaletteCategory`;
  - widget animations (17 tools): `CreateWidgetAnimation`, `ListWidgetAnimations`, `FindWidgetAnimation`, `RenameWidgetAnimation`, `SetWidgetAnimationDisplayLabel`, `SetWidgetAnimationLength`, `RemoveWidgetAnimation`, `DuplicateWidgetAnimation`, `MoveWidgetAnimation`, `AddWidgetToAnimation`, `GetWidgetAnimationBindings`, `RemoveWidgetBinding`, `GetWidgetAnimationBindingInfos`, `GetTransformMask2D`, `SetTransformMask2D`, `SetWidgetMaterialTrackBrushPropertyPath`, `GetWidgetMaterialTrackBrushPropertyPath`.
- `UMGEditor.UMGDebuggerSubsystem` has 6 tools for the widget lifetime log: `StartWidgetLifetimeLogging`, `StopWidgetLifetimeLogging`, `ClearWidgetLifetimeLog`, `GetWidgetLifetimeLogStatus`, `GetWidgetLifetimeEvents`, `ShowWidgetLifetimeLogWindow`.
- For a restricted host (`IToolsetPermissionProvider::IsRestricted`), the subsystem hides `ToggleWidgetAsVariable` and `BindToEventProperty`.
- No native widget tool writes slot properties. `CreateAndAddWidget` has no slot input. `MoveWidget`, `WrapWidgets` and `ReplaceWidgetWithTemplate` copy the old slot values to the new slot. Each widget record that the tools return names its slot object. The generic `EditorToolset.ObjectToolset.SetProperties` can write a property of any object. A write to a slot object through it is not verified.
- `CreateAndAddWidget` opens one "Add Widget" transaction and then a second "Rename Widget" transaction. `ToggleWidgetAsVariable` opens no transaction.
- The preview-2 `WidgetAnimationToolset` is not in 5.9.0. The animation tools above replace it.

### Toolsets in 5.9.0

`AllToolsets.uplugin` at the release tag enables 43 plugins. The widget-related plugins in that list are `CommonUIToolset`, `MVVMToolset`, `SlateDebugger`, `SlateInspectorToolset`, `WidgetExecutor`, `WidgetFinder` and `WidgetStaticAnalysisToolset`. These are not Widget Blueprint tree editors.

`UE59-DISABLED.md` names these toolsets as not part of 5.9: CommonUIToolset, CaptureManagerToolset, MetaHumanToolsetCore, MetaHumanAnimatorToolset, AllMetaHumanToolsets, MetaHumanGenerator, FabToolset, MassGameplayToolset and CrashDiagnosticsToolset. It also names SemanticSearchToolset and UMGToolSet as not in the release.

The source disagrees with that note for CommonUIToolset. At the same tag, `AllToolsets.uplugin` enables `CommonUIToolset`, and the `CommonUI` plugin has the `CommonUIDebugging` module that the note gives as the missing dependency. The local 5.9.0 build at `C:/Dev/UE_5.9` has a CommonUIToolset DLL. Whether a 5.9.0 editor registers CommonUIToolset is not verified. The other eight toolsets of the note are not in `AllToolsets.uplugin`.

### Overlap of the TurboMCP widget tools

This table is a proposal for the owner, not a decision. It comes from the source only. No row has runtime parity evidence, so every `preference` in [tool-routing.json](tool-routing.json) stays `unverified`. `W.` is `UMGEditor.WidgetBlueprintEditorSubsystem.` and `O.` is `EditorToolset.ObjectToolset.`.

| TurboMCP tool | Native 5.9.0 equivalent | What TurboMCP adds | Proposal |
| --- | --- | --- | --- |
| `ReadTurboMCPWidgetTree` | `W.GetWidgets`, `W.GetNamedSlots` | Selected hierarchy data as text, with no compile or save. | Retain |
| `ReadTurboMCPWidgetInventory` | `W.ListWidgetBlueprints` (folder list only) | A search by class, references, overrides and graph nodes. | Retain |
| `ReadTurboMCPWidgetProperty` | `O.GetProperties` on the widget or its slot object (generic) | Supported widget and parent-slot properties by name. | Retain |
| `PreviewTurboMCPWidgetProperty` | None. The native tools have no dry run. | Before and after values with no change. | Retain |
| `EditTurboMCPWidgetProperty` | `O.SetProperties` on the widget or its slot object (generic) | Preview and edit pair, read-back after the editor notification, unknown-field refusal that names the class. | Retain |
| `PreviewTurboMCPWidgetAdd` | None. The native tools have no dry run. | Checks the slot fields against the slot class of the parent before construction. | Retain |
| `EditTurboMCPWidgetAdd` | `W.CreateAndAddWidget` | Slot fields in the add call, unknown slot-field refusal, read-back of every slot field, one marked undo transaction. Both call the subsystem `AddWidget`. The native tool also takes a child index and can set the root widget. | Retain. Consider a child index. |
| `PreviewTurboMCPWidgetRemove` | None. The native tools have no dry run. | The subtree that the edit removes, with no change. | Retain |
| `EditTurboMCPWidgetRemove` | `W.RemoveWidget` | The preview pair and the TurboMCP edit guards. On 5.9 TurboMCP calls the same subsystem function. | Adapter (current state). Prefer native when no preview or guard is necessary. |
| `EditTurboMCPWidgetRename` | `W.RenameWidget` | The TurboMCP edit guards. On 5.9 TurboMCP calls the same subsystem function. | Adapter (current state). Prefer native when no guard is necessary. |
| `EditTurboMCPWidgetsAsVars` | `W.ToggleWidgetAsVariable` (one widget for each call, hidden for a restricted host) | Several widgets in one call. On 5.9 TurboMCP calls the same subsystem function for each widget. Neither tool opens an undo transaction. | Retain |
| `PreviewTurboMCPWidgetEvent` | None. The native tools have no dry run. | The pins and the existing or new node ID, with no change. | Retain |
| `EditTurboMCPWidgetEvent` | `W.BindToEventProperty` (hidden for a restricted host) | The preview pair, the pins and the node ID in the result. The native tool returns a Boolean. | Retain |
| `EditTurboMCPWidgetBindAdd` | None | A single-cast property binding with a check of the function signature and purity. | Retain |
| `PreviewTurboMCPWidgetRetarget` | None | The bindings whose widget or delegate is missing. | Retain |
| `EditTurboMCPWidgetRetarget` | None. `W.RemoveWidgetBinding` removes animation bindings, not property bindings. | Removal of those bindings. | Retain |
| `PreviewTurboMCPWidgetSubtreeCopy` | None | A copy plan of one widget and its descendants into another Widget Blueprint. | Retain |
| `EditTurboMCPWidgetSubtreeCopy` | None | Subtree copy between two Widget Blueprints. | Retain |
| `LookTurboMCPWidgetPreview` | `W.ExportWidgetPreviewToPNG` (design size, compiled Blueprint, no sample values) | Sample values, a function call after the values, and a size. | Retain |
| `ReadTurboMCPCommonButtonStyle` | `O.GetProperties` on the style Blueprint (generic) | The explicit shared style defaults only. | Retain |
| `PreviewTurboMCPCommonButtonStyle` | None. The native tools have no dry run. | Before and after values with no change. | Retain |
| `EditTurboMCPCommonButtonStyle` | `O.SetProperties` on the style Blueprint (generic) | The preview pair and the explicit-defaults scope. | Retain |

Summary: 22 TurboMCP widget tools. 8 have a native equivalent in `UMGEditor.WidgetBlueprintEditorSubsystem`. 4 have only the generic object property tools. 10 have no native equivalent: the 5 preview tools whose edit twin has an equivalent, `EditTurboMCPWidgetBindAdd`, the retarget pair and the subtree copy pair. Native-only work that TurboMCP does not cover: move, wrap, replace, named slots, widget animations, UI components, palette, Widget Blueprint compile, thumbnail, navigation documentation, BindWidget requirements and the widget lifetime log.

On 5.9 the TurboMCP widget edits call `UWidgetBlueprintEditorSubsystem` through `Public/TurboMCPWidgetOps.h`. For add, remove, rename and the variable flag, the TurboMCP tool and the native tool therefore share the stock operation. TurboMCP adds its guards, its preview and its result.

Owner decisions that this table needs:

1. Accept or change each proposal.
2. Decide whether TurboMCP blocks the native write tools that go around its guards, as it does for `SetPinValue` and `CompileBlueprint` (S2). For example `W.RemoveWidget`, `W.RenameWidget` and `O.SetProperties`.
3. Decide whether the tool help sends users to the native-only tools above.
