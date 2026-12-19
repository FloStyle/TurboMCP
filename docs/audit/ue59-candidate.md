# Unreal 5.9 candidate branch

[Unreal 5.9 planning](../engine-compatibility.md)

Branch: `codex/ue59-preparation`. Target until 2026-12-18: tag `5.9.0-preview-2`. Since 2026-12-19, `engine.lock.json` pins the 5.9.0 release (tag `5.9.0-release`, commit `3eff67728f3a`), the only supported engine of 2.0.0. See [2.0.0 release](../release-2.0.0.md). This branch joins the 5.9 pull request branches, so that one build and one test session cover all of them.

## Contents

| Branch | Pull request | Items |
| --- | --- | --- |
| `fix/ue59-phase1-compat` | [#55](https://github.com/FloStyle/TurboMCP/pull/55) | C1, C8, C9 |
| `feat/ue59-access-mode` | [#54](https://github.com/FloStyle/TurboMCP/pull/54) | B1 |
| `feat/ue59-adapters` | None yet | C2, C4, C5, B2, B3, the B5 filters, the S1 capture guard, the S7 fix and the 5.9 compile fixes |
| `docs/ue59-preview2-comparison` | [#53](https://github.com/FloStyle/TurboMCP/pull/53) | The audit and the work plan |

These changes are only on this branch:

- The test project marks `UMGToolSet` as optional. 5.9 removes that plugin. If a project enables a plugin that UnrealBuildTool cannot find, the build stops. 5.8.4 still loads the plugin for `Tools/make-test-widget.py`.

## Build

The build compiles the editor target of the test project, not the full engine editor. This target needs only some engine modules and the plugins that the test project enables.

```
Engine/Build/BatchFiles/Build.bat TurboMCPTestEditor Win64 Development -Project=<worktree>/TestProject/TurboMCPTest.uproject -WaitMutex -MaxParallelActions=8
```

| Date | Result |
| --- | --- |
| 2026-12-02 | First run stopped before the compile: the test project enabled `UMGToolSet`. Fixed on this branch. |
| 2026-12-02 | Second run compiled the engine modules. TurboMCP had two errors. `IAnalyticsProviderET` has a new pure virtual, `AddOrUpdateDefaultValue`. A `%d` format in `TurboMCPCaptureSelector.cpp` got an int64 value, and 5.9 checks formats at compile time. Fixed on `feat/ue59-adapters`. |
| 2026-12-02 | Third run succeeded. TurboMCP compiles and links. |

The third run shows 106 deprecation warnings (C4996) in 18 TurboMCP files. All of them name `FWidgetBlueprintOperationUtils`, which 5.9 replaces with `UWidgetBlueprintEditorSubsystem`. The plugin has no other compiler warnings on 5.9. Since 2026-12-03, `Public/TurboMCPWidgetOps.h` calls the subsystem on 5.9, and the build has no deprecation warnings.

## Runtime tests on 5.9

Since 2026-12-03, `python Tools/execute-tests.py --engine-target compatibility` builds and runs engine suites on the 5.9 engine. See [Tests on the 5.9 engine](../engine-compatibility.md#tests-on-the-59-engine).

This machine needs these settings for the runs:

- `UE-CmdLineArgs=-DDC=(ProjectPak,EnginePak,Local(DeprecationWarning=false))`. Without it, the 5.9 editor tries to replace the shared Zen server install that the 5.8.4 engine uses. If that replacement fails, the editor stops. With it, the 5.9 editor keeps its derived data in the worktree (`UE-LocalDataCachePath`).
- The 5.9 engine needs `ShaderCompileWorker`, built with `Build.bat ShaderCompileWorker Win64 Development`.
- The test project needs the per-user setting `bEnableTurboMCP=True` in its ignored `Saved/Config` folder, as on 5.8.4.

| Suite | Result on 5.9 (2026-12-04) | Result on 5.8.4 |
| --- | --- | --- |
| test-edit-readiness | Pass | Pass |
| test-graph-append | Pass. An object reference write works, so the manifest entry of the recorder wrapper works. | Pass |
| test-call-log-sink | Pass | Pass |
| test-datatable-rows | Pass | Pass |
| test-widget-tree | Pass | Pass |
| test-tool-controls | Pass after the `describe_toolsets` fix | Pass |
| test-batch-rollback | Pass | Not run |
| test-blueprint-reference-default | Pass | Not run |
| test-agent-help | Pass after the tool index lists TurboMCP toolsets first. Before, the many 5.9 engine toolsets filled the index budget. | Pass |
| test-save-undo-workflow | Fail before the test body: the fixture admission refuses. The helper that the 5.9 editor starts does not see the live suite runner process in its process list, so the ancestor check fails. The save and undo code does not run. | Pass |
| test-widget-roundtrip | Fail after test-capture-asset: an access violation (address 0x28) | Pass when it runs alone. After test-capture-asset it fails with the same access violation. |
| test-capture-asset | Fail: the same text checks as on 5.8.4, plus one or two captures that a running slow task refused | Fail: 7 checks, test drift on main |
| test-panel | Fail: 1 check | Fail: the same check, a test defect on main |
| test-capture | Fail: 6 checks | Fail: the same checks, test drift on main |

The 5.9 MCP server renames the meta-tool `describe_toolset` to `describe_toolsets` (a `toolset_names` list and `include_schemas`), and adds `describe_tools`. The audit did not list this. `Tools/tmcp.py` and the plugin help now use the meta-tool that the server offers.

## Results on 5.9.0-release (2026-12-19)

Engine: `C:\Dev\UE_5.9`, commit `3eff67728f3a`. All runs used `python Tools/execute-tests.py --profile engine --suites <suites> --execute`: build, then one runner-owned rendering editor. The first run used `--engine-target compatibility`; the later runs use the 5.9.0 pin. Each build had zero errors and zero compiler warnings.

| Run | Candidate commit | Suites |
| --- | --- | --- |
| `2f441cf2` | `ba3729bc` | 30: the 5.9 table above and the suites of the merged work |
| `d71973c0` | `23d1eb63` | 34: failures of the first run, changed native tests, capture and widget suites |
| `2c9c4e26` | `e7d7a57c` | 21: failures of the second run after the fixes |
| `efb0881b` | `fa9a863d` | 13: checks after the fixes |
| `b9c8d5b0` | `f2ac31a6` | 3: final checks |

This machine had no PowerShell 7. The runs put a copy of Windows PowerShell 5.1, named `pwsh.exe`, first on `PATH`. Two Windows PowerShell 5.1 defects in the runner are fixed (`66ff4e90`): the project path default of `Tools/start-editor.ps1`, and the exit code of a suite child in `Tools/run-suites.ps1`.

| Suite | Result | Notes |
| --- | --- | --- |
| test-edit-readiness | Pass | |
| test-call-log-sink | Pass | Also runs `TurboMCP.Refusal.Codes`, `TurboMCP.Result.*` and `TurboMCP.Telemetry.*`. The aggregation test fixture marked a hash-named engine call resolved (fixed). |
| test-datatable-rows | Pass | |
| test-widget-tree | Pass | |
| test-tool-controls | Pass | Includes `TurboMCP.Discovery.PlaySessionReads`. The tool controls test copied its fixture policy into the live settings through `SaveConfig` (fixed). |
| test-batch-rollback | Pass | Also runs `TurboMCP.Mutation.CoordinatorStateMachine`. Its revert probe was a bare `UBlueprint`, and the undo crashed the editor in `FixSubObjectReferencesPostUndoRedo` (fixed). |
| test-blueprint-reference-default | Pass | |
| test-agent-help | Pass | The names page reserve is now the real footer length, so the edit toolset fits one page again. |
| test-save-undo-workflow | Pass | The fixture admission passes on 5.9.0: the editor ancestry reaches the execution owner. |
| test-trace | Pass (`efb0881b`) | Also runs `TurboMCP.Trace.SubscriptionLifecycle` (pass). The suite armed an unused `ReceiveActorBeginOverlap` event with no exec chain, which the reader now lists first (fixed). |
| test-play-check | Pass | Also runs `TurboMCP.Diagnostics.PlayCheckShutdown` and `TurboMCP.Workflow.PlayCheckWindow`. |
| test-compile-ensure | Pass | Also runs `TurboMCP.Diagnostics.CompileLogCapture`. Uses the 5.9.0 tools `Engine.LogSubsystem.GetLogEntries` and `EditorToolset.AssetToolset.Exists`. |
| test-editor-log | Pass | Also runs `TurboMCP.Diagnostics.LogCapture`. |
| test-diagnostic-console | Pass | |
| test-asset-recovery | Pass | One fail in the first run: `TurboMCP.DataAsset.SavedRecovery` forces a garbage collection, and the 5.9.0 engine raised an ensure for the play-in-editor map world of an earlier play check (`LandscapeSubsystem` destroyed while initialized). Order-dependent engine behaviour. |
| test-material-instance-quality | Pass | |
| test-struct-quality | Pass | |
| test-graph-dead | Pass | |
| test-widget-binding-workflow | Pass | |
| test-datatable | Pass | Test drift from main fixed. |
| test-datatable-quality | Pass | Also runs `TurboMCP.DataTable.CompositeRefresh`. |
| test-widget-add-slot | Pass | Also runs `TurboMCP.PropertyValues.ClassDefaultsAndWidgets` and `TurboMCP.PropertyValues.FixedArrayField`. |
| test-variable-dispatcher-refusal | Pass | |
| test-blueprint-create | Pass | |
| test-node-reader-output | Pass | |
| test-node-search-json | Environment fail | Also runs `TurboMCP.Read.NodeFindScopeAndPhrase`, `TurboMCP.NodeId.SharedIdentityRule` and `TurboMCP.GraphAppend.BoundEventAndDispatcherIds`. The first three pass. The bound event test fails only on `socket_send_failure` (see open items). The node find test failed once in a fresh editor on the load compile errors of shared fixtures that are broken on purpose (fixed). |
| test-member-rename | Pass | Also runs `TurboMCP.Function.RenameRollback`. The fixture delegate had no linked output, and the engine cleared its function name (fixed). |
| test-data-asset-tools | Pass | |
| test-tool-text-inventory | Pass | The compact help of `LookTurboMCPCapture` now states its effects. |
| test-override-workflow, test-override-remove-workflow | Pass | |
| test-material-tidy | Pass | The suite sent a parameter that `ReadTurboMCPMaterialTrace` does not have, and 5.9.0 refuses an unknown parameter (fixed). |
| test-panel-history, test-widget-append-acceptance, test-widget-inventory, test-widget-navigation-read, test-widget-retarget, test-widget-preview, test-variable-flags | Pass | |
| test-widget-variable-workflow | Pass | A fixture table of the widget inventory test had no row struct. Its garbage collection logged an engine error into the next test (fixed). |
| test-widget-persistence | Blocked | `native admission seam not implemented`, as before. |
| test-widget-roundtrip | Pass | Also after test-capture-asset: the asset editor capture closes the editors that it opened, and the access violation is gone. |
| test-graph-append | Environment fail | All checks pass except the reports of the native tests that hold the game thread for more than about 10 s. Each one has the one error `LogHttpConnection: socket_send_failure`. See open items. |
| test-vision-workflow | Fail | `TurboMCP.Workflow.Vision`: append refuses `Struct\|Make\|<struct>` and `Struct\|Break\|<struct>` for a user struct made in the test, and a `Variable\|...\|Get\|SyntaxValue` getter for a member variable added in the test: no supported creation ID in this graph matches. Not analysed. |
| test-capture-asset | Fail: 7 checks | Test drift on main, as before. No busy-task refusal in these runs. |
| test-capture | Fail: 6 checks | Test drift on main, as before. |
| test-panel | Fail: 1 check | Test defect on main, as before. |

Engine facts read from the 5.9.0 editor over MCP:

- The editor serves 167 toolsets, the four TurboMCP toolsets included. It registers `CommonUIToolset.CommonUIToolset`, `UMGEditor.WidgetBlueprintEditorSubsystem` and `UMGEditor.UMGDebuggerSubsystem`.
- `UMGEditor.WidgetBlueprintEditorSubsystem` lists `CreateWidgetBlueprint` (`folderPath`, `assetName`, `parentClass`), `CreateAndAddWidget` (`widgetBlueprint`, `widgetClass`, `widgetDisplayName`, `parentWidget`, `childIndex`), `GetWidgets` (`widgetBlueprint`) and `ToggleWidgetAsVariable` (`widgetBlueprint`, `widget`, `bIsVariable`, `bMarkBlueprintModified`). The live schemas match the inputs of `Tools/make-test-widget.py`. The runner accepts only catalogued suites, so the script itself did not run.
- `ToolsetRegistry.AgentSkillToolset.ListSkills` lists `/Skills/TurboMCP/native-routing`.
- With the default settings, the log states `TurboMCP telemetry is off`, and the editor log has no TurboMCP telemetry event.
- On 5.9.0 the automation message filter lowers a line that a test declares expected to `Verbose` before `GLog` sees it. A test that checks a log device must keep its fixture category out of the test result instead (`GetSuppressedLogCategories`).
- `UK2Node_CreateDelegate` clears its function name when it is validated with an unlinked output pin.
- The `UMGEditor` compiler raises an ensure for a widget without a variable GUID on every compile that is not a load.
- An asset editor capture can make the 5.9.0 editor write `TestProject/Config/DefaultEditor.ini` (shared preview scene profiles). The runner then reports that candidate files changed. The file was deleted after the run.

## Open items

- Closed on 2026-12-19: the fixture admission on 5.9. test-save-undo-workflow passes on 5.9.0 in three runs. The earlier refusal did not occur again; the run of 2026-12-04 did not record the walked chain.
- Closed on 2026-12-19: the access violation of test-widget-roundtrip after test-capture-asset.
- The Windows prompt about an unverified publisher of `UnrealEditor.exe` did not appear in the runs of 2026-12-19.
- Environment: other Claude sessions on this machine run `UnrealMCPProxy.py` processes that poll `127.0.0.1:8000` with short timeouts. While a native test holds the game thread, their requests time out. When the game thread runs again, the engine HTTP server fails to send the late answers and logs `socket_send_failure` errors, and the automation framework reports them as errors of the running test. Run the engine suites with no other MCP client on port 8000.
- test-vision-workflow: the creation IDs of a user struct and of a new member variable, made in the same test, are not found on 5.9.0.
- The test drift of test-capture-asset, test-capture and test-panel needs fixes on main.
- S7: `TurboMCPCallRecorder.cpp` now resolves the toolset class by its path on each wrap (`f19a08fd`). No Live Coding reload of a TurboMCP toolset class has run, so this is not verified at run time.
- PowerShell 7 is not installed on this machine. `python Tools/validate.py` fails eight entries for that reason or for the 8.3 short name of the temporary folder (`test-public-source-safety`).
- `python Tools/make-test-widget.py` has not run on 5.9.0: it is not a catalogued suite. The tool names and the inputs match the live schemas.
- Not done: a native `DataTableToolset` row write over MCP, to see whether it leaves an undo entry.
