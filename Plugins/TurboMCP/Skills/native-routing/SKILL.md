---
name: turbomcp-native-routing
description: Choose between TurboMCP tools and the native Unreal 5.9 toolsets for Blueprint, widget, asset, data, material, play and diagnostic work.
---

# TurboMCP and the native toolsets

TurboMCP adds four toolsets: `TurboMCP.TurboMCPReadToolset`, `LookToolset`, `PreviewToolset` and `EditToolset`. The native Unreal 5.9 toolsets stay available next to them. This skill says which side to use. It applies only when `list_toolsets` shows the TurboMCP toolsets.

## The rule

1. Use a TurboMCP tool when one does the job. A TurboMCP edit has a Preview twin, a confirmation, a transaction guard, a recovery lock and a call record.
2. A native tool skips all of these guards. Use a native tool for a job that TurboMCP does not do, or when the user asks for it.
3. Do not mix the two graph formats. A TurboMCP node id is not a native DSL reference, and a DSL revision is not a TurboMCP confirmation.
4. Before you call a native tool, read its traps with `ReadTurboMCPToolHelp` (toolset name and tool name).

## Use TurboMCP first

| Job | TurboMCP tools | Native tools to avoid for this job |
| --- | --- | --- |
| Read or patch a Blueprint graph | `ReadTurboMCPGraphLoad`, Preview and Edit `GraphPatch`, `GraphAppend` | `BlueprintDslToolset.Write`, `Edit` |
| Refactor or lay out a graph | Preview and Edit `GraphRepoint`, `GraphSwapCall`, `GraphTidy`, `GraphKnots`, `GraphDead` | `BlueprintToolset.ArrangeGraphLayered` |
| Pin default, compile | `EditTurboMCPPinDefault`, `EditTurboMCPCompile` | `BlueprintToolset.SetPinValue`, `CompileBlueprint` |
| Delete, revert, save an asset | Preview and Edit `AssetDelete`, `AssetRevert`; `EditTurboMCPSave`, `ReadTurboMCPDirtyList` | `AssetToolset.Delete` (force delete), `ReloadAsset`, `SaveAsset` |
| Find an asset, list its referencers | `ReadTurboMCPAssetSearch`, `ReadTurboMCPRefs`, `ReadTurboMCPRefsBatch` | `AssetToolset.FindAssets` (substring, no wildcard, saved assets only), `GetReferencers` (full path only) |
| Data table rows | Preview and Edit `DataTableRows` | `DataTableToolset.AddRows`, `SetRows`, `RemoveRows` (no undo entry) |
| Widget properties and bindings | `ReadTurboMCPWidgetProperty`, Preview and Edit `WidgetProperty`, `WidgetRetarget`, `WidgetSubtreeCopy` | none |
| Process-wide console change | Preview and Edit `DiagnosticConsole` | `ConsoleSubsystem.RunConsoleCommand` |

## Use a native toolset

| Area | Native toolsets |
| --- | --- |
| Widget move, wrap, replace, animations | `WidgetBlueprintEditorSubsystem` |
| View models, widget analysis | `MVVMToolset`, `WidgetStaticAnalysisToolset` |
| UI state and input | `CommonUIToolset`, `InputToolset`, `SlateInspectorToolset`, `WidgetFinderSubsystem`, `SlateDebuggerSubsystem` |
| Animation and Sequencer | `AnimBlueprintDslToolset`, IK Rig toolsets, `LevelSequenceEditorSubsystem`, SequencerScripting libraries |
| Gameplay systems | `GameplayTagsToolset`, `GASToolsets`, `StateTreeToolset`, `AIModuleToolset`, `GameFeaturesToolset` |
| Effects and procedural content | `NiagaraToolsets`, `PCGToolset`, `MetaSoundToolset`, `TextureGraphTools` |
| Material authoring | `MaterialToolset`, `MaterialInstanceToolset` (no undo entry over MCP) |
| Levels, actors, meshes | `LevelToolset`, `ActorToolset`, `StaticMeshToolset`, `SkeletalMeshToolset` |
| Asset move, folders, tags | `AssetToolset.Move`, `FixUpRedirectors`, `CreateFolder` |
| Source control history and changelists | `SourceControlHelpers` (never submit, sync or revert unless the user asks) |
| Logs, console variables, performance | `LogSubsystem`, `ConsoleSubsystem.SearchCVars`, `PerfToolset` |
| Scene and viewport images | `SceneCaptureToolset` |
| Plugins, settings, tests, Live Coding | `PluginToolset`, `ConfigSettingsToolset`, `AutomationTestToolset`, `LiveCodingToolset` |
