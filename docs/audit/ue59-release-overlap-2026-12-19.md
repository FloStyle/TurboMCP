# Unreal 5.9.0-release native toolset overlap audit

[Unreal 5.9 planning](../engine-compatibility.md)

Date: 2026-12-19. This record compares the 202 TurboMCP tools with the native AI toolsets of the Unreal 5.9.0 release. It is a source audit only. Nobody built the plugin or ran the 5.9 editor for it. Every recommendation is a proposal for the owner. Nothing in this record changes code, settings or trap data.

| Item | Value |
| --- | --- |
| Engine | tag `5.9.0-release`, commit `3eff67728f3af055923319b71972e86b39cc77bd` (local clone `C:/Dev/UE_5.9`) |
| TurboMCP | branch `docs/v2-ue59-overlap` from `ba3729bc` (`codex/ue59-preparation`) |
| TurboMCP tool source | `Plugins/TurboMCP/Source/TurboMCP/Public/Tools/TurboMCPToolsets.h`, SHA-256 `1056b9d0...a4f7`, 202 tools: Read 42, Look 6, Preview 71, Edit 83 |
| Earlier records | [5.9.0-preview-2 audit](ue59-preview2-comparison-2026-11-28.md), [safety and overlap review](ue59-safety-and-overlap-review.md), [native overlap of 2026-10-17](native-overlap.md) |

Paths in this record are relative to `Engine/` of the engine clone, unless they start with `Plugins/TurboMCP`, `docs` or `Tools`. A native tool name has the form `<Module>.<Class without U>.<Function>`, for example `BlueprintToolsets.BlueprintToolset.SetPinValue`. `FFunctionLibraryToolset::GetToolsetClassName` in `Plugins/Experimental/ToolsetRegistry/Source/ToolsetRegistry/Private/ToolsetRegistry/FunctionLibraryToolset.cpp` makes this name. The tables below drop the module part.

## Summary

| Count | Value |
| --- | --- |
| Native toolsets in the 5.9.0 source, tests excluded | 163 toolsets, 2868 tools (2732 C++, 136 Python) |
| Native toolsets that a default 5.9.0 editor loads (descriptor reading) | 122 toolsets, 2394 tools |
| Native toolsets in the source that the release does not load by default | 41 toolsets, 474 tools |
| TurboMCP Read, Look and Edit tools with a native tool that does the same core job | 77 of 131 |
| TurboMCP Preview tools that are the twin of one of these 77 tools | 43 of 71. No native tool previews a change, so no Preview tool has a native equivalent. |
| TurboMCP tools with no native equivalent | 82 (54 Read, Look or Edit tools and 28 Preview tools) |
| Native toolsets that overlap a TurboMCP tool, also partly | 26, all loaded by default |
| Native toolsets that a default editor loads and that TurboMCP has no route to | 96 of 122. The TurboMCP help and trap data name no native toolset of the release. |
| TurboMCP trap keys that match a 5.9 native tool name | 3 of 23 (`list_toolsets`, `call_tool`, `CaptureAssetImage`) |

The main findings:

1. The largest overlap is the Blueprint graph. `BlueprintToolset` (97 tools) and `BlueprintDslToolset` (7 tools, graph as text with revisions) do the same core job as many TurboMCP graph and member tools: 32 of the 47 Read and Edit tools in these two families. TurboMCP keeps the preview step, the graph refactors and the layout measurements.
2. The widget tree is not TurboMCP-only. `UWidgetBlueprintEditorSubsystem` in `Source/Editor/UMGEditor` gives 47 tools. The preview-2 record was wrong on this point.
3. The release corrects two old reasons to keep TurboMCP source control tools. `SourceControlHelpers.CheckOut` exists, `QueryStates` is a batch query, and `GetAssetSourceControlState` raises when the state is unknown.
4. Some native write tools need a warning in the TurboMCP help: `AssetToolset.Delete` force-deletes, `AssetToolset.ReloadAsset` discards unsaved changes without a question, and the data table and material writes open no transaction.
5. The TurboMCP trap data still uses the 5.8 Python names. On 5.9, 20 of its 23 entries reach no tool.

## 1. Native toolset inventory

### Method

1. Header scan. A script read every `.h` file under `Source` and `Plugins`, without `Intermediate`, `Binaries` and `ThirdParty`. It kept each `UCLASS` that derives from `UToolsetDefinition` or `IToolsetProvider`, also through other classes. It counted each `UFUNCTION` whose meta has `AICallable` or `AIRuntimeCallable` and does not have `AIIgnore`. `UToolsetDefinition::IsFunctionAICallable` in `ToolsetDefinition.cpp` accepts both keys.
2. Python scan. The script counted each method with the `@toolset_registry.tool_call` decorator in `Content/Python`, without test folders.
3. Exclusions. Test classes (`Tests`, `Mocks`, `*Test.h`) and classes with no tool are not counted. Two dynamic toolsets are not counted: `FMCPClientToolset` (it forwards the tools of other MCP servers) and the AI Assistant `FToolCallToolset` (host calls only, `AnswersUnattributedCalls` is false).
4. Load status. A plugin listed in `Plugins/Experimental/Toolsets/AllToolsets/AllToolsets.uplugin` loads, because that plugin has `EnabledByDefault: true`. Engine modules always load in the editor. For other plugins, the script read `EnabledByDefault` and followed the non-optional plugin dependencies of every default plugin.
5. Cross-checks. A plain `grep -c AICallable` gives the same count for `BlueprintToolset.h` (97), `MVVMToolset.h` (36) and `WidgetBlueprintEditorSubsystem.h` (47 plus one comment). `SourceControlHelpers.h` names its own toolset `SourceControl.SourceControlHelpers` in a comment.

The script and its output are not in the repository. The counts can differ from a live editor, see section 5.

### Registration and hide mechanisms

| Side | Mechanism | Scope | Evidence |
| --- | --- | --- | --- |
| Engine | `UToolsetRegistrySettings.BlockedNames` and `AllowedNames` | Project, shared config (`config=Game, defaultconfig`, section `[/Script/ToolsetRegistry.ToolsetRegistrySettings]`). A pattern between slashes is a regular expression, other patterns are case-insensitive substrings. Block wins. A non-empty allow list hides every other name, TurboMCP included. | `Plugins/Experimental/ToolsetRegistry/Source/ToolsetRegistry/Public/ToolsetRegistry/ToolsetRegistrySettings.h` |
| Engine | `FToolsetRegistry::AddBlockedName` and `AddAllowedName` | Session, from code | `ToolsetRegistry.h`; `FToolset::SetNameFilters` in `Toolset.cpp` disables a whole toolset when the pattern matches its name, else single tools by full name |
| Engine | Refusal at call time | A blocked tool is also refused by `call_tool`, not only hidden | `FToolset::ExecuteTool` in `Toolset.cpp` checks `IsEnabled` and `IsToolEnabled` |
| Engine | `IToolsetProvider::IsToolsetHidden` and `GetToolsToHide` | Per registered `IToolsetPermissionProvider` only. No source in `ModelContextProtocol` registers a provider, so MCP clients see everything. `IsRestricted()` hides `BlueprintToolset`, `BlueprintDslToolset` and `SourceControlHelpers` as a whole, and `ToggleWidgetAsVariable` and `BindToEventProperty` of the widget subsystem. | `Source/Runtime/ToolsetCore/Public/ToolsetCore/ToolsetProvider.h`, `ToolsetPermissionProvider.h`, `FFunctionLibraryToolset::GetToolsToHide` |
| Engine | `SetObjectPropertiesBlockedClasses` and `SetObjectPropertiesBlockedProperties` | Refuse `ObjectToolset.SetProperties` for some classes or properties | `ToolsetRegistrySettings.h` |
| Engine | `AgentSkillBlockedNames` and `AgentSkillAllowedNames` | Hide agent skills | `ToolsetRegistrySettings.h` |
| Engine | Plugin list of the project | Disable a toolset plugin. `AllToolsets` lists each toolset plugin as a dependency, so the result of a single disable needs a run. | `AllToolsets.uplugin` |
| Engine | `UModelContextProtocolSettings.bEnableToolSearch` (default true) | Changes only how tools register: 4 meta-tools (`list_toolsets`, `describe_toolsets`, `describe_tools`, `call_tool`) instead of every tool. It hides nothing. | `Plugins/Experimental/ModelContextProtocol/Source/ModelContextProtocol/Public/ModelContextProtocolSettings.h`, `Private/ModelContextProtocolToolSearch.h` |
| TurboMCP | `UTurboMCPSettings.DisabledToolDomains` and `ToolOverrides` | User preference (`EditorPerProjectUserSettings`), restart required. A disabled Preview tool also disables its Edit twin. `TurboMCPModule.cpp` turns each disabled tool into a registry block pattern, so discovery hides it. | `Plugins/TurboMCP/Source/TurboMCP/Public/TurboMCPSettings.h`, `TurboMCPToolPolicy.cpp` |
| TurboMCP | Native safety filters | 5 block patterns for 5.8 and 5.9 native names: data table row writes, `SetPinValue`, `CompileBlueprint`, the 5.8 script tool | `RegisterToolsets` in `Plugins/TurboMCP/Source/TurboMCP/TurboMCPModule.cpp` |

### Toolsets that a default 5.9.0 editor loads

"AllToolsets" means that `AllToolsets.uplugin` lists the plugin. "Dependency" means that a default plugin depends on it.

| Plugin or module | Toolset classes (tools) | Total | Load reason | Scope |
| --- | --- | --- | --- | --- |
| EditorToolset | Actor 22, Asset 24, CurveAtlas 13, CurveTable 10, DataAsset 2, DataTable 11, EditorApp 43, Level 37, MaterialInstance 14, Material 25, Object 7, Primitive 4, SkeletalMesh 22, SoundWave 2, StaticMesh 22, StringTable 9, Texture 4, UndoHistory 4, UserDefinedEnum 8, UserDefinedStruct 14; Python: PythonScriptingTools 4, BlueprintDiffTools 3 | 304 | AllToolsets | Assets, actors, levels, materials, tables, enums, structs, editor UI, PIE start, Python |
| BlueprintToolsets | BlueprintToolset 97, BlueprintDslToolset 7 | 104 | AllToolsets | Blueprint graphs, members, layout, graph text |
| AnimationAssistantToolset | SequencerDirectorToolset 4; Python: ControlRigTools 44 | 48 | AllToolsets | Sequencer direction, Control Rig |
| StateTreeToolset | Python: StateTreeToolset 49 | 49 | AllToolsets | State Tree |
| NiagaraToolsets | Niagara Assets 4, Blueprint 2, Component 4, Info 1, System 46 | 57 | AllToolsets | Niagara |
| MetaSoundToolset | Authoring 24, Discovery 7, Inspection 13 | 44 | AllToolsets | MetaSound |
| AIModuleToolset | BehaviorTreeToolset 25, EnvironmentQueryToolset 14 | 39 | AllToolsets | Behavior Tree, EQS |
| MVVMToolset | MVVMToolset 36 | 36 | AllToolsets | UMG view models and view bindings |
| PCGToolset | PCGToolset 32, PCGSpatialToolset 1 | 33 | AllToolsets | PCG graphs |
| SlateInspectorToolset | SlateInspectorToolset 30 | 30 | AllToolsets | Slate snapshot, input, wait, forms |
| WidgetExecutor | WidgetExecutorSubsystem 24 | 24 | AllToolsets | Runtime UI input and screenshots |
| PluginToolset | PluginToolset 24 | 24 | AllToolsets | Plugins and descriptors |
| DataflowAgent | DataflowAgentToolset 23 | 23 | AllToolsets | Dataflow graphs |
| NavMeshToolset | NavMeshToolset 21 | 21 | AllToolsets | Navigation queries |
| TextureGraphToolset | TextureGraphTools 18 | 18 | AllToolsets | Texture Graph |
| PhysicsToolsets | PhysicsAssetToolset 17 | 17 | AllToolsets | Physics assets |
| CommonUIToolset | CommonUIToolset 15 | 15 | AllToolsets | CommonUI activatable tree, input routing, focus, event log |
| GASToolsets | AbilitySystemInspector 4, AttributeSet 2, GameplayAbility 1, GameplayCue 7 | 14 | AllToolsets | Gameplay Ability System |
| GameFeaturesToolset | GameFeaturesToolset 14 | 14 | AllToolsets | Game feature plugins |
| SceneCaptureToolset | SceneCaptureToolset 14 | 14 | AllToolsets | Offscreen, viewport and game captures, MP4 recording |
| RewindDebuggerToolset | RewindDebuggerToolset 12, RewindDebuggerVLogToolset 1 | 13 | AllToolsets | Rewind Debugger traces, visual log |
| ConfigSettingsToolset | ConfigSettingsToolset 12 | 12 | AllToolsets | Settings sections |
| GameplayTagsToolset | GameplayTagsToolset 11 | 11 | AllToolsets | Gameplay tags |
| PerfToolset | CsvProfiler 5, GpuProfiler 1, Memory 1, Stats 4 | 11 | AllToolsets | Performance data |
| FileSystemToolset | FileSystemToolset 9 | 9 | AllToolsets | Text files, directories, downloads |
| SlateDebugger | SlateDebuggerSubsystem 9 | 9 | AllToolsets | Focus recording |
| WidgetFinder | WidgetFinderSubsystem 8 | 8 | AllToolsets | Widget queries and highlight |
| AutomationTestToolset | AutomationTestToolset 7 | 7 | AllToolsets | Automation tests |
| ChaosClothAssetToolset | ChaosClothAssetToolset 7 | 7 | AllToolsets | Cloth assets |
| ConversationToolset | Python: ConversationTools 7 | 7 | AllToolsets | Conversation graphs (read) |
| DataRegistryToolset | DataRegistryTools 7 | 7 | AllToolsets | Data registries (read) |
| AnimBlueprintToolset | AnimBlueprintDslToolset 5 | 5 | AllToolsets | Animation Blueprint graph text |
| WidgetStaticAnalysisToolset | WidgetStaticAnalysisToolset 5 | 5 | AllToolsets | Widget tree depth, overrides, connection maps |
| MediaToolset | MediaToolset 4 | 4 | AllToolsets | Media |
| LiveCodingToolset | LiveCodingToolset 3 | 3 | AllToolsets | Live Coding |
| ShellToolset | ShellToolset 3 | 3 | AllToolsets (Win64 editor only) | Processes and shell commands |
| AgentPluginToolset | AgentPluginToolset 2 | 2 | AllToolsets | Agent plugin capabilities |
| CheatsToolset | CheatsToolset 2 | 2 | AllToolsets | Cheat manager calls |
| InputToolset | InputToolset 2 | 2 | AllToolsets | Enhanced Input injection |
| WorldConditionsToolset | WorldConditionTools 2 | 2 | AllToolsets | World conditions |
| Engine module `UMGEditor` | WidgetBlueprintEditorSubsystem 47, UMGDebuggerSubsystem 6 | 53 | Engine module | Widget tree, widget animations, compile, preview PNG; widget lifetime log |
| Engine module `SourceControl` | SourceControlHelpers 42 | 42 | Engine module | State, checkout, changelists, history, submit, sync, revert, branches |
| Engine module `SkeletalMeshEditor` | SkeletalMeshEditorSubsystem 40 | 40 | Engine module | Skeletal meshes |
| Engine module `BehaviorTreeEditor` | BlackboardEditingSubsystem 35 | 35 | Engine module | Blackboards |
| Engine module `Engine` | ConsoleSubsystem 5, LogSubsystem 4, WorldPartitionBlueprintLibrary 2 | 11 | Engine module | Console variables and commands, log file, World Partition |
| Engine module `UnrealEd` | EditorActorSubsystem 1 | 1 | Engine module | Actor descriptors |
| IKRig | IKRig 63, IKRigSolver 20, IKRetargeter 89, IKRetargetOp 70, IKRetargetEvaluation 13 | 255 | Plugin default | IK Rig and retargeting |
| ControlRig | ControlRigSequencerEditorLibrary 238 | 238 | Plugin default | Control Rig in Sequencer |
| LevelSequenceEditor | LevelSequenceEditorSubsystem 145, LevelSequenceEditorBlueprintLibrary 36 | 181 | Plugin default | Level Sequence editing and playback |
| Dataflow | DataflowScriptingSubsystem 47 | 47 | Plugin default | Dataflow |
| PCG | PCGEditorSubsystem 42 | 42 | Plugin default | PCG editor |
| SequencerAnimTools | SequencerAnimToolsEditorLibrary 29 | 29 | Plugin default | Sequencer animation tools |
| Fab | FabToolset 6 | 6 | Plugin default | Fab content |
| EaseCurveTool | EaseCurveToolSubsystem 4 | 4 | Plugin default | Ease curves |
| AIAssistant | AIAssistantToolset 2 | 2 | Plugin default | Project and dock context |
| GameplayCameras | GameplayCamerasEditorSubsystem 2 | 2 | Plugin default | Gameplay cameras |
| SequenceValidator | SequenceValidatorSubsystem 2 | 2 | Plugin default | Sequence validation |
| SkeletalMeshModelingTools | SkeletalMeshConversionSubsystem 1 | 1 | Plugin default | Mesh conversion |
| SequencerScripting | 14 MovieScene extension libraries, SequencerToolsFunctionLibrary 11 | 200 | Dependency | Sequencer scripting |
| Mutable | CustomizableObjectScriptingSubsystem 78 | 78 | Dependency | Mutable |
| DeformerGraph | DeformerGraphScriptingSubsystem 62 | 62 | Dependency | Deformer graphs |
| ToolsetRegistry | AgentSkillToolset 4 | 4 | Dependency | Agent skills (Markdown `SKILL.md` and skill assets) |
| TemplateSequence | TemplateSequenceEditorSubsystem 2 | 2 | Dependency | Template sequences |

Total: 122 toolsets, 2394 tools.

### Toolsets in the source that a default editor does not load

| Group | Plugins (tools) | Total |
| --- | --- | --- |
| In the Toolsets folder, not in AllToolsets | KnowledgeBaseToolset (6), CaptureManagerToolset (3), GeometryToolset (6, Python), MetaHumanGenerator (9, Python), SequencerAnimMixerToolset (1, Python) | 5 toolsets, 25 tools |
| Other plugins, off by default | AnimGenOffline (89), RigMapper (79), UnrealCanvasAnnotations (44), MLDeformerFramework (49), MovieSceneAnimMixer (47), MetaHuman (26), Doodle (19), MarkingMenus (19), UnrealConsoleRuntime (19), ProceduralVegetationEditor (18), ModularTestRunnerEditor (11), CaptureManagerEditor (9), Kimodo (6), MetaHumanCalibrationProcessing (5), GeometryCacheLevelSequenceBaker (3), MeshPartition (3), MetaHumanCalibrationDiagnostics (1), MovieSceneMixedControlRig (1), MovieScenePoseSearchTracks (1) | 36 toolsets, 449 tools |

`Plugins/Experimental/Toolsets/UE59-DISABLED.md` also lists FabToolset, MassGameplayToolset and CrashDiagnosticsToolset as not in the release. Their folders are not in the clone.

### Corrections to earlier records

| # | Earlier statement | Release fact | Evidence |
| --- | --- | --- | --- |
| K1 | Preview-2 audit: TurboMCP widget tools are the only widget tree editors after the removal of `UMGToolSet`. | `UWidgetBlueprintEditorSubsystem` (47 tools) and `UUMGDebuggerSubsystem` (6 tools) are toolset providers in an engine module. The [widget correction](ue59-safety-and-overlap-review.md#correction-of-2026-12-19-widget-tools-in-unreal-590) gives the details. | `Source/Editor/UMGEditor/Public/WidgetBlueprintEditorSubsystem.h`, `Public/Debugging/UMGDebuggerSubsystem.h`; `UE59-DISABLED.md` |
| K2 | Preview-2 audit and `native-overlap.md` rows 11 and 12: `WidgetAnimationToolset` with 10 tools. | No such plugin. The widget subsystem has 17 widget animation tools, for example `CreateWidgetAnimation`, `AddWidgetToAnimation`, `GetWidgetAnimationBindings`. | `WidgetBlueprintEditorSubsystem.h` |
| K3 | `native-overlap.md` row 7 and `tool-routing.json`: native source control has no checkout. Rows 9 and 10: single-asset state that fails open. | `CheckOut`, `Add`, batch `QueryStates` with refresh, and `GetAssetSourceControlState` that raises when the state cannot be read. The toolset is `SourceControl.SourceControlHelpers`, not part of EditorToolset. | `Source/Developer/SourceControl/Public/SourceControlHelpers.h` |
| K4 | Preview-2 audit: ConsoleToolset and LogsToolset. | No such plugins. `UConsoleSubsystem` and `ULogSubsystem` in the `Engine` module give these tools, with `AIRuntimeCallable`. | `Source/Runtime/Engine/Private/Console/ConsoleSubsystem.h`, `LogSubsystem.h` |
| K5 | Preview-2 audit: KnowledgeBaseToolset, CaptureManagerToolset and GeometryToolset are added. | The release does not load them: AllToolsets does not list them. | `AllToolsets.uplugin` |
| K6 | `UE59-DISABLED.md`: CommonUIToolset is not part of 5.9. | `AllToolsets.uplugin` lists it, and `Plugins/Experimental/Toolsets/CommonUIToolset/Binaries/Win64/UnrealEditor-CommonUIToolset.dll` exists. The source contradicts itself. A run must decide. | both files |
| K7 | Trap data and help: meta-tool `describe_toolset`. | 5.9 has `describe_toolsets` and `describe_tools`. | `ModelContextProtocolToolSearch.h` |
| K8 | Tool counts of preview-2: EditorToolset 294, MVVMToolset 31. | EditorToolset 297 C++ tools plus 7 Python tools, MVVMToolset 36. | headers listed above |

## 2. Overlap by family

Overlap types:

- Same job: both sides do the core job of the TurboMCP tool.
- TurboMCP stronger: TurboMCP adds a preview, a check or a result that the native tool does not give.
- Native stronger: the native tool covers more cases or more operations.
- Complementary: the two sides do different jobs in one area.

A family can have more than one type. "P/E" means a Preview and Edit pair.

| Family | TurboMCP tools | Native tools | Overlap | Evidence |
| --- | --- | --- | --- | --- |
| Blueprint graph read | ReadBlueprintLoad, ReadGraphLoad, ReadNodeContext, ReadCommentList, ReadOverrides, ReadBPLint, LookGraphPositions, LookLayoutReport, LookLayoutDoneCheck | BlueprintDslToolset.Read, Diff, FindNodeReferences; BlueprintToolset.ListGraphs, GetGraph, ListFunctions, ListEvents, ListVariables, GetNodeInfos, GetConnectedSubgraph, ListCommentBoxes, GetNodesInCommentBox, GetNodeNote, DiffGraphs; BlueprintDiffTools (Python HTML diffs) | Same job for structure, graph text and comments. TurboMCP stronger for layout geometry, lint and execution context. Native stronger for diffs. | `Plugins/Experimental/Toolsets/BlueprintToolsets/Source/BlueprintToolsets/Public/BlueprintDslToolset.h` (Read returns the revision that Edit needs); `Private/BlueprintToolset.h` |
| Blueprint graph edit | P/E GraphPatch, GraphAppend, GraphConnect, GraphRemove, GraphReplace, GraphRepoint, GraphSwapCall, GraphSequence, GraphSplitValue, GraphCollapse, GraphCopy, GraphTransfer, GraphDead, GraphTidy, GraphFixBackward, GraphGroupMove, GraphKnots, Comment, NodePinGrowth, BatchEdit, LocalVars, BindFunction, BindNewEvent, DelegateRetarget, CustomEventAdd; PreviewGraphCheck, PreviewGraphGroupPlacement, EditGraphPositions, EditPinDefault | BlueprintDslToolset.Write, Edit, Docs, Schema; BlueprintToolset.CreateNode, DeleteNode, ConnectPins, DisconnectPins, SetPinValue, AddNodePin, RemoveNodePin, RetargetNodeClass, SetNodePosition, ArrangeGraphLayered, ArrangeNodes, AddCommentBox, SetCommentBoxText, RemoveCommentBox, SetNodeNote, AddEvent, AddTimeline, AddComponentBoundEvent, SetCreateEventFunction, AddMatchingDelegateFunction, AddMatchingDelegateEvent | Same job for text patch and append, connect, remove, pin default, comments, pin growth, delegate binding and layout. TurboMCP stronger: a preview for each edit and 12 graph refactors with no native twin. Native stronger: node notes, timelines, component bound events, pin removal, class retarget, and a transactional Write of a whole graph document. | `BlueprintDslToolset.h` (Write: "a failure leaves the asset unchanged"; Edit refuses a stale revision); `BlueprintToolset.cpp` has 58 `FScopedTransaction` uses, also in `SetPinValue`, `ConnectPins`, `CreateNode`, `DeleteNode`, `ArrangeGraphLayered` |
| Node discovery | PreviewNodeType, PreviewNodePins, ReadNodeFind, ReadNodeResolve, ReadTypeFind | BlueprintToolset.FindNodeReferences, FindReferencesForPaletteEntry, GetNodeTypePins, FindNodes, GetNodeInfos; BlueprintDslToolset.Schema, FindNodeReferences; ObjectToolset.SearchSubclasses; DataTableToolset.SearchRowStructs | Same job. Complementary for search scope: ReadNodeFind searches assets, FindNodes searches one graph. | `BlueprintToolset.h` (`GetNodeTypePins` "without adding it to the graph") |
| Variables and functions | P/E VarsAdd, VariableFlags, VariableRemove, VariableRename, LocalVariableAdd, LocalVariableRemove, LocalVariableRename, FunctionRename, FunctionFlags, DispatcherAdd, InterfaceAdd, InterfaceRemove, BlueprintReparent, BlueprintCreate, FunctionLibraryCreate, MergeMembers; PreviewOverrideAdd, EditOverrideAdd, EditOverrideRemove, EditFunctionAdd, EditFunctionRemove | BlueprintToolset: Create, CreateMacroLibrary, AddVariable, AddStructVariable, AddObjectVariable, ChangeVariableType, RemoveVariable, RenameVariable, MoveVariable, MoveVariableToParent, SetVariableFlags, SetVariableReplication, SetVariableCategory, SetVariableTooltip, SetVariableReadOnly, SetVariableInstanceEditable, AddFunctionGraph, RemoveFunctionGraph, RenameGraph, MoveGraph, AddFunctionParam (and 5 more param tools), SetFunctionFlags, AddEvent, AddEventGraph, AddEventDispatcher, SetDispatcherSignature, RenameDispatcher, AddInterface, RemoveInterface, SetParent; WidgetBlueprintEditorSubsystem.CreateWidgetBlueprint | Same job for 19 of 20 Read and Edit tools (not MergeMembers). Native stronger in coverage: replication, category, tooltip, type change, parameters, macro libraries. TurboMCP stronger: preview, refusal of a used member (VariableRemove), affected-asset list (VariableRename), member merge. | `BlueprintToolset.h`: `Create` takes BlueprintFunctionLibrary or Interface; `AddEvent` takes `Custom\|<Name>`; `RemoveInterface` has `bPreserveFunctions`; `RenameVariable` keeps a local default |
| Compile and save | EditCompile, EditSave, EditSaveWithoutThumbnail, ReadDirtyList, P/E AssetRevert, P/E AssetUndo, ReadEditQueue | BlueprintToolset.CompileBlueprint (blocked by TurboMCP); WidgetBlueprintEditorSubsystem.CompileWidgetBlueprint; AssetToolset.SaveAsset, IsDirty, ReloadAsset; LevelToolset.SaveCurrentLevel, SaveActor; UndoHistoryToolset (4 read tools) | Same job for compile, save and revert. TurboMCP stronger: compile of 25 assets with diagnostics, save of a clean package, dirty list, revert and undo with confirmation, edit readiness. No native undo or redo action. | `AssetToolset.cpp` `UAssetToolset::SaveAsset` returns without a write when the asset is not dirty; `UAssetToolset::ReloadAsset` uses `EReloadPackagesInteractionMode::AssumePositive`; `UndoHistoryToolset.h` |
| Widgets | ReadWidgetTree, ReadWidgetInventory, ReadWidgetProperty, Read/P/E CommonButtonStyle, P/E WidgetAdd, WidgetRemove, WidgetEvent, WidgetRetarget, WidgetSubtreeCopy, WidgetProperty, PropertyValues; EditWidgetRename, EditWidgetsAsVars, EditWidgetBindAdd, LookWidgetPreview | WidgetBlueprintEditorSubsystem (47): GetWidgets, GetNamedSlots, GetBindWidgetRequirements, CreateAndAddWidget, RemoveWidget, MoveWidget, WrapWidgets, RenameWidget, ToggleWidgetAsVariable, ReplaceWidgetWithTemplate, ReplaceWidgetWithNamedSlot, ReplaceWidgetWithChild, SetNamedSlotContent, BindToEventProperty, 17 animation tools, 3 UI component tools, 5 palette tools, ExportWidgetPreviewToPNG, CaptureWidgetThumbnail, CompileWidgetBlueprint; UMGDebuggerSubsystem (6); MVVMToolset (36); WidgetStaticAnalysisToolset (5); ObjectToolset.SetProperties | Same job for tree read, add, remove, rename, variable flag, event and preview image. Native stronger: move, wrap, replace, named slots, animations, UI components, view models, static analysis. TurboMCP stronger: preview, property read and write with read-back, legacy property bindings, binding repair, subtree copy across Blueprints, CommonButtonStyle defaults, preview with sample values, inventory search. | `WidgetBlueprintEditorSubsystem.h` (`RenameWidget` updates animation, property, MVVM and event bindings); `Private/WidgetBlueprintEditorSubsystem.cpp` |
| Data assets and data tables | ReadDataAssetProperty, P/E DataAssetProperty, P/E DataAssetCreate, ReadDataTable, P/E DataTableRows | DataAssetToolset.Create, Diff; ObjectToolset.ListProperties, GetPropertySchema, GetProperties, SetProperties, ResetProperties; DataTableToolset (11): SearchRowStructs, ImportFile, Create, GetSchema, ListRows, GetRows, AddRows, RemoveRows, RenameRows, SetRows, Diff; CurveTableToolset; StringTableToolset; DataRegistryTools | Same job. Native stronger in coverage: table creation, import, diff, row rename, any object property. TurboMCP stronger for row edits: preview and an undo transaction. | `DataTableToolset.cpp` has no `FScopedTransaction` and no `Modify`; `AddRows` and `SetRows` rewrite the table from JSON; `SetRows` raises "Properties not found in schema". `ObjectToolset.SetProperties` calls `UToolsetLibrary::SetObjectProperties`, which opens a transaction (`ToolsetLibrary.cpp`) |
| Materials and instances | ReadMaterialLoad, ReadMaterialTrace, ReadMaterialBlocks, ReadMaterialLabels, ReadMaterialInstance, P/E MaterialBlocks, P/E MaterialLabelPromote, P/E MaterialTidy, EditMaterialInstanceSet | MaterialToolset (25): CreateMaterial, CreateFunction, AddExpression, ConnectExpressions, GetExpressions, GetPropertyInput, LayoutExpressions, DeleteUnusedExpressions, Recompile, GetStatistics, DiffMaterial; MaterialInstanceToolset (14): Create, ListParameters, Get and Set for scalar, vector, texture and static switch, SetParent, ClearParameters, Diff | Complementary: TurboMCP reads and cleans up, native authors. Same job: MaterialTidy and LayoutExpressions; EditMaterialInstanceSet and SetTextureParameter. Native stronger in instance coverage. | `MaterialToolset.cpp` `ModifyGraph` and `MaterialInstanceToolset.cpp` call `Modify()` and open no transaction |
| Structs and enums | P/E EnumAdd, StructNew, StructFields | UserDefinedEnumToolset (8); UserDefinedStructToolset (14) | Same job. TurboMCP stronger: one-call creation with names, preview, field type change. Native stronger: edits of an existing enum, struct flags and tooltips. The decisions of `native-overlap.md` rows 1 to 6 stay valid. | `UserDefinedEnumToolset.h` (`Create` makes an empty enum; `AddEnumerator` takes a display name); `UserDefinedStructToolset.h` (`Create` adds one bool) |
| Source control | ReadVcsState, P/E VcsCheckout | SourceControlHelpers (42): GetAssetSourceControlState, QueryStates, GetCheckedOutAssets, CheckOut, Add, changelist tools, ListAssetRevisions, QueryHistory, LoadAssetRevision, SubmitChanges, SubmitChangelist, Sync, Revert, Delete, branch tools | Same job for state and checkout. Native stronger: batch query, history, changelists. TurboMCP stronger: checkout preview and per-asset refusals. | `SourceControlHelpers.h` (`CheckOut`: "a file it refuses ... fails the call") |
| Assets | ReadAssetSearch, ReadAssetDescribe, ReadRefs, ReadRefsBatch, ReadAssetCost, ReadBulkExport, P/E AssetDuplicate, P/E AssetDelete | AssetToolset (24): FindAssets, Exists, GetAssetClass, GetAssetTags, metadata and user tags, GetReferencers, GetDependencies, Duplicate, Move, Delete, FixUpRedirectors, CreateFolder, ListFolders, ValidateAssets, LoadAsset; EditorAppToolset collections and selection; GameplayTagsToolset.FindReferencersByTag | Same job for search, describe, references, duplicate and delete. TurboMCP stronger: delete safety, batch references, disk cost, bulk export. Native stronger: move and rename, folders, redirectors, tags, validation. | `AssetToolset.cpp` `UAssetToolset::Delete` calls `UEditorAssetSubsystem::DeleteAsset`, which calls `ObjectTools::ForceDeleteObjects` (`Source/Editor/UnrealEd/Private/Subsystems/EditorAssetSubsystem.cpp`); `FindAssets` finds saved assets only |
| Capture and vision | LookCapture, LookToolset (LookWidgetPreview is in Widgets) | SceneCaptureToolset (14): Capture, CaptureGameViewport, CaptureEditorViewport, CaptureActiveEditorView, ListEditorViewports, viewport recording; EditorAppToolset.CaptureEditorImage, CaptureAssetImage, GetAssetThumbnails; SlateInspectorToolset.Screenshot; WidgetExecutorSubsystem.Screenshot | Same job for window and PIE images. Native stronger for scene modes, editor viewports and video. TurboMCP stronger for a framed Blueprint graph capture. | `Plugins/Experimental/Toolsets/SceneCaptureToolset/Source/SceneCaptureToolset/Internal/SceneCaptureToolset.h`; `EditorAppToolset.h` |
| Play session and input | ReadPlayCheck, ReadPlayFunction, P/E PlayInvoke, ReadPlayInputState, EditPlayInput, EditMenuActivate, ReadSlateText | EditorAppToolset.StartPIE, StopPIE, IsPIERunning; SlateInspectorToolset (30); WidgetExecutorSubsystem (24); WidgetFinderSubsystem (8); InputToolset.ApplyInput, IsInputApplied; CommonUIToolset (15); SlateDebuggerSubsystem (9); CheatsToolset.ListCheats, CallCheat | Same job for PIE start and stop, key input, button activation and text read. Native stronger for UI inspection and driving. TurboMCP stronger: a scoped PIE function call with preview, Enhanced Input context priorities. | `EditorAppToolset.h` (`StartPIE` waits for warmup, 30 s timeout); `SlateInspectorToolset.h`; `Plugins/Experimental/WidgetExecutor/Source/WidgetExecutor/Public/WESubsystem.h` |
| Console and logs | ReadEditorLog, P/E DiagnosticConsole | ConsoleSubsystem: SearchCVars, SearchConsoleCommands, GetCVarValue, SetCVarValue, RunConsoleCommand; LogSubsystem: GetLogEntries, GetLogCategories, GetVerbosity, SetVerbosity | Same job. Native stronger for discovery, other log files and verbosity. TurboMCP stronger: preview and a single-use confirmation for process-wide changes. | `ConsoleSubsystem.h` (`RunConsoleCommand` refuses `py`); `ConsoleSubsystem.cpp` hides the toolset from a restricted host, and only in Shipping builds |
| Trace and debugging | ReadTrace, EditTrace | RewindDebuggerToolset (12), RewindDebuggerVLogToolset (1), PerfToolset (11), AutomationTestToolset (7), LiveCodingToolset (3), UMGDebuggerSubsystem (6), SlateDebuggerSubsystem (9) | Complementary. TurboMCP traces Blueprint execution points. Native reads Rewind Debugger traces and profiler data. Neither side sets breakpoints. | `RewindDebuggerToolset.h`; no native tool name contains Breakpoint or Watch |
| Tool help and meta | ReadToolHelp, ReadToolSchema, ReadToolIndex, PreviewToolset, ReadStatus, ReadCallLog, ReadCallCost, EditCallLog, EditCallLogClear, ReadPureChecks | MCP meta-tools list_toolsets, describe_toolsets, describe_tools, call_tool; AgentSkillToolset (ListSkills, GetSkills, CreateSkill, UpdateSkill); AgentPluginToolset (2); PythonScriptingTools.read_me, search_symbols, get_symbol | Same job for the index and schemas. TurboMCP stronger: compact help, traps, call log and cost. Native stronger: Markdown skills from each plugin. | `ModelContextProtocolToolSearch.h`; `Plugins/Experimental/ToolsetRegistry/Source/ToolsetRegistry/Public/ToolsetRegistry/MarkdownAgentSkills.h` (key `/Skills/<PluginName>` for `<Plugin>/Skills/.../SKILL.md`) |

### Per-family counts

| Family | TurboMCP tools | Read, Look, Edit tools | Of these, same job as a native tool |
| --- | --- | --- | --- |
| Blueprint graph read | 9 | 9 | 3 |
| Blueprint graph edit | 54 | 27 | 13 |
| Node discovery | 5 | 3 | 2 |
| Variables and functions | 37 | 20 | 19 |
| Compile and save | 9 | 7 | 3 |
| Widgets | 24 | 16 | 8 |
| Data assets and data tables | 8 | 5 | 5 |
| Materials and instances | 12 | 9 | 3 |
| Structs and enums | 6 | 3 | 3 |
| Source control | 3 | 2 | 2 |
| Assets | 10 | 8 | 5 |
| Capture and vision | 2 | 2 | 2 |
| Play session and input | 8 | 7 | 4 |
| Console and logs | 3 | 2 | 2 |
| Trace and debugging | 2 | 2 | 0 |
| Tool help and meta | 10 | 9 | 3 |
| Total | 202 | 131 | 77 |

The 26 native toolsets with an overlap: BlueprintToolset, BlueprintDslToolset, WidgetBlueprintEditorSubsystem, ObjectToolset, DataAssetToolset, DataTableToolset, MaterialToolset, MaterialInstanceToolset, UserDefinedEnumToolset, UserDefinedStructToolset, SourceControlHelpers, AssetToolset, LevelToolset, UndoHistoryToolset, EditorAppToolset, SceneCaptureToolset, SlateInspectorToolset, WidgetExecutorSubsystem, WidgetFinderSubsystem, SlateDebuggerSubsystem, InputToolset, CommonUIToolset, CheatsToolset, WidgetStaticAnalysisToolset, ConsoleSubsystem, LogSubsystem.

## 3. Recommendations (proposals for the owner)

Each family has three parts:

- (a) TurboMCP tools to hide or retire, and what a user loses.
- (b) Native tools that the TurboMCP help or trap data should steer agents away from, with the reason and the supported way to hide them.
- (c) Gaps, and native areas where a pointer in the TurboMCP help is enough.

Two rules apply to all families. First, a hide on 5.9 must keep the tool on 5.8.4, because 5.8.4 has no C++ native twin. Second, no proposal patches engine files.

A native write tool skips all TurboMCP guards: the preview and confirmation step, the transaction guard, the recovery lock of `TurboMCPToolPolicy::RequireRecovery` and the call log. The help must say this once, in one place.

The MCP server opens no transaction around a tool call. `ObjectFunctionToolCall.cpp` calls `BeginCaptureStep` only when the host gives `FToolCallContext::CaptureBuffer`, and no file in `ModelContextProtocol` sets one. A native tool that calls `Modify()` but opens no transaction therefore leaves no undo entry for an MCP client. Section 5 lists this claim for a run.

### Blueprint graph read

- (a) Retire nothing. ReadGraphLoad and `BlueprintDslToolset.Read` do the same job, but all TurboMCP graph edits use the node ids of ReadGraphLoad. Decide after the comparison of change 7 in section 4.
- (b) Tell agents that the TurboMCP graph text and the native DSL are two formats. A TurboMCP node id is not a DSL reference, and a DSL revision is not a TurboMCP confirmation.
- (c) Point to `BlueprintToolset.DiffGraphs`, `BlueprintDslToolset.Diff` and `BlueprintDiffTools` for diffs. TurboMCP has no diff tool.

### Blueprint graph edit

- (a) Retire nothing now. Candidates after the comparison: P/E GraphConnect, P/E GraphRemove, EditGraphPositions and P/E NodePinGrowth. Their native twins (`ConnectPins`, `DisconnectPins`, `DeleteNode`, `SetNodePosition`, `AddNodePin`) open a transaction. A user loses the preview step and the TurboMCP node ids. GraphPatch can also do these edits, so the loss is small.
- (b) TurboMCP blocks `BlueprintToolset.SetPinValue` and `CompileBlueprint`. Check the reasons against the release:
  - `SetPinValue` opens a transaction in `BlueprintToolset.cpp`.
  - `CompileBlueprint` raises with the compiler errors (`BlueprintToolset.h`).
  - `BlueprintDslToolset.Write` and `Edit` can set pin defaults, and TurboMCP does not block them. The block is therefore partial.

  The owner can keep the block and also steer agents away from DSL `Write` on assets that TurboMCP edits. Alternatively, the owner can remove the block and add trap text. The supported hide is a registry block pattern, as `TurboMCPModule.cpp` does now.
- (c) Point to native node notes (`SetNodeNote`), timelines (`AddTimeline`), component bound events (`AddComponentBoundEvent`), `RemoveNodePin` and `RetargetNodeClass`. TurboMCP has no twin for these tools.

### Node discovery

- (a) Retire nothing. PreviewNodeType and PreviewNodePins return the forms that GraphAppend accepts.
- (b) None.
- (c) Point to `BlueprintDslToolset.Docs` and `Schema` only for DSL work.

### Variables and functions

- (a) Hide candidates on 5.9, when `BlueprintToolsets.BlueprintToolset` is registered:
  - P/E InterfaceAdd and P/E InterfaceRemove. `AddInterface` and `RemoveInterface` with `bPreserveFunctions` do the same job.
  - P/E FunctionFlags. `SetFunctionFlags` covers the same flags and more.
  - P/E LocalVariableAdd and P/E LocalVariableRename. `AddVariable` and `RenameVariable` take a `Graph` for a local variable.
  - P/E DispatcherAdd. `AddEventDispatcher` with `SetDispatcherSignature` does the job in two calls.

  A user loses the preview step and the TurboMCP result format. Keep VarsAdd (batch), VariableRemove (refuses a used member), VariableRename (fresh confirmation across assets), BlueprintReparent (preview of a risky change), CustomEventAdd (typed parameters, not checked on the native side) and MergeMembers (no native twin).
- (b) None. The native member tools open transactions.
- (c) Point to the native tools with no TurboMCP twin: `ChangeVariableType`, replication, category and tooltip setters, function parameter tools, `MoveVariableToParent`, `CreateMacroLibrary`, `AddEventGraph`.

### Compile and save

- (a) Retire nothing. TurboMCP is stronger in this family.
- (b) Steer agents away from these native tools:
  - `AssetToolset.ReloadAsset` discards unsaved changes with no confirmation (`EReloadPackagesInteractionMode::AssumePositive`). Use P/E AssetRevert.
  - `AssetToolset.SaveAsset` writes nothing when the package is not dirty, and still reports success. Use EditSave when a write must happen.
  - `UndoHistoryToolset` has no `AIAccessMode`, so its 4 read tools report `execute` and a host can ask for approval on each call.
- (c) Gap on both sides: a general undo and redo tool. `UndoHistoryToolset` only reads. EditAssetUndo undoes only the latest TurboMCP transaction of one Blueprint.

### Widgets

- (a) Retire nothing until a run exists. The [widget correction](ue59-safety-and-overlap-review.md#correction-of-2026-12-19-widget-tools-in-unreal-590) has the table for each widget tool. Hide candidates: EditWidgetRename, EditWidgetsAsVars, P/E WidgetAdd, P/E WidgetRemove. `RenameWidget` also updates animation, MVVM and event bindings. A user loses the preview and the TurboMCP read-back.
- (b) None from source. `WidgetBlueprintEditorSubsystem.cpp` has 18 `FScopedTransaction` uses, for example in `WrapWidgets`. `RemoveWidget`, `RenameWidget` and `CreateAndAddWidget` open none in their own body and call `FWidgetBlueprintEditorUtils`, so their undo over MCP needs a run. `ExportWidgetPreviewToPNG` writes a file, and `CaptureWidgetThumbnail` changes the asset. A restricted host hides `ToggleWidgetAsVariable` and `BindToEventProperty` (`GetToolsToHide_Implementation` in `WidgetBlueprintEditorSubsystem.cpp`).
- (c) Point to widget animations (17 tools), `MoveWidget`, `WrapWidgets`, the `ReplaceWidgetWith*` tools, named slots, UI components, `MVVMToolset`, `WidgetStaticAnalysisToolset` and `UMGDebuggerSubsystem`. TurboMCP covers none of these.

### Data assets and data tables

- (a) Retire nothing. A low-value candidate: P/E DataAssetCreate (`DataAssetToolset.Create`).
- (b) TurboMCP blocks `DataTableToolset.AddRows`, `SetRows` and `RenameRows`, but not `RemoveRows`. The release facts:
  - `DataTableToolset.cpp` opens no transaction and calls no `Modify()`.
  - `AddRows` and `SetRows` rewrite the whole table from JSON.
  - `SetRows` refuses unknown property names. A reason that says "unknown fields are skipped" is no longer true.

  Keep the block for the undo reason. Add `RemoveRows` to the block list or to the trap data, as the owner decides. `ObjectToolset.SetProperties` needs no warning: it opens a transaction. A project can limit it with `SetObjectPropertiesBlockedClasses` and `SetObjectPropertiesBlockedProperties`.
- (c) Point to the native diff tools (DataTable, DataAsset, CurveTable, StringTable), `DataTableToolset.Create` and `ImportFile`, `CurveTableToolset`, `StringTableToolset` and `DataRegistryTools`.

### Materials and instances

- (a) Candidate to retire after a run: EditMaterialInstanceSet. The native instance tools set scalar, vector, texture and static switch values, and can change the parent. A user loses one undo step for several textures and the TurboMCP checks. The native undo depends on the transaction question above.
- (b) Warn that native material writes leave no undo entry for an MCP client: they call `Modify()` and open no transaction. `MaterialToolset.DeleteUnusedExpressions` deletes every expression that no output uses. Hide nothing. The native tools are the only route to material authoring.
- (c) Gap on both sides: material authoring with a preview and an undo step.

### Structs and enums

- (a) Retire nothing. Keep the decisions of `native-overlap.md` rows 1 to 6.
- (b) None.
- (c) Point to the native enum edit tools (`AddEnumerator`, `RemoveEnumerator`, `MoveEnumerator`, `SetBitflags`) and the struct flag tools (`SetVariableSaveGame`, `SetVariableEditableOnInstance`).

### Source control

- (a) Hide candidates on 5.9: ReadVcsState and P/E VcsCheckout. `QueryStates`, `GetAssetSourceControlState` and `CheckOut` now do the same job (correction K3). A user loses the checkout preview, the per-asset refusal list and the provider capability report.
- (b) Steer agents away from the 9 native tools with access mode `Execute`: `SubmitChanges`, `SubmitChangelist`, `Revert`, `Delete`, `ResolveTheirs`, `SwitchBranch`, `MergeBranch`, `RestoreAsLatest` and `DeleteBranch`. These tools act on the depot or the workspace, and some cannot be undone. `SubmitChanges` submits every pending change and can start the Submit Tool. A project can hide them with an anchored pattern in `BlockedNames`, for example `/(^|\.)SourceControlHelpers\.(SubmitChanges|SubmitChangelist|Revert|Delete|ResolveTheirs|SwitchBranch|MergeBranch|RestoreAsLatest|DeleteBranch)$/`.
- (c) Point to changelists, `ListAssetRevisions`, `QueryHistory` and `LoadAssetRevision`.

### Assets

- (a) Retire nothing. TurboMCP delete safety is a real difference.
- (b) Steer agents away from `AssetToolset.Delete`:
  - It force-deletes through `ObjectTools::ForceDeleteObjects`, so it also deletes an asset that other assets reference.
  - On a folder, it deletes every asset under the folder.
  - It has no preview and no confirmation.

  Use P/E AssetDelete. The owner decides whether TurboMCP also blocks `AssetToolset.Delete`. The maintainer decision of 2026-12-01 makes TurboMCP an add-on, so a trap entry is the default proposal.
- (c) Gap on the TurboMCP side, filled by native tools: asset move and rename (`AssetToolset.Move`, `FixUpRedirectors`), folders, asset tags and `ValidateAssets`. A pointer is enough.

### Capture and vision

- (a) Retire nothing. LookCapture has a graph mode with no native twin.
- (b) None.
- (c) Point to `SceneCaptureToolset` for scene modes, editor viewports, game viewports and MP4 recording, and to `CaptureAssetImage` and `GetAssetThumbnails`.

### Play session and input

- (a) Hide candidate after a run: ReadSlateText (`SlateInspectorToolset.Snapshot`, `WidgetFinderSubsystem.Query`). Keep EditPlayInput and EditMenuActivate until a run compares them with `WidgetExecutorSubsystem` and `InputToolset`.
- (b) `SlateInspectorToolset.Click`, `Type`, `PressKey` and `FillForm` can act on the editor UI, not only on the game. Tell agents to target the PIE window. `WidgetExecutorSubsystem.CloseWindow` closes a window. In TurboMCP, ReadPlayCheck has access mode `Read` but starts PIE and runs project code (`TurboMCPToolsets.h`). On 5.9 a host can then approve the call with no question. See change 3 in section 4.
- (c) Point to `CommonUIToolset` (activatable tree, input routing, action bindings), `InputToolset.ApplyInput`, `SlateDebuggerSubsystem` (focus log), `UMGDebuggerSubsystem` (widget lifetime log) and `CheatsToolset`.

### Console and logs

- (a) Hide candidate on 5.9: ReadEditorLog. `LogSubsystem.GetLogEntries` reads the session log file with category and pattern filters, and can also read other log files. A user loses the bounded capture of the plugin session. Keep P/E DiagnosticConsole.
- (b) `ConsoleSubsystem.RunConsoleCommand` runs any exec command except `py` with no confirmation. Steer process-wide changes to P/E DiagnosticConsole. The engine hides the console toolset only from a restricted host in a Shipping build (`ConsoleSubsystem.cpp`), so an MCP client in the editor always sees it. A project can block the tool with `BlockedNames`.
- (c) Point to `SearchCVars`, `SearchConsoleCommands`, `SetVerbosity` and `PerfToolset`.

### Trace and debugging

- (a) Retire nothing. No native tool traces Blueprint execution points.
- (b) None.
- (c) Gap on both sides: Blueprint breakpoints, stepping and watch values. Point to `RewindDebuggerToolset`, `PerfToolset`, `AutomationTestToolset` and `LiveCodingToolset`.

### Tool help and meta

- (a) Candidates to retire:
  - ReadToolSchema. ReadToolHelp with `schema:<name>` gives the same schema, and `describe_tools` gives it on the engine side. A user loses one compact view.
  - ReadToolIndex. `list_toolsets` lists toolsets. A user loses the tool counts after the TurboMCP policy.
- (b) Steer agents away from `describe_toolsets` on a TurboMCP toolset. The answer for the Edit toolset is about 130000 characters (`docs/user/tools.md`). ReadToolHelp is the route. Also re-key the trap data (change 1).
- (c) Use the 5.9 skill mechanism for TurboMCP guidance (change 2).

### Native areas with no TurboMCP route

A one-line pointer in the TurboMCP help is enough for each area. TurboMCP must not add tools for these areas.

| Area | Native toolsets (tools) |
| --- | --- |
| Animation | AnimBlueprintDslToolset (5), ControlRigTools (44), IKRig toolsets (255), ControlRigSequencerEditorLibrary (238), SequencerAnimToolsEditorLibrary (29), widget animations in WidgetBlueprintEditorSubsystem (17) |
| Sequencer | LevelSequenceEditor (181), SequencerScripting (200), SequencerDirectorToolset (4), TemplateSequence (2), SequenceValidator (2) |
| UI beyond the widget tree | MVVMToolset (36), WidgetStaticAnalysisToolset (5), CommonUIToolset (15), UMGDebuggerSubsystem (6), SlateInspectorToolset (30), WidgetExecutorSubsystem (24), WidgetFinderSubsystem (8), SlateDebuggerSubsystem (9) |
| Input | InputToolset (2), CommonUIToolset input routing |
| Gameplay systems | GameplayTagsToolset (11), GASToolsets (14), StateTreeToolset (49), AIModuleToolset (39), BlackboardEditingSubsystem (35), GameFeaturesToolset (14), WorldConditionTools (2), ConversationTools (7) |
| Effects and procedural content | NiagaraToolsets (57), PCGToolset (33), PCGEditorSubsystem (42), MetaSoundToolset (44), TextureGraphTools (18), Dataflow (70), DeformerGraph (62), Mutable (78) |
| World and assets | ActorToolset (22), LevelToolset (37), StaticMeshToolset (22), SkeletalMeshToolset (22), SkeletalMeshEditorSubsystem (40), TextureToolset (4), PhysicsAssetToolset (17), NavMeshToolset (21), ChaosClothAssetToolset (7) |
| Project and engine | PluginToolset (24), ConfigSettingsToolset (12), LiveCodingToolset (3), AutomationTestToolset (7), PerfToolset (11), RewindDebuggerToolset (13) |
| Code and files | PythonScriptingTools (4), FileSystemToolset (9), ShellToolset (3). These tools skip all TurboMCP guards (decision S3 of the safety review). |
| Agent support | AgentSkillToolset (4), AgentPluginToolset (2) |

## 4. First 10 changes

Ordered by value. Each change is a proposal.

| # | Change | Cost | Risk |
| --- | --- | --- | --- |
| 1 | Re-key `Plugins/TurboMCP/Content/Traps/EngineToolTraps.json` for 5.9. Add the PascalCase native names next to the 5.8 keys, for example `ConnectPins` and `SetPinValue`, and add `describe_toolsets` and `describe_tools`. `FTurboMCPTraps::Find` (`TurboMCPTraps.cpp`) matches the exact name, so 20 of the 23 entries reach no 5.9 tool now. Add trap text for the tools of section 3 (b): `AssetToolset.Delete`, `ReloadAsset`, `SaveAsset`, the data table writes, the material writes, the `Execute` source control tools, `RunConsoleCommand` and the Slate input tools. | Small | Low. Data only. A short bare name such as `Delete` can collide between toolsets, so the file needs a key that includes the toolset name. |
| 2 | Ship a routing skill as `Plugins/TurboMCP/Skills/<name>/SKILL.md`. On 5.9, `AgentSkillToolset.ListSkills` lists it as `/Skills/TurboMCP/...` (`MarkdownAgentSkills.h`). Content: one line per family of section 2 (which TurboMCP tool, which native tool), the native areas table and the guard rule. | Small | Low. 5.8.4 ignores the folder. The package script must copy the folder. Check `Tools/package-plugin.ps1`. |
| 3 | Change the access mode of `ReadTurboMCPPlayCheck` from `Read` to `Execute`. The tool starts PIE and runs project code. | Small | Low. Hosts can ask for approval more often. The tool keeps its Read name. |
| 4 | Review the 5 native block patterns of `TurboMCPModule.cpp` against the release: `SetPinValue` is now transactional, DSL `Write` is not blocked, `RemoveRows` is not blocked, `AssetToolset.Delete` force-deletes. Record each decision as block or trap. | Small | Medium. A block hides a native feature. No block lets a force delete through. |
| 5 | Correct the audit data for the release: corrections K1 to K8, the `epic_5_9` notes of the 9 `partial-native-tools-found` rows in `docs/audit/tool-routing.json` (the source control notes are wrong), and `native-overlap.md` rows 7, 9, 10, 11 and 12. | Small | None |
| 6 | Fill `epic_5_9.equivalent_tools` in `tool-routing.json` for the 120 tools of section 2, with the status `source-mapped`, not `verified`. | Medium | Low. `Tools/validate-repo.py` reads the file. Keep its schema. |
| 7 | Run a 5.9 comparison on the fixtures: `BlueprintDslToolset.Read`, `Write` and `Edit` against ReadGraphLoad, GraphPatch and GraphAppend, and `ArrangeGraphLayered` against GraphTidy (measured with LookLayoutReport). Measure the answer size, the failure behavior and the undo entries. This run decides the largest overlap. | Large | None. Test only. |
| 8 | Add an engine-aware default to `TurboMCPToolPolicy`. On 5.9, when the native toolset is registered, a short list of duplicates starts disabled. `ToolOverrides` can enable each one again. First list: P/E InterfaceAdd, P/E InterfaceRemove, P/E FunctionFlags, ReadToolSchema. | Medium | Medium. Users lose the preview of these edits. The behavior differs between engines, so tests must run on both engines. |
| 9 | Add one section "Native toolsets on Unreal 5.9" to the ReadToolHelp index and to `docs/user/tools.md`. Give one line per native-only area and the rule that native tools skip the TurboMCP guards. | Small | Low |
| 10 | Document an opt-in project recipe in `docs/user`: a `DefaultGame.ini` section `[/Script/ToolsetRegistry.ToolsetRegistrySettings]` with anchored `+BlockedNames=` patterns for the `Execute` source control tools, `ShellToolset` and the FileSystemToolset write tools. | Small | Low. A substring pattern can match too much. The recipe must use anchored `/regex/` patterns, as TurboMCP does. A non-empty `AllowedNames` hides TurboMCP, so the recipe must warn against it. |

## Implementation status of 2026-12-19

The integrator approved the changes that need no owner decision. They are on branch `docs/v2-ue59-overlap`, one commit per change. No build and no editor run tested them.

| Change | State | Commit |
| --- | --- | --- |
| 1 Re-key the trap data | Done. 62 entries keyed by bare name or `<Toolset class>.<Tool>`; `FTurboMCPTraps::FindForTool` tries the full, class and bare keys. Test: `Tools/test-engine-tool-traps.py`. The 5.9.0 registry and `SetObjectProperties` refuse unknown struct keys, so no trap claims a silent skip. | `714273c6` |
| 2 Routing skill | Done: `Plugins/TurboMCP/Skills/native-routing/SKILL.md` and its notice. The package does not copy the folder yet: add `Plugins/TurboMCP/Config/FilterPlugin.ini` with `[FilterPlugin]` and `/Skills/...`, or copy it in the binary package script. | `8e731f98`, `20dd46b8` |
| 3 `ReadTurboMCPPlayCheck` access mode | Done: `Execute`. | `982e76c4` |
| 4 Native block patterns | Checked, no change. See the decision table below. | none |
| 5 Correct the audit data | Done for `native-overlap.md` and the source control rows of `tool-routing.json`. | `bc6ed9a4` |
| 6 Fill `epic_5_9` | Done: 105 rows `source-mapped`, 15 mapped rows keep `partial-native-tools-found`. `Tools/validate-repo.py` checks the status. Test: `Tools/test-tool-routing.py`. | `af33b5ef` |
| 7 Runtime comparison | Open. Needs a 5.9 editor. | none |
| 8 Duplicates disabled by default | Owner decision. See the decision table below. | none |
| 9 Native toolsets in the help | Done in `ReadTurboMCPToolHelp` and `docs/user/tools.md`. | `3e3e2214` |
| 10 Project recipe | Done: [Hide native tools in a project](../user/native-tool-blocking.md). | `1916bc33` |

The summary counts at the top of this record describe the state before these changes. For example, the trap data now reaches the 5.9.0 names.

## Owner decisions

### Native block patterns

`RegisterToolsets` in `TurboMCPModule.cpp` installs five block patterns. The check against the 5.9.0 source found no broken name:

- `/(^|\.)DataTableToolset\.(AddRows|SetRows|RenameRows)$/` and `/(^|\.)BlueprintToolset\.(SetPinValue|CompileBlueprint)$/` match the 5.9.0 full names, for example `EditorToolset.DataTableToolset.SetRows` and `BlueprintToolsets.BlueprintToolset.SetPinValue`.
- The three 5.8 patterns (`DataTableTools`, `BlueprintTools`, `ProgrammaticToolset`) match no 5.9.0 tool. They stay for the retained 5.8 code path. Their removal belongs to the 5.8 debt item of `technical-debt.md`.

The candidates below change policy, so this record proposes them and changes no code.

| Candidate | What a user gains | What a user loses |
| --- | --- | --- |
| Block `AssetToolset.Delete` | No force delete over MCP. Agents must use Preview and Edit `AssetDelete`, which refuse referenced, dirty, open and read-only assets. | Folder deletes and deletes of referenced assets over MCP. The editor UI stays the route for them. The trap already warns, so the block adds enforcement only. |
| Block `DataTableToolset.RemoveRows` | All four native row writes are blocked alike. Every row removal goes through Preview and Edit `DataTableRows`, with one undo step. | Almost nothing: `EditTurboMCPDataTableRows` also removes rows. |
| Block `BlueprintDslToolset.Write` and `Edit` | Every Blueprint graph write goes through the TurboMCP guards. The `SetPinValue` block stops being partial, because DSL writes can also set pin defaults. | The native transactional write of a whole graph document, and the DSL authoring forms that TurboMCP does not have, for example timelines. Agents that know the DSL lose their main route. |
| Allow `BlueprintDslToolset.Write` and `Edit` (current state) | Native graph authoring stays available. The trap and the skill steer agents to `GraphPatch` first. | The `SetPinValue` block stays partial. |
| Unblock `BlueprintToolset.SetPinValue` | Native graph workflows (`CreateNode`, `ConnectPins`, `SetPinValue`) work end to end. The 5.9.0 tool opens a transaction. | Agents can skip the read-back of `EditTurboMCPPinDefault`, and the TurboMCP recovery lock does not apply. |
| Unblock `BlueprintToolset.CompileBlueprint` | The native compile raises with the compiler errors, so a native workflow can compile without TurboMCP. | Agents can skip `EditTurboMCPCompile`, which compiles up to 25 assets and reports diagnostics without a raise. |

### TurboMCP duplicates disabled by default on 5.9

The mechanism would be a 5.9 default in `TurboMCPToolPolicy`: a tool starts disabled when its native twin is registered, and `ToolOverrides` enables it again. This record proposes the list and changes no code.

| TurboMCP tools | Native twin | What a user gains | What a user loses |
| --- | --- | --- | --- |
| Preview and Edit `InterfaceAdd`, `InterfaceRemove` | `BlueprintToolset.AddInterface`, `RemoveInterface` (`bPreserveFunctions`) | 4 fewer tools in discovery | The preview step and the TurboMCP result format |
| Preview and Edit `FunctionFlags` | `BlueprintToolset.SetFunctionFlags` | 2 fewer tools; the native tool covers more flags | The preview step |
| Preview and Edit `LocalVariableAdd`, `LocalVariableRename` | `BlueprintToolset.AddVariable`, `RenameVariable` with `Graph` | 4 fewer tools | The preview step; the rename limit to exact local getters and setters |
| Preview and Edit `DispatcherAdd` | `BlueprintToolset.AddEventDispatcher`, `SetDispatcherSignature` | 2 fewer tools | One-call creation with parameters, and the preview |
| `ReadTurboMCPToolSchema` | `ReadTurboMCPToolHelp` with `schema:<name>`, `describe_tools` | 1 fewer tool, no duplicate help route | One compact schema view |
| `ReadTurboMCPToolIndex` | `list_toolsets` | 1 fewer tool | Tool counts after the TurboMCP policy |
| `ReadTurboMCPVcsState`, Preview and Edit `VcsCheckout` | `SourceControlHelpers.QueryStates`, `CheckOut` | 3 fewer tools | The checkout preview, the per-asset refusal rows and the provider capability report |
| `ReadTurboMCPEditorLog` | `LogSubsystem.GetLogEntries` | 1 fewer tool; filters and other log files | The bounded capture of the plugin session |
| `ReadTurboMCPSlateText` | `SlateInspectorToolset.Snapshot`, `WidgetFinderSubsystem.Query` | 1 fewer tool | Text and ancestor visibility in one call with no wait |
| `EditTurboMCPMaterialInstanceSet` | `MaterialInstanceToolset.SetTextureParameter` and the other setters | 1 fewer tool; more parameter types | One undo step for several textures. The native setters leave no undo entry over MCP. |

## 5. Limits

These points need a run in the 5.9 editor. Source reading alone cannot settle them.

1. Registration and visibility. The load status comes from plugin descriptors and dependencies, not from a running editor. Run `list_toolsets` on a clean 5.9 editor and compare with the 122 toolsets of section 1. A project can enable or disable more plugins.
2. CommonUIToolset (K6). The source contradicts itself. The running editor decides.
3. Counts. The scan is a pattern match. It can miss tools behind macros or `#if` blocks, and it counts Python tools by decorator, not by registration. Dynamic toolsets are not counted.
4. Undo. The undo claims come from the toolset files and from the MCP call path. A helper below a toolset can open its own transaction, for example in the struct and enum editor utilities or in `FWidgetBlueprintEditorUtils`. After each native write over MCP, call `UndoHistoryToolset.GetRecentTransactions` to confirm. Measured for the data tables on 2026-12-19 (engine `3eff67728f3a`, plugin `d998e79a`, run `59eee8a3`): `DataTableToolset.RemoveRows` over MCP removed a row and left no undo entry. The newest transaction stayed the TurboMCP row write before it. `Tools/test-native-datatable-undo.py` repeats the check. AddRows, SetRows and RenameRows are blocked in the test editor and did not run; they share the source facts of RemoveRows (no transaction, no `Modify()`).
5. Force delete. Confirm on a fixture that `AssetToolset.Delete` deletes a referenced asset, and look at the referencers afterwards.
6. Same-job judgments. They come from doc comments and selected function bodies, not from side-by-side runs. Schemas, argument forms and error texts can differ. Change 7 is the test for the largest family.
7. Permission providers. No source in the clone registers an `IToolsetPermissionProvider` for MCP. A closed host can register one and hide more tools.
8. Plugin disable. The effect of a disabled toolset plugin in a project while `AllToolsets` stays enabled is not known.
9. Engine clone. The clone head equals the `5.9.0-release` tag, and built binaries exist. This audit did not check the clone for local changes.
