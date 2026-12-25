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

## Full engine sweep on 5.9.0-release (2026-12-19, second pass)

Engine: `C:\Dev\UE_5.9`, commit `3eff67728f3a`. Each run used `python Tools/execute-tests.py --profile engine --suites <suites> --execute` (build, then one runner-owned rendering editor), except where the table says `fixture`. Windows PowerShell 5.1 was first on `PATH` as `pwsh.exe`. Since `5fc9d1ff` the runner editor serves MCP on port 18000, so the MCP clients of other sessions that poll port 8000 cannot reach it. Each build had zero errors and zero compiler warnings (MSVC 14.50.35739, Windows SDK 10.0.26100.0).

| Run | Candidate commit | Suites | Result |
| --- | --- | --- | --- |
| `85b9f951` | `5fc9d1ff`, with uncommitted edits | 2 | 2 passed. The run failed only because files changed during it. |
| `2f306d9c` | `45faff8e` | 7 | 6 passed, 1 failed or blocked |
| `59eee8a3` | `d998e79a` | 27 | 19 passed, 8 failed or blocked |
| `9d3dd839` | `351fa7a5` | 55 | 34 passed, 21 failed or blocked |
| `b1817675` | `57fd5df3` | 43 | 24 passed, 19 failed or blocked |
| `715d56a3` | `1c960c8c` | 19 | 16 passed, 3 failed or blocked |
| `a5a13011` | `45cbdf25` | 21 | 12 passed, 9 failed or blocked |
| `536731ed` | `ceca53e2` | 8 (fixture profile) | 1 passed, 7 failed. The fixture profile rebuilds the acceptance asset, then starts a `-nullrhi` editor, so suites that measure placement or capture cannot run in it. |

### Result of every engine suite

The table gives the result of each of the 144 catalogued engine suites on 5.9.0: 130 pass, 13 fail, and test-widget-persistence is blocked as expected. The [third pass](#final-verification-on-590-release-2026-12-19-third-pass) replaces this table. `earlier` means the result of the first pass above, which this pass did not run again.

| Suite | Result | Run | Notes |
| --- | --- | --- | --- |
| test-agent-help | Pass | earlier |  |
| test-append-failure | Pass | `a5a13011` |  |
| test-asset-cost | Pass | `59eee8a3` |  |
| test-asset-describe-metadata | Pass | `59eee8a3` |  |
| test-asset-recovery | Pass | earlier |  |
| test-asset-tools | Pass | `9d3dd839` | 5.8 Python AssetTools replaced by `EditorToolset.AssetToolset` (`ac68116f`). |
| test-backward-review | Pass | `59eee8a3` |  |
| test-batch-edit | Pass | `59eee8a3` |  |
| test-batch-rollback | Pass | earlier |  |
| test-batch-sequence | Pass | `59eee8a3` |  |
| test-batch-tools | Pass | `59eee8a3` |  |
| test-bind-event-workflow | Pass | `59eee8a3` |  |
| test-bind-function-review | Pass | `59eee8a3` |  |
| test-blueprint-create | Pass | earlier |  |
| test-blueprint-reference-default | Pass | earlier |  |
| test-bp-lint | Pass | `59eee8a3` |  |
| test-bulk-export | Pass | `59eee8a3` |  |
| test-c09-success | Fail | `a5a13011` | Three checks: the repoint edit no longer compiles (`compile=not_run`), and the created node is not in the reader text after the edit. The same with a fresh acceptance fixture (`536731ed`). Not analysed; possible product defect in the repoint read-back. |
| test-call-cost | Pass | `59eee8a3` |  |
| test-call-log | Pass | `9d3dd839` | Test drift fixed (`5864a9c0`). |
| test-call-log-file | Pass | `9d3dd839` | The suite sent `tools/call` without `initialize` (`4838c1bd`). |
| test-call-log-sink | Pass | `a5a13011` |  |
| test-call-swap-workflow | Pass | `59eee8a3` |  |
| test-capture | Pass | `2f306d9c` | Test drift fixed (`66e78725`). |
| test-capture-asset | Pass | `2f306d9c` | Test drift fixed (`66e78725`). |
| test-capture-framing | Pass | `59eee8a3` |  |
| test-capture-selection-state | Pass | `59eee8a3` |  |
| test-capture-selectors | Pass | `b1817675` | Test drift fixed (`a1773ea1`, `859ea2a3`). |
| test-checkout-output | Pass | `59eee8a3` |  |
| test-collapse-function | Pass | `59eee8a3` |  |
| test-comment-boxes | Pass | `715d56a3` | Product fix `dfc61bf4` (empty refusal for a bad graph); test `a3a3fc7e`. |
| test-comments | Pass | `9d3dd839` | Test drift fixed (`351fa7a5`). |
| test-common-button-workflow | Pass | `9d3dd839` |  |
| test-compile-ensure | Pass | earlier |  |
| test-copy-failure | Pass | `9d3dd839` |  |
| test-custom-event | Pass | `9d3dd839` |  |
| test-data-asset-create | Pass | `a5a13011` |  |
| test-data-asset-safety | Pass | `9d3dd839` |  |
| test-data-asset-tools | Pass | earlier |  |
| test-data-value-planning | Pass | `9d3dd839` |  |
| test-datatable | Pass | earlier |  |
| test-datatable-quality | Pass | earlier |  |
| test-datatable-rows | Pass | `a5a13011` |  |
| test-diagnostic-console | Pass | earlier |  |
| test-edit-readiness | Pass | earlier |  |
| test-editor-log | Pass | earlier |  |
| test-enum-add | Pass | `9d3dd839` |  |
| test-enum-creation | Pass | `9d3dd839` |  |
| test-event-connect-workflow | Pass | `9d3dd839` |  |
| test-field-open-diagnostic | Pass | `9d3dd839` |  |
| test-fixture-privacy-inventory | Pass | `b1817675` | Run `9d3dd839` refused (`disk_package_set_mismatch`): the commandlet suite test-kit-ta17-ta19 of the same run left new kit packages. Passes alone. |
| test-function | Pass | `715d56a3` | Unknown parameters refused by 5.9.0 (`cc673cb3`). |
| test-function-flags | Pass | `9d3dd839` |  |
| test-function-remove-review | Pass | `9d3dd839` |  |
| test-graph-append | Pass | `a5a13011` | Passes with the runner port: no `socket_send_failure` (`5fc9d1ff`). |
| test-graph-append-chain | Fail | `a5a13011` | Parameter and identity drift fixed (`f632c061`, `3aca9b09`). The tail marker of the committed acceptance fixture is not found. The fixture profile editor (`-nullrhi`) cannot measure placement. Not analysed further. |
| test-graph-check | Pass | `9d3dd839` |  |
| test-graph-copy-review | Pass | `9d3dd839` |  |
| test-graph-dead | Pass | earlier |  |
| test-graph-edit-workflow | Pass | `a5a13011` |  |
| test-graph-fix-backward | Fail | `b1817675` | Not fixed. Depends on the kit fixtures that `make-kit-assets.ps1` builds, and on repair rules that changed after the suite (2026-10-14): R1 now carries pure nodes, so data wires change, and no comment box refusal appeared. Two contained checks fixed (`a6738e1a`). Possible product regression of the comment box guard: needs analysis. |
| test-graph-knots | Fail | `a5a13011` | Product fix `42e3d593` (the refusal lists the graphs). Two checks: the committed acceptance asset compiles with 7 errors, so the baseline compile check fails. Fixture state; not analysed. |
| test-graph-patch | Fail | `a5a13011` | Three checks (the left-alone statement of the preview, a second patch that changes no node, a form with an ID and no pin value). Not analysed. |
| test-graph-reader-child-fixture | Pass | `b1817675` | Test drift fixed (`f47a8abe`). |
| test-graph-replace | Pass | `9d3dd839` |  |
| test-graph-repoint | Pass | `9d3dd839` |  |
| test-graph-roundtrip | Pass | `9d3dd839` |  |
| test-graph-structure | Pass | `b1817675` | Collapse is built now (`f60e9813`). |
| test-graph-swap-call | Pass (fresh fixture) | `536731ed` | Fails on the committed acceptance asset (`a5a13011`, read-back of the migrated execute link); passes after `make-acceptance-asset.ps1`. The acceptance asset in Git is older than its builder. |
| test-graph-text-guards | Pass | `9d3dd839` |  |
| test-graph-tidy | Fail | `a5a13011` | Required parameters fixed (`37cf539e`). 16 checks of the paging, the score and the second preview differ. Not analysed. |
| test-graph-tidy-scope | Fail | `a5a13011` | Parameter and identity drift fixed (`f632c061`, `8b1df507`). Eight checks: the scoped preview does not give the expected scope and moves. Not analysed. |
| test-input-entry | Pass | `a5a13011` | Product fix `773017ce`: a placed append into an empty graph was refused as stale. |
| test-json | Fail | `9d3dd839` | Not fixed. Eight checks of test drift on main: the JSON event list adds "[event in graph: ...]" and the text does not, the short-form ID check, the removed 5.8 Python BlueprintTools toolset, the budget refusal wording, and the TitleText `is_variable` text parse. The JSON and text event lists now differ: the owner decides whether that is intended. |
| test-kit-ta17-ta19 | Pass | `9d3dd839` |  |
| test-knots-review | Pass | `9d3dd839` |  |
| test-layout | Pass | `9d3dd839` |  |
| test-layout-output | Pass | `9d3dd839` |  |
| test-local-vars | Pass | `b1817675` | Test drift fixed (`57fd5df3`). |
| test-localvars-analysis | Pass | `9d3dd839` |  |
| test-localvars-promotion | Pass | `9d3dd839` |  |
| test-mat-inst-load | Pass | `715d56a3` | Test drift fixed (`57fd5df3`, `588e25d5`). |
| test-material | Pass | `9d3dd839` |  |
| test-material-blocks | Pass | `9d3dd839` |  |
| test-material-instance-quality | Pass | earlier |  |
| test-material-label-promote | Pass | `b1817675` | Unknown parameter refused by 5.9.0 (`55ab6240`). |
| test-material-texture-parameters | Pass | `9d3dd839` |  |
| test-material-tidy | Pass | earlier |  |
| test-member-rename | Pass | earlier |  |
| test-variable-dispatcher-refusal | Pass | earlier |  |
| test-monday-disk-loop | Fail | `a5a13011` | Parser drift fixed (`d6aa5f33`, `3aca9b09`, `ceca53e2`); the last parser fix has not run in a rendering editor. Not analysed further. |
| test-native-datatable-undo | Pass | `715d56a3` | New (`2759ad20`): native RemoveRows leaves no undo entry. |
| test-native-widget-toolset | Pass | `715d56a3` | New (`45faff8e`, `25cf1131`): E8. |
| test-node-pins-owner | Pass | `9d3dd839` |  |
| test-node-reader-output | Pass | earlier |  |
| test-node-search-json | Pass | `a5a13011` | Passes with the runner port, `TurboMCP.GraphAppend.BoundEventAndDispatcherIds` included. |
| test-override-add | Pass | `a5a13011` | Test drift fixed (`55ab6240`, `2973e34c`, `5a7200e5`). |
| test-override-remove-workflow | Pass | earlier |  |
| test-override-workflow | Pass | earlier |  |
| test-overrides | Pass | `9d3dd839` |  |
| test-panel | Pass | `2f306d9c` | Test drift fixed (`558d4015`). |
| test-panel-history | Pass | earlier |  |
| test-panel-reach | Fail (timeout) | `b1817675` | Timed out at 600 s with no output (it calls every tool). Not analysed. |
| test-play-check | Pass | earlier |  |
| test-positions-review | Pass | `b1817675` |  |
| test-purchase-workflow | Pass | `b1817675` |  |
| test-pure-checks | Pass | `b1817675` |  |
| test-read-budget-floor | Pass | `b1817675` |  |
| test-refs | Pass | `b1817675` |  |
| test-refs-batch | Pass | `b1817675` |  |
| test-replace-plan | Pass | `a5a13011` |  |
| test-repoint-failure | Pass | `b1817675` |  |
| test-save-thumbnail-option | Pass | `a5a13011` | Test drift fixed (`1c960c8c`, `45cbdf25`). |
| test-save-undo-workflow | Pass | earlier |  |
| test-scoped-tidy | Pass | `715d56a3` | Shortened compact help, #74 (`13e1710b`). |
| test-sequence-review | Pass | `b1817675` |  |
| test-split-value-review | Pass | `b1817675` |  |
| test-struct | Pass | `715d56a3` | Test drift fixed (`84658f18`). |
| test-struct-quality | Pass | earlier |  |
| test-tidy-loop-cascade | Fail | `b1817675` | Not analysed: `LookTurboMCPGraphPositions` refused the suite fixture `/Game/Tests/TidyFixture_J1_<id>` as missing. |
| test-tool-controls | Pass | earlier |  |
| test-tool-text-inventory | Pass | earlier |  |
| test-trace | Pass | earlier |  |
| test-type-discovery | Pass | `b1817675` |  |
| test-uncovered-tools | Fail | `b1817675` | Not fixed. One check: the compile result no longer says whether the asset has unsaved changes. Test drift or product decision. |
| test-variable-flags | Pass | earlier |  |
| test-vars-add | Pass | `b1817675` |  |
| test-vcs | Pass | `b1817675` |  |
| test-vcs-write | Fail | `b1817675` | Not fixed. 25 of 62 checks read the automatic checkout block of the save result, which the shortened save result (`d81f7a93`) no longer prints in that form. Test drift or product decision. |
| test-vision-workflow | Pass | `715d56a3` | Fixed: `bb00024c` (#70, analysis below), `d998e79a` (#65), `5e3eeafe` (#74). Run `a5a13011` failed in PlayMenu on compiler errors of disposable Blueprints that earlier native tests of the same editor left loaded (`BP_Feedback`, `BP_LinkClasses`): order-dependent. |
| test-widget-append-acceptance | Pass | earlier |  |
| test-widget-add-slot | Pass | earlier |  |
| test-widget-binding-workflow | Pass | earlier |  |
| test-widget-inventory | Pass | earlier |  |
| test-widget-navigation-read | Pass | earlier |  |
| test-widget-persistence | Blocked | earlier | Expected for 2.0.0: the C++ admission gateway fails closed until R04-FOLLOWUP-PERSISTENCE (catalog note; R04 status todo). Not acceptance evidence. |
| test-widget-preview | Pass | earlier |  |
| test-widget-preview-inputs | Pass | `b1817675` |  |
| test-widget-retarget | Pass | earlier |  |
| test-widget-roundtrip | Pass | `a5a13011` |  |
| test-widget-tree | Pass | earlier |  |
| test-widget-tree-sync | Pass | `b1817675` |  |
| test-widget-variable-workflow | Pass | earlier |  |
| test-widgets-as-vars | Pass | `b1817675` |  |

### Fixes of this pass

Runner and offline tools:

- `5fc9d1ff`: the runner editor serves MCP on port 18000 (`RUNNER_MCP_PORT`); `start-editor.ps1` passes `-ModelContextProtocolPort`, and `tmcp.py`, `check-mcp-server.py`, the lease, the preflight and the locks read `TURBOMCP_MCP_PORT`. The default for users stays 8000. test-graph-append and test-node-search-json pass with no `socket_send_failure`.
- `1ca0c258`: the runner restores `TestProject/Config/DefaultEditor.ini` after a run and lists it in `restored_side_effects` of the run report. Any other changed file still fails the run.
- `4db48579`, `a4b67f4d`: the lease, the build provenance, the suite manifest and the suite logs have no byte order mark under Windows PowerShell 5.1.
- `9a299c6c`: the export output check expands 8.3 short names. `a30b0ddc`: the provenance test compares the artifact path as one file.

Product:

- `42e3d593`: the knot tools list the real graphs when they refuse a graph name.
- `dfc61bf4`: the comment box tools gave an empty refusal for a bad graph name; they now name the graphs, and a bad box ID lists the box keys.

Tests: `bb00024c` (refs #70), `d998e79a` (refs #65), `5e3eeafe` and `13e1710b` (refs #74), and the suite drift commits between `66e78725` and `1c960c8c`. New engine suites: test-native-widget-toolset (`45faff8e`, `25cf1131`) and test-native-datatable-undo (`2759ad20`).

Analysis of the three items of the first pass:

- test-graph-append and `TurboMCP.GraphAppend.BoundEventAndDispatcherIds`: the only error was `socket_send_failure` from other MCP clients on port 8000. With the runner port, both pass (runs `85b9f951`, `2f306d9c`, `715d56a3`).
- test-vision-workflow, `TurboMCP.Workflow.Vision` (#70): a test defect, the same on `origin/main`, and not a regression of `794900d2`. That commit does not change the struct or variable entries. The test made its user struct with `RF_Transient` and never registered its Blueprint. `FBlueprintActionDatabase::RefreshAssetActions` ignores an object that is not an asset (`IsObjectValidForDatabase`), and it hooks `OnChanged` only for a registered Blueprint. So the make, break and getter actions existed only when the database was first built after the fixture; on 5.9.0 the database already existed. The 5.9.0 database source is the same as 5.8.4. Fixed in the test (`bb00024c`). The product create tools call `AssetCreated` and are not affected. The suite then failed on the material shader wait: since the #65 fix a capture closes the asset editor that it opened, which stops the preview shader work. The suite now keeps the Material Editor open (`d998e79a`).
- `DefaultEditor.ini`: the `SAdvancedPreviewDetailsTab` destructor calls `UAssetViewerSettings::Save`, which calls `USharedProfiles::TryUpdateDefaultConfigFile` for the shared preview scene profiles. A capture that closes an asset editor with a preview scene therefore writes the file. No setting stops the write (it only skips a read-only file). The runner restores the file (`1ca0c258`); run `2f306d9c` restored it and passed the candidate file check.

### Engine facts of this pass

- The 5.9.0 registry refuses a call with an unrecognized parameter name, and a call that omits a parameter without a C++ default. Unreal 5.8 ignored unknown names. Several suites sent obsolete names, for example `tokenBudget` to `ReadTurboMCPGraphLoad`.
- The 5.9.0 MCP server answers `tools/call` without `initialize` with HTTP 400.
- `UMGEditor.WidgetBlueprintEditorSubsystem.ToggleWidgetAsVariable` returns JSON `null`; `GetWidgets` reports the flag as `bIsVariable`. test-native-widget-toolset runs `Tools/make-test-widget.py` on a new asset and reads the flag back.
- `EditorToolset.DataTableToolset.RemoveRows` over MCP leaves no undo entry (run `59eee8a3`, test-native-datatable-undo).
- The 5.8 Python toolset `editor_toolset.toolsets.asset.AssetTools` does not exist; the 5.9.0 C++ `EditorToolset.AssetToolset` has `FindAssets` (a filter struct, object paths) and `GetReferencers`.
- The compact `ReadTurboMCPToolHelp` answer can omit parameter descriptions; `ToolName=schema:<tool>` gives all of them.

## Final verification on 5.9.0-release (2026-12-19, third pass)

Engine: `C:\Dev\UE_5.9`, commit `3eff67728f3a`. Candidate commit of the final sweep: `0bc18010` (plugin tree `7b8734fa`). The records commits after `0bc18010` change no plugin, test or runner file. Each run used `python Tools/execute-tests.py --profile engine --suites <suites> --execute` with Windows PowerShell 5.1 first on `PATH` as `pwsh.exe` and `UE-CmdLineArgs=-DDC=(ProjectPak,EnginePak,Local(DeprecationWarning=false))`. The runner editor served MCP on `127.0.0.1:18000`.

Build: `Build.bat TurboMCPTestEditor Win64 Development` on `79f6006f` (plugin tree `7b8734fa`, the same as `0bc18010`): zero errors, zero warnings. Each runner build was up to date and had no warning.

| Run | Candidate commit | Suites | Result |
| --- | --- | --- | --- |
| `bc7eac72` | `79f6006f` | 37 | 36 passed. test-fixture-privacy-inventory refused (`git_package_set_mismatch`). |
| `31f58cb2` | `79f6006f` | 36 | 35 passed. test-graph-repoint failed after test-graph-append-chain. |
| `3a1427f6` | `79f6006f` | 35 | 35 passed. |
| `1e11c29c` | `79f6006f` | 36 | 33 passed, test-tidy-loop-cascade failed (expected), test-widget-persistence blocked (expected), test-tool-controls failed (see below). |
| `fe2c9c1b` | `0bc18010` | 4 | 4 passed: test-fixture-privacy-inventory, test-graph-append-chain, test-graph-repoint, test-tool-controls. |
| `09f716bf` | `0bc18010` | 37 | 37 passed. |
| `00bf8302` | `0bc18010` | 36 | 36 passed. |
| `6e5b6937` | `0bc18010` | 35 | 35 passed. |
| `c5588cca` | `0bc18010` | 36 | 34 passed, test-tidy-loop-cascade failed (expected), test-widget-persistence blocked (expected). |

The last four runs are the final sweep: all 144 catalogued engine suites on `0bc18010`. Result: 142 pass, 1 fail, 1 blocked. Both non-passing results are expected. On 2026-12-20 the tidy fix `442b8f73` made test-tidy-loop-cascade pass (run `9d334167`). The result is now 143 pass and 1 blocked by design. The [fourth pass](#sweep-on-one-tree-2026-12-21-fourth-pass) gives the same result with all 144 suites on one tree, `b7a9f770`.

### Final result of every engine suite

| Suite | Result | Run | Notes |
| --- | --- | --- | --- |
| test-agent-help | Pass | `09f716bf` |  |
| test-append-failure | Pass | `09f716bf` |  |
| test-asset-cost | Pass | `09f716bf` |  |
| test-asset-describe-metadata | Pass | `09f716bf` |  |
| test-asset-recovery | Pass | `09f716bf` |  |
| test-asset-tools | Pass | `09f716bf` |  |
| test-backward-review | Pass | `09f716bf` |  |
| test-batch-edit | Pass | `09f716bf` |  |
| test-batch-rollback | Pass | `09f716bf` |  |
| test-batch-sequence | Pass | `09f716bf` |  |
| test-batch-tools | Pass | `09f716bf` |  |
| test-bind-event-workflow | Pass | `09f716bf` |  |
| test-bind-function-review | Pass | `09f716bf` |  |
| test-blueprint-create | Pass | `09f716bf` |  |
| test-blueprint-reference-default | Pass | `09f716bf` |  |
| test-bp-lint | Pass | `09f716bf` |  |
| test-bulk-export | Pass | `09f716bf` |  |
| test-c09-success | Pass | `09f716bf` | Fixed since the second pass: test drift (`2a682f6f`, `6dddea02`). |
| test-call-cost | Pass | `09f716bf` |  |
| test-call-log | Pass | `09f716bf` |  |
| test-call-log-file | Pass | `09f716bf` |  |
| test-call-log-sink | Pass | `09f716bf` |  |
| test-call-swap-workflow | Pass | `09f716bf` |  |
| test-capture | Pass | `09f716bf` |  |
| test-capture-asset | Pass | `09f716bf` |  |
| test-capture-framing | Pass | `09f716bf` |  |
| test-capture-selection-state | Pass | `09f716bf` |  |
| test-capture-selectors | Pass | `09f716bf` |  |
| test-checkout-output | Pass | `09f716bf` |  |
| test-collapse-function | Pass | `09f716bf` |  |
| test-comment-boxes | Pass | `09f716bf` |  |
| test-comments | Pass | `09f716bf` |  |
| test-common-button-workflow | Pass | `09f716bf` |  |
| test-compile-ensure | Pass | `09f716bf` |  |
| test-copy-failure | Pass | `09f716bf` |  |
| test-custom-event | Pass | `09f716bf` |  |
| test-data-asset-create | Pass | `00bf8302` |  |
| test-data-asset-safety | Pass | `00bf8302` |  |
| test-data-asset-tools | Pass | `00bf8302` |  |
| test-data-value-planning | Pass | `00bf8302` |  |
| test-datatable | Pass | `00bf8302` |  |
| test-datatable-quality | Pass | `00bf8302` |  |
| test-datatable-rows | Pass | `00bf8302` |  |
| test-diagnostic-console | Pass | `00bf8302` |  |
| test-edit-readiness | Pass | `00bf8302` |  |
| test-editor-log | Pass | `00bf8302` |  |
| test-enum-add | Pass | `00bf8302` |  |
| test-enum-creation | Pass | `00bf8302` |  |
| test-event-connect-workflow | Pass | `00bf8302` |  |
| test-field-open-diagnostic | Pass | `00bf8302` |  |
| test-fixture-privacy-inventory | Pass | `09f716bf` | Fixed in this pass (`1d074cce`): the inventory named the blobs of the acceptance packages before `3eb882ec`. |
| test-function | Pass | `00bf8302` |  |
| test-function-flags | Pass | `00bf8302` |  |
| test-function-remove-review | Pass | `00bf8302` |  |
| test-graph-append | Pass | `00bf8302` |  |
| test-graph-append-chain | Pass | `00bf8302` | Fixed since the second pass: rebuilt acceptance asset (`3eb882ec`), rendering editor (`647437e3`). |
| test-graph-check | Pass | `00bf8302` |  |
| test-graph-copy-review | Pass | `00bf8302` |  |
| test-graph-dead | Pass | `00bf8302` |  |
| test-graph-edit-workflow | Pass | `00bf8302` |  |
| test-graph-fix-backward | Pass | `00bf8302` | Fixed since the second pass (`7f91df87`, `8a7c59b8`, `9cf11a44`, `3f36e613`). 4 checks skipped with a measured reason. Needed test-kit-ta17-ta19 in the same request until `5476c992` rebuilt the kit asset; it now passes alone. |
| test-graph-knots | Pass | `00bf8302` | Fixed since the second pass (`f5b6f18d`): only the deliberate cycle errors of the acceptance asset are accepted. |
| test-graph-patch | Pass | `00bf8302` | Fixed since the second pass: test drift (`8d3e3a0d`, `9d2502f9`, `dc55a46a`). |
| test-graph-reader-child-fixture | Pass | `00bf8302` |  |
| test-graph-replace | Pass | `00bf8302` |  |
| test-graph-repoint | Pass | `00bf8302` | Failed in run `31f58cb2` after test-graph-append-chain: fixture isolation defect, fixed in this pass (`0bc18010`). |
| test-graph-roundtrip | Pass | `00bf8302` |  |
| test-graph-structure | Pass | `00bf8302` |  |
| test-graph-swap-call | Pass | `00bf8302` | Passes on the committed acceptance asset since `3eb882ec`. |
| test-graph-text-guards | Pass | `00bf8302` |  |
| test-graph-tidy | Pass | `00bf8302` | Fixed since the second pass: test drift (`1b621e88`, `ebb60564`, `494d58bd`, `e8fe3fe8`). |
| test-graph-tidy-scope | Pass | `00bf8302` | Fixed since the second pass (`128dd8ee`, `2720c85f`). |
| test-input-entry | Pass | `6e5b6937` |  |
| test-json | Pass | `6e5b6937` | Fixed since the second pass: test drift (`7f90819b`, `8328b41d`, `7723af79`, `e75fa6e9`, `6a67d479`, `7d5e735c`). The JSON and text event lines now compare as whole lines. |
| test-kit-ta17-ta19 | Pass | `00bf8302` |  |
| test-knots-review | Pass | `6e5b6937` |  |
| test-layout | Pass | `6e5b6937` |  |
| test-layout-output | Pass | `6e5b6937` |  |
| test-local-vars | Pass | `6e5b6937` |  |
| test-localvars-analysis | Pass | `6e5b6937` |  |
| test-localvars-promotion | Pass | `6e5b6937` |  |
| test-mat-inst-load | Pass | `6e5b6937` |  |
| test-material | Pass | `6e5b6937` |  |
| test-material-blocks | Pass | `6e5b6937` |  |
| test-material-instance-quality | Pass | `6e5b6937` |  |
| test-material-label-promote | Pass | `6e5b6937` |  |
| test-material-texture-parameters | Pass | `6e5b6937` |  |
| test-material-tidy | Pass | `6e5b6937` |  |
| test-member-rename | Pass | `6e5b6937` |  |
| test-monday-disk-loop | Pass | `6e5b6937` | Fixed since the second pass (`95811bf5`). |
| test-native-datatable-undo | Pass | `6e5b6937` |  |
| test-native-widget-toolset | Pass | `6e5b6937` |  |
| test-node-pins-owner | Pass | `6e5b6937` |  |
| test-node-reader-output | Pass | `6e5b6937` |  |
| test-node-search-json | Pass | `6e5b6937` |  |
| test-override-add | Pass | `6e5b6937` |  |
| test-override-remove-workflow | Pass | `6e5b6937` |  |
| test-override-workflow | Pass | `6e5b6937` |  |
| test-overrides | Pass | `6e5b6937` |  |
| test-panel | Pass | `6e5b6937` |  |
| test-panel-history | Pass | `6e5b6937` |  |
| test-panel-reach | Pass | `6e5b6937` | Fixed since the second pass (`f5ce792f`, `670906b7`): no timeout. |
| test-play-check | Pass | `6e5b6937` |  |
| test-positions-review | Pass | `6e5b6937` |  |
| test-purchase-workflow | Pass | `6e5b6937` |  |
| test-pure-checks | Pass | `6e5b6937` |  |
| test-read-budget-floor | Pass | `6e5b6937` |  |
| test-refs | Pass | `c5588cca` |  |
| test-refs-batch | Pass | `c5588cca` |  |
| test-replace-plan | Pass | `c5588cca` |  |
| test-repoint-failure | Pass | `c5588cca` |  |
| test-save-thumbnail-option | Pass | `c5588cca` |  |
| test-save-undo-workflow | Pass | `c5588cca` |  |
| test-scoped-tidy | Pass | `c5588cca` |  |
| test-sequence-review | Pass | `c5588cca` |  |
| test-split-value-review | Pass | `c5588cca` |  |
| test-struct | Pass | `c5588cca` |  |
| test-struct-quality | Pass | `c5588cca` |  |
| test-tidy-loop-cascade | Pass | `9d334167` | Failed in `c5588cca`: "Combined cascade routing crosses an unrelated generated box" (issues #6 and #7). Fixed by `442b8f73` (merge `fcbe8bd4`); run `9d334167` on `ab7b5c8c` passes. See [the package section](#package-and-clean-consumers-2026-12-20). |
| test-tool-controls | Pass | `c5588cca` | Failed once in run `1e11c29c` (see below); passes in runs `fe2c9c1b` and `c5588cca`. |
| test-tool-text-inventory | Pass | `c5588cca` |  |
| test-trace | Pass | `c5588cca` |  |
| test-type-discovery | Pass | `c5588cca` |  |
| test-uncovered-tools | Pass | `c5588cca` | Fixed since the second pass (`af4df2c0`). |
| test-variable-dispatcher-refusal | Pass | `6e5b6937` |  |
| test-variable-flags | Pass | `c5588cca` |  |
| test-vars-add | Pass | `c5588cca` |  |
| test-vcs | Pass | `c5588cca` |  |
| test-vcs-write | Pass | `c5588cca` | Fixed since the second pass (`7179a6cd`, `6cf95eb6`). |
| test-vision-workflow | Pass | `c5588cca` |  |
| test-widget-add-slot | Pass | `c5588cca` |  |
| test-widget-append-acceptance | Pass | `c5588cca` |  |
| test-widget-binding-workflow | Pass | `c5588cca` |  |
| test-widget-inventory | Pass | `c5588cca` |  |
| test-widget-navigation-read | Pass | `c5588cca` |  |
| test-widget-persistence | Blocked | `c5588cca` | Expected: the native admission gateway fails closed until R04-FOLLOWUP-PERSISTENCE. Not acceptance evidence. |
| test-widget-preview | Pass | `c5588cca` |  |
| test-widget-preview-inputs | Pass | `c5588cca` |  |
| test-widget-retarget | Pass | `c5588cca` |  |
| test-widget-roundtrip | Pass | `c5588cca` |  |
| test-widget-tree | Pass | `c5588cca` |  |
| test-widget-tree-sync | Pass | `c5588cca` |  |
| test-widget-variable-workflow | Pass | `c5588cca` |  |
| test-widgets-as-vars | Pass | `c5588cca` |  |

### Fixes of the third pass

- `1d074cce`: `Tests/fixture-privacy-inventory.json` names the Git blobs and SHA-256 hashes of `TurboMCPAcceptance.uasset` and `TurboMCPGraphReaderChild.uasset` of `3eb882ec`. The package set and the review source commit stay the same.
- `0bc18010`: runner defect in the fixture isolation. `prepare_restore` (`TestProject/Content/Python/init_unreal.py`) raised when the editor refused to delete an unsaved package that a suite created (for example `CopyCompatible_<id>`, `PinGrowth_<id>`). `Tools/fixture-isolation.py` received the exception text, found no error word in it, and parsed no JSON. The restore plan then had no dirty paths, so the runner did not reload the edited baseline packages. An answer with a byte order mark lost the list in the same way. In run `31f58cb2`, test-graph-append-chain left two appended nodes in the loaded `TurboMCPAcceptance`, and test-graph-repoint then repointed to a node whose `then` pin was already linked. Now an unsaved extra that the editor cannot delete stays loaded and is named in `kept_unsaved_extras`; a disk extra that cannot be deleted still fails the restore; `fixture-isolation.py` accepts only the JSON object of the tool. Run `fe2c9c1b` restores `TurboMCPAcceptance` after test-graph-append-chain (1 file), and test-graph-repoint passes.

### Order dependencies and intermittent results

- Closed on 2026-12-21: test-graph-fix-backward no longer needs test-kit-ta17-ta19 in the same request. Commit `5476c992` rebuilt the committed kit asset `TA01_HandLaid` on 5.9.0 with its `BackwardProbe` graph, so the suite passes alone.
- test-fixture-privacy-inventory must not share a request with test-kit-ta17-ta19: the commandlet leaves new kit packages on disk for the rest of the request (`disk_package_set_mismatch`).
- test-graph-repoint after test-graph-append-chain: fixed by `0bc18010`, see above.
- test-tool-controls failed once in run `1e11c29c`. `TurboMCP.Workflow.ToolControls` takes a screen capture, and `LookTurboMCPCapture` answered "no active top-level Slate window is available". The runner editor had no active window at that moment. The suite passed in runs `fe2c9c1b` and `c5588cca`. Fixed on 2026-12-24 (#8): mode screen now draws the editor main window, or the front visible window, when no Slate window is active.
- test-vision-workflow after test-graph-append or test-tidy-loop-cascade: the unsaved Blueprints `BP_LinkClasses` and `BP_Feedback` kept compile errors, and `TurboMCP.Workflow.PlayMenu` then failed. Fixed on 2026-12-24 (#8): the two tests release their Blueprints. Run `ea65ab44` then showed two more warnings of the same order. `TurboMCP.GraphAppend.VariableRemove` now releases its two Widget Blueprints. The play tests turn off the play report of `TurboMCPAcceptance`, because this fixture has compile errors by design and the runner loads it again after each suite that edits it.
- test-vision-workflow without a route to `datarouter.ol.epicgames.com`: fixed on 2026-12-24 (#8). `Tools/engine_network_warnings.py` ignores only the warnings of a telemetry request that did not resolve this host.

## Package and clean consumers (2026-12-20)

Engine: `C:\Dev\UE_5.9`, commit `3eff67728f3a`, a source build. This machine has only Windows PowerShell 5.1. A copy of it was first on `PATH` as `pwsh.exe`. PowerShell 7 was not installed.

### Changes

| Commit | Change |
| --- | --- |
| `36af1957` | `Tools/package-plugin.ps1` stages the plugin on Windows PowerShell 5.1: no `ProcessStartInfo.ArgumentList`, no `Path.GetRelativePath`. |
| `71abe6a0` | The helper reads JSON into ordered dictionaries on 5.1 (no `ConvertFrom-Json -AsHashtable`), writes the manifest in the PowerShell 7 layout on both editions, writes UTF-8 without a byte order mark, and turns off the .NET Framework switch that gives backslash ZIP entry names. A new case of test-execution-runtime checks the manifest bytes. The expected layout is the Newtonsoft.Json 13 indented layout. |
| `80e8c7be` | BuildPlugin gets `-NoCompile`. Without it UAT compiles every script module, and `IOS.Automation` does not compile on this engine clone (the `Setup.bat` files are missing). |
| `aafca07b` | The consumer cache folder is `DDC`. The editor stops when its local cache path has 119 or more characters (`GMaxCacheRootLen`). `<run>/Blueprint Consumer/DerivedDataCache` had 120 characters in this worktree (run `3044cd23`, editor exit 3). |
| `3180a123` | The consumer waits up to 1200 s for TurboMCP registration. A consumer editor starts with an empty cache and compiles the global shaders first; 240 s was too short (run `af09f71a`). |
| `fcbe8bd4` | Merge of the tidy fix `442b8f73` (issues #6 and #7). |
| `ab7b5c8c` | The C++ consumer builds with `-UBADisableRemote -UBACache=` instead of `-NoUBA`. On Unreal 5.9, `-NoUBA` turns off the UBA detours, and cl.exe cannot open the response files at their virtual `Z:/UEVFS` paths (D8022, run `93b8363f`). |
| `af339709` | The C++ consumer writes its receipt with the 5.9 metadata format: `-Version=4` from the UBT makefile instead of the fixed `2` (exit 6, run `96390542`), and only the project `.uclasses` class manifest. |

### Results

| Run | Commit | Profile | Result |
| --- | --- | --- | --- |
| validation `9ccc8597` | `71abe6a0` | offline | 51 of 51 pass. |
| validation `b38d8841` | `af339709` | offline | 51 of 51 pass. |
| `a6d6219a` | `230bccea` | build | Pass, zero compiler warnings. 4725 actions, because a manual UBT test with `-NoVFS` had rewritten the engine response files. |
| `9d334167` | `ab7b5c8c` | engine | test-tidy-loop-cascade passes. |
| `5ce32f63` | `ab7b5c8c` | package | Pass. BuildPlugin 34 s, zero warnings. |
| `aff32985` | `af339709` | consumer | Both phases pass on the archive of `5ce32f63`: bp-only (290 s) and cpp (305 s). |

Package of run `5ce32f63`:

| Item | Value |
| --- | --- |
| Archive | `TurboMCP-2.0.0-Win64-UE5.9.0-ab7b5c8c78b3-5ce32f6387494d4b8e1b25dea9cadcf3.zip` |
| Size | 42423249 bytes, 405 files with the PDB |
| SHA-256 | `da37045088e398cc14ac1c3fe75274472a951fd70f40206ae168fb649aacd7f3` |
| Manifest SHA-256 | `1e493a82112aad713864f3c6d87cd24d6a6c4476452c1e43a314464efc26f3a4` |
| Source | `ab7b5c8c`, plugin tree `6682b0f5` |
| Module BuildId | `8fb3a0ed-7fac-435b-ba5b-1bd1b3c037a9`, equal to the engine at the package and the consumer runs |
| DLL SHA-256 | `3bda7bbe7eab1eb5cb0cf3f08be3bb3274eae808be6c29b9874844f20d3aa6c8` |
| Tree check | `python Tools/binary_package.py --tree <stage>/build/TurboMCP --commit ab7b5c8c --engine-version 5.9.0 --engine C:/Dev/UE_5.9`: PASS, 405 files, 34 build products. The `build_products` notice is still pending. |

The DLL is built on a source engine. It loads only in the engine binaries with that BuildId. It does not load in a Launcher 5.9.0 installation or in another source build. A public archive needs a build on a Launcher 5.9.0 installation.

The consumer phases check the exact archive and manifest hashes, install 405 files, load `UnrealEditor-TurboMCP.dll` from the project plugin folder, and run `ReadTurboMCPAssetDescribe` and `EditTurboMCPFunctionLibraryCreate` (create, then a refused duplicate). The C++ phase builds the consumer module with four actions and loads `UnrealEditor-ConsumerCpp.dll` as well. Port 8000 was free after each phase.

### Engine facts of this pass

- The source engine BuildId changes often. In two of three cases, a TurboMCPTestEditor build directly after a BuildPlugin run wrote a new BuildId, even when the target was up to date (`7cd35b82` to `db7a5930`, then `db7a5930` to `968f037b`). A package then no longer loads in the engine. Run the consumer phases directly after the package run, with no other build between them.
- With `-NoVFS`, UnrealBuildTool rewrites the engine response files before `-NoEngineChanges` refuses the build. The next build then compiles every engine module again.
- Earlier attempts of this pass are not evidence: packages `c2c1a47d`, `8ed15f75` and `458b6444` of `80e8c7be`, and consumer runs `3044cd23`, `af09f71a`, `93b8363f` and `96390542`. Their causes are in the table of changes above.

## Sweep on one tree (2026-12-21, fourth pass)

Engine: `C:\Dev\UE_5.9`, commit `3eff67728f3a`, engine BuildId `8fb3a0ed-7fac-435b-ba5b-1bd1b3c037a9` before and after the pass. Candidate commit: `b7a9f770` (plugin tree `6682b0f5`, the tree of the package of run `5ce32f63`). Each run used `python Tools/execute-tests.py --profile engine --suites <suites> --execute` with Windows PowerShell 5.1 first on `PATH` as `pwsh.exe` and `UE-CmdLineArgs=-DDC=(ProjectPak,EnginePak,Local(DeprecationWarning=false))`. The runner editor served MCP on `127.0.0.1:18000`.

Build: `Build.bat TurboMCPTestEditor Win64 Development` on `b7a9f770`: up to date, zero errors, zero warnings. The runner builds of the sweep and of the V1 gate runs had zero errors and zero compiler warnings. Run `934de607` compiled 164 actions, because the S7 attempt below had rewritten the toolset header with its original bytes. The other runner builds were up to date. In run `4d59fe7a` the runner started the editor again after test-save-undo-workflow and after test-tool-controls, as in run `c5588cca`.

| Run | Suites | Result |
| --- | --- | --- |
| `782f291f` | 37: the suites of run `09f716bf` | 37 passed |
| `7a609fa6` | 36: the suites of run `00bf8302` | 36 passed |
| `934de607` | 35: the suites of run `6e5b6937` | 35 passed |
| `4d59fe7a` | 36: the suites of run `c5588cca` | 35 passed, test-widget-persistence blocked (expected) |
| `8bc737cf` | 8: the V1 gate suites | 7 passed, test-replace-plan failed (see below) |
| `6be5a064` | 8: the V1 gate suites | 8 passed |

The four requests use the suite split and the order rules of the third pass: test-graph-fix-backward runs after test-kit-ta17-ta19 in run `7a609fa6`, and test-fixture-privacy-inventory runs in run `782f291f`, without the kit commandlet. Result: all 144 catalogued engine suites on one tree, 143 pass and 1 blocked by design (test-widget-persistence, until R04-FOLLOWUP-PERSISTENCE). Each suite has the result of its request in the table above. This replaces the mixed result of the third pass and of run `9d334167`.

V1 gate (E6): run `6be5a064` ran test-replace-plan, test-graph-edit-workflow, test-graph-append, test-append-failure, test-call-log-sink, test-data-asset-create, test-datatable-rows and test-widget-roundtrip in one request, the command of `Tests/acceptance.json`. All eight pass. The first request, run `8bc737cf`, failed only on test-replace-plan: `TurboMCP.Replace.LinkedRetention` passed, but the automation report held one engine warning, `LogHttp: HTTP request timed out after 3.00 seconds URL=https://www.google.com/generate_204`. The editor Home Screen sends this connection check (`SHomeScreen.cpp`) after a start, and test-replace-plan is the first suite of that request. The suite refuses any native warning. The same warning is in 2 of the last 12 editor logs of this machine, and a name resolution failure of the same check is in one more. This is the network of this machine, not TurboMCP. The same request passed again with no change (run `6be5a064`).

### S7 Live Coding reload

No harness is committed. Two runs of a test harness on `b7a9f770` with uncommitted edits reached the Live Coding compile, but neither reloaded a class. The second run shows an engine defect that a contained harness cannot avoid.

The harness of the attempt:

- A test project Python tool runs the console command `LiveCoding.Compile`. The runner editor starts with `-unattended`, so Live Coding does not start with the editor. The command starts it. The 5.9.0 runner editor also registers `LiveCodingToolset.LiveCodingToolset`, because the plugin is a built-in game feature plugin.
- A suite adds a plain C++ member to `UTurboMCPReadToolset` on the empty line after `GENERATED_BODY()` in `TurboMCPToolsets.h`. The class size changes, so a reload makes a new class (`DeferredRegistry.h` compares size and hash). No line moves. The suite puts the original bytes back after the compile.
- The runner backs up that header only when the request selects the suite, and restores it after the editor stops.

| Run | Result | Cause |
| --- | --- | --- |
| `02b85ffe` | `Live coding canceled` after 9 s | The header change needs about 161 compile actions. LiveCodingConsole asks for a confirmation above its action limit of 100. The console cannot open its confirmation dialog (`Failed to create dialog`, Windows error 1813), so the answer is No. The console reads `UE-CmdLineArgs`, and `-ini:Engine:[LiveCodingConsole]:bDisableActionLimit=True` removes the limit. |
| `219fb0ed` | `Live coding succeeded, no code changes detected` | UnrealBuildTool compiled 161 `.lc.obj` files, but the console loaded the two project modules with 2 translation units in all, and no patch loaded. |

Cause of the second result, from the 5.9.0 source: `StartLiveCoding` in `LiveCodingModule.cpp` gives Live++ the project root of the build virtual file system as `Z:\UEVFS\<name of the .uproject file>`, here `TurboMCPTest`. UnrealBuildTool names that root after the project folder (`CppRootPaths.cs`, `GetDirectoryName`), here `TestProject`: the objects are at `Z:/UEVFS/TestProject/...`. Live++ cannot map the objects of the project and plugin modules, so it finds no changed code. Live Coding with the UBA virtual file system therefore cannot patch a module of a project whose folder name differs from its `.uproject` name.

A sound harness needs one of these changes:

1. A test project whose folder name is the name of its `.uproject` file. A rename touches 28 tracked files, with 34 lines that name the project file or its log, and the editor then compiles the project modules and fills a new derived data cache.
2. A target build without the UBA virtual file system. This compiles the engine modules again and gives the engine a new BuildId, so the package of run `5ce32f63` no longer loads in it.
3. An engine fix in `LiveCodingModule.cpp`. TurboMCP does not change engine files.

With one of them, the harness of the attempt is small: one test project Python tool, one suite, a suite-scoped header backup in `Tools/execution_recovery.py`, a request-scoped `UE-CmdLineArgs` entry in `Tools/execute-tests.py` and a 1200 s suite deadline (about 220 added lines with the unit tests).

The [seventh pass](#s7-live-coding-probe-2026-12-21-seventh-pass) uses the first change with a separate probe project, and verifies S7.

## Compiler gate and sweep on the final plugin tree (2026-12-21, fifth pass)

Engine: `C:\Dev\UE_5.9`, commit `3eff67728f3a`, engine BuildId `8fb3a0ed-7fac-435b-ba5b-1bd1b3c037a9` before and after the pass. Toolsets: MSVC 14.50.35739 (family 14.50.35717), MSVC 14.44.35207 (cl 19.44.35229) and clang-cl 22.1.3, all in `C:\Program Files\Microsoft Visual Studio\18\Community`. The environment of each run is the environment of the fourth pass.

### Changes

The first clang-cl leg on 5.9 (before `5ed663b5`) had zero errors, but 69 warnings in 37 plugin files. The plugin changes below remove all 69 warnings with no behavior change. The plugin tree changes from `6682b0f5` to `01ea4a51`.

| Commit | Warnings | Change |
| --- | --- | --- |
| `a1697d9e` | 6 -Wrange-loop-construct | In 5.9 `FJsonObject::Values` has a shared string key. A `const TPair<FString, ...>&` loop variable bound to a new temporary pair on each iteration. The loops use `const auto&` and `FString(*Key)`. Test loops over string lists use `const FString&`. |
| `3afabeec` | 5 -Wsign-compare | An int32 index or length is compared with `UE_ARRAY_COUNT` cast to int32. |
| `7856a260` | 21 unused code | 11 file-local helpers, 5 constants and 5 locals that nothing reads are removed. |
| `02ac762a` | 33 -Wmisleading-indentation | Space-indented statements before tab-indented code use tabs. Whitespace only. |
| `6015b884` | 4 -Wdeprecated-declarations | The material fit capture calls the FVector2f overloads of `GetBoundsForNode`, `SetViewLocation` and `GetViewLocation`. The FVector2D overloads of 5.8.4 and 5.9.0 convert to these overloads, so the results do not change and no version switch is necessary. |
| `5ed663b5` | None | `Tools/compile-matrix.py` parses clang-cl diagnostics, accepts an absolute path and reads the per-file logs of legs B and C. Before, legs B and C listed no diagnostic. On the logs of the first clang-cl leg it lists the 69 warnings and no engine warning. |
| `ff3c7fb1` | None | Leg A reads the step logs of its runner build, for the toolchain line and the diagnostics. Before, leg A read only the runner summary. |
| `5df93b33` | None | `docs/audit/capabilities.json` for plugin tree `01ea4a51`. `site/tools.json` has no change. |

### Results

| Run | Commit | Result |
| --- | --- | --- |
| build `5692cf3b` (leg A of matrix `d9e9bb4a`) | `5ed663b5` | Pass: 37 changed files compiled, zero errors, zero warnings, MSVC 14.50.35739. |
| matrix `d9e9bb4a` | `5ed663b5` | Pass: three legs with zero errors and zero warnings. Leg A recorded no toolchain, because of the defect that `ff3c7fb1` fixes. |
| matrix `c58841ab` | `ff3c7fb1` | Pass, E3: leg A MSVC 14.50 (build `c5e797a8`, target up to date), leg B MSVC 14.44.35229 (265 translation units), leg C clang-cl 22.1.3 (265 translation units), each with zero errors and zero warnings. Report `.local/compile-matrix/c58841abbc28489db6d1b4cc94dd91fe/report.json`. An up-to-date build prints no toolchain line, so leg A has no version in this report. Build `5692cf3b` compiled the same plugin tree. |
| `71cf9387` | `5df93b33` | 37 of 37 pass: the suites of run `782f291f`. |
| `1859175e` | `5df93b33` | 36 of 36 pass: the suites of run `7a609fa6`. |
| `e63359bf` | `5df93b33` | 35 of 35 pass: the suites of run `934de607`. |
| `ffbb1cf9` | `5df93b33` | 35 pass, test-widget-persistence blocked (expected): the suites of run `4d59fe7a`. |
| `81c5f6c9` | `5df93b33` | 8 of 8 pass: the V1 gate suites, E6. |

The four sweep requests use the suite lists and the order of the fourth pass. Result: all 144 catalogued engine suites on plugin tree `01ea4a51`, 143 pass and 1 blocked by design (test-widget-persistence, until R04-FOLLOWUP-PERSISTENCE). Each runner build was up to date, with zero errors and zero compiler warnings. The V1 gate request passed at the first attempt; test-replace-plan had no Home Screen network warning.

The package of run `5ce32f63` and the consumer run `aff32985` are of plugin tree `6682b0f5`. They are not evidence for plugin tree `01ea4a51`.

## Package and clean consumers on the final plugin tree (2026-12-21, sixth pass)

Engine: `C:\Dev\UE_5.9`, commit `3eff67728f3a`, engine BuildId `8fb3a0ed-7fac-435b-ba5b-1bd1b3c037a9` before and after the pass. The environment is the environment of the fourth pass. The commands and the staging rule are the commands and the rule of [the package section](#package-and-clean-consumers-2026-12-20). Before the package, the archive of run `5ce32f63` left `release/artifacts`, so the consumer profile reads only the new archive. The consumer request ran directly after the package request, with no other build between them. No tool change was necessary.

| Run | Commit | Profile | Result |
| --- | --- | --- | --- |
| `16cd476f` | `be015a8a` | package | Pass. BuildPlugin with `-NoCompile`, 267 compile actions, zero errors, zero warnings. |
| `126a2066` | `be015a8a` | consumer | Both phases pass on the archive of `16cd476f`: bp-only (286 s) and cpp (302 s). |

Package of run `16cd476f`:

| Item | Value |
| --- | --- |
| Archive | `TurboMCP-2.0.0-Win64-UE5.9.0-be015a8a3485-16cd476f69694b9da9d214f4235ba126.zip` |
| Size | 42399103 bytes, 405 files with the PDB |
| SHA-256 | `edb4b7ef8568b30476f4123e0d4e9b3012517151871599da908c50458b02a431` |
| Manifest SHA-256 | `e2180bb7f65986a1bfa74565c3a0d874b1ffbf9a0eab8e66f56cff4e25625ed2` |
| Source | `be015a8a`, plugin tree `01ea4a51` |
| Module BuildId | `8fb3a0ed-7fac-435b-ba5b-1bd1b3c037a9`, equal to the engine at the package and the consumer runs |
| DLL SHA-256 | `82023edce32c012f0ef38085fb18bcca96ff20def89668f5016eb41fe7fc1d1e` |
| Tree check | `python Tools/binary_package.py --tree <stage>/build/TurboMCP --commit be015a8a --engine-version 5.9.0 --engine C:/Dev/UE_5.9`: PASS, 405 files, 34 build products. The `build_products` notice is still pending. |

The DLL is built on a source engine. It loads only in the engine binaries with that BuildId. It does not load in a Launcher 5.9.0 installation or in another source build. A public archive needs a build on a Launcher 5.9.0 installation.

The consumer phases check the exact archive and manifest hashes, install 405 files, load `UnrealEditor-TurboMCP.dll` from the project plugin folder, and run `ReadTurboMCPAssetDescribe` and `EditTurboMCPFunctionLibraryCreate` (create, then a refused duplicate). The C++ phase builds the consumer module with four actions and loads `UnrealEditor-ConsumerCpp.dll` as well. After the C++ phase, 375 installed files match the archive: the check excludes the 30 files under `TurboMCP/Intermediate/`, because UnrealBuildTool generates them again. Port 8000 was free after each phase.

This package and these consumer runs replace run `5ce32f63` and run `aff32985` as the evidence of E9 and E10.

## S1, B2 and B3 runtime checks (2026-12-21)

Engine: `C:\Dev\UE_5.9`, commit `3eff67728f3a`. The environment is the environment of the fourth pass. These checks are part of E7 of [the 2.0.0 release](../release-2.0.0.md). S7 is recorded in [S7 Live Coding reload](#s7-live-coding-reload).

### Changes

| Commit | Change |
| --- | --- |
| `962ee3cc` | Fix: `EditTurboMCPGraphReplace` inside a host undo capture. The tool required its own transaction at depth 1. Inside a capture the depth is 2, so the tool refused every call and left its transaction open. The engine then closed the transaction and logged an error (`TransactionBufferOverride.cpp`). The tool now reads the depth before it begins its transaction. Outside a capture the depth is 1, as before. |
| `ae6131f1` | New native test `TurboMCP.HostCapture.UndoCapture` (suite test-host-capture) and new suite test-mcp-media-runtime, both in `Tests/catalog.json`. A test-only friend in `Public/TurboMCPGraphAppend.h` lets the test call the append mutation core. |
| `4569eb20` | `Tools/run-suites.ps1` starts a rendering editor for the two new suites. The host undo of the test installs the capture buffer as `GEditor->Trans`. The refused edit of the test uses a duplicate parameter name. |
| `1a506ba9` | `docs/audit/capabilities.json` for plugin tree `a6d49320`. |

The plugin tree changes from `01ea4a51` to `a6d49320`. The E3, E5, E9 and E10 evidence is of plugin tree `01ea4a51`.

### Results

| Run | Commit | Suites | Result |
| --- | --- | --- | --- |
| `55344972` | `ae6131f1` | test-host-capture, test-mcp-media-runtime | Both fail: the runner started a `-nullrhi` editor. See the notes below. |
| `dde7e2d8` | `1a506ba9` | test-host-capture, test-mcp-media-runtime | 2 of 2 pass. Runner build: zero errors, zero warnings. |
| `2e99df64` | `1a506ba9` | test-graph-replace, test-replace-plan, test-append-failure, test-graph-append | 4 of 4 pass, but the run status is failed: an edit of this record during the run changed the candidate files. |
| `0f0ac003` | `1a506ba9` | test-graph-replace, test-replace-plan, test-append-failure, test-graph-append | 4 of 4 pass on a clean tree. Runner build: zero errors, zero warnings. |

Notes on run `55344972`: `EditTurboMCPCustomEventAdd` measures node sizes with a render target, and the native `Screenshot` needs rendering. The first version of the test also undid the capture buffer while `GEditor->Trans` was the editor buffer. `UEdGraphPin::SerializePin` then asks the editor buffer whether its node is in the transaction, and `UTransBuffer::IsObjectTransacting` raised an ensure. `4569eb20` corrects both.

### What the S1 check proves

`TurboMCP.HostCapture.UndoCapture` calls the edit tools as the 5.9 AI Assistant does (`AIAssistantWebApplication.cpp`): `FToolsetRegistry::ExecuteTool` with a `UTransBuffer` in `FToolCallContext::CaptureBuffer`. The call goes through the TurboMCP recorder, and `ObjectFunctionToolCall.cpp` opens the capture step with `UE::AsyncFunctionResult::BeginCaptureStep`. The test uses a plain `UTransBuffer`, as the 5.9.0 Control Rig tests do. The host undo is `UTransBuffer::Undo` with the capture buffer installed as `GEditor->Trans`.

| Part | Check | Result in run `dde7e2d8` |
| --- | --- | --- |
| a | `EditTurboMCPCustomEventAdd` inside a capture | The edit succeeds. The capture holds one step, and that step records the graph. The step has the context of the host, so the TurboMCP transaction joined it. The editor undo history does not change. One host undo removes the event. |
| a2 | `EditTurboMCPGraphReplace` inside a capture | The replace adds one node, in one capture step. One host undo restores the node count and the exact edit export. Before `962ee3cc` this part failed (see above). |
| b | A refused edit inside a capture, then an edit in the same capture | The refusal (duplicate parameter name) adds no node, keeps the dirty state and leaves no transaction open. The next edit in the same capture succeeds and adds one step. The host undo of the full call restores the node count. |
| b2 | A failure after a change inside a capture | The production append core creates a node, then fails at a missing pin. Its rollback cannot run, because the capture keeps a transaction open. The answer is `partial: graph write failed and rollback failed`; it does not claim an unchanged graph. Only the capture transaction stays open, and the engine logs no capture error. One host undo removes the node and keeps the original link. |
| c | The same edit from an MCP client (no capture) | The edit adds one editor transaction with the TurboMCP context. The editor undo removes the event. |
| c2 | An MCP client edit while a foreign transaction is open | The recorder refuses the edit (`edit refused`). A call with a capture buffer in the context is refused too, and the capture records nothing. |

Limit: the 5.9 AI Assistant does not undo through `UTransBuffer::Undo`. `UAIAssistantAgentTransBuffer` refuses an undo, and `FAgentUndoManager` restores the objects from its own record store. The test does not cover that record store. The AI Assistant itself did not run.

### What the B2 and B3 check proves

test-mcp-media-runtime reads the raw `tools/call` answers of the runner editor over MCP.

| Item | Tool | Result in run `dde7e2d8` |
| --- | --- | --- |
| B2 | Native `SlateInspectorToolset.SlateInspectorToolset.Screenshot` | The answer has a text block, then one image block (`image/png`, 151963 bytes, a valid PNG signature). The image block names its slot URI in `_meta.uri`, and the text block holds the same URI in place of the image. `tmcp.split_content`, `call_structured` and `Session.call` keep the image and keep the data out of the text. |
| B2 | `LookTurboMCPCapture` | Text blocks only, with the path of the PNG file. No TurboMCP tool returns an `FToolsetImage`, so B2 applies to native tools only. |
| B3 | Native `UMGEditor.WidgetBlueprintEditorSubsystem.ToggleWidgetAsVariable` | The raw answer is one text block, `{"returnValue":null}`, not the string `None`. `StructuredAnswer.unwrapped_text`, `call_structured` and `Session.call` give the text `null`. `GetWidgets` then reports `bIsVariable: true`. |

### Defects and open points

- Fixed: `EditTurboMCPGraphReplace` inside a host capture (`962ee3cc`).
- Fixed in the [eighth pass](#host-capture-fix-and-final-gate-2026-12-21-eighth-pass): other edit tools required their own transaction at depth 1, so they refused every call inside a host capture, before any change. This record named `EditTurboMCPDelegateRetarget` (`TurboMCPDelegateRetarget.cpp`), the edit tools of `Run` in `TurboMCPGraphRefactorTools.cpp` (for example `EditTurboMCPGraphConnect`, `EditTurboMCPGraphSequence` and `EditTurboMCPGraphRemove`), `EditTurboMCPBatchEdit` (`TurboMCPBatchEditTools.cpp`) and `EditTurboMCPGraphSwapCall` (`FTurboMCPGraphSwapCall::ApplyCore`). The search in the eighth pass found six more paths with the same check.
- Fixed in the eighth pass: inside a capture, a failed edit whose rollback used `FTurboMCPRollback::EndAndUndoActiveTransaction` logged `Rollback refused` and told the caller to inspect the graph. Only the replace answer named the undo of the host. Now every such answer has the same `host_undo` line.

## S7 Live Coding probe (2026-12-21, seventh pass)

Engine: `C:\Dev\UE_5.9`, commit `3eff67728f3a`. Command: `python Tools/execute-tests.py --profile live-coding --max-seconds 7200 --execute`, with the environment of the fourth pass. S7 passes at run time (run `985351f6`). No product file changed.

### Harness

The test project cannot show S7 (see [S7 Live Coding reload](#s7-live-coding-reload)). The `live-coding` runner profile runs `Tools/doctor.py`, then `Tools/live-coding-recorder.py`. The runner holds the engine lock and the MCP port lock, stops every process of the run at the end, restores the fixtures and checks that the candidate tree did not change. The tool does these steps:

1. It makes the probe project `.local/s7/TurboMCPS7Probe/TurboMCPS7Probe.uproject` (git-ignored). The folder name and the project name are the same, so the Live Coding root and the UnrealBuildTool root are both `Z:\UEVFS\TurboMCPS7Probe` (`LiveCodingModule.cpp` uses the `.uproject` name, `CppRootPaths.cs` the folder name). The probe has an empty C++ module, a copy of the 371 tracked plugin files, and enables `TurboMCP`, `ModelContextProtocol`, `ToolsetRegistry` and the stock `LiveCodingToolset`.
2. It builds `TurboMCPS7ProbeEditor` with `Build.bat ... -WaitMutex -NoEngineChanges`: UnrealBuildTool with its virtual file system, and no engine binary may change.
3. It starts the probe editor on the MCP port of the run, with `-ini:Engine:[LiveCodingConsole]:bDisableActionLimit=True` added to `UE-CmdLineArgs` of the editor only.
4. It calls `ReadTurboMCPToolHelp` with a unique search word. The call log must hold one `plugin` start record and one `plugin` end record with that word. Only the recorder wrapper writes these records.
5. It adds `int32 TurboMCPLiveCodingProbe = 0;` to `UTurboMCPReadToolset` in the probe copy of `TurboMCPToolsets.h`, calls `EnableLiveCoding`, waits for `IsLiveCodingReady`, and calls `CompileLiveCoding` of `LiveCodingToolset.LiveCodingToolset`.
6. It puts the header bytes back. The editor log must hold `Re-registered Toolset TurboMCP.TurboMCPReadToolset after its class was reinstanced` and `TurboMCP call recording installed again on N toolset(s)`.
7. It calls the read tool three more times. Each call must write one start record and one end record. Two wrappers would write two of each.
8. It stops the editor, copies the call log, compares the engine BuildId and the engine UnrealHeaderTool outputs with their state before the build, and deletes `.local/s7`.

`Tools/test-live-coding-harness.py` (offline tier) checks the header patch against the real header, the probe names, the environment, the log parsers, the scan of the engine outputs and the runner profile.

### Results

| Run | Commit | Result |
| --- | --- | --- |
| `985351f6` | `8d1b1953` | Pass. Build: 274 actions in 31 s. Live Coding: `Result: Success` 28 s after the start, "1 class changed, 17 classes unchanged, 162 functions remapped". The registry replaced the read toolset, and the recorder wrapped it again (1 toolset). The call before the reload and the three calls after it each wrote one start and one end record. Engine BuildId `8fb3a0ed` at the start and at the end. The candidate tree did not change. |
| `e0edb1e8` | `8d1b1953` | Build refused (`FailedDueToEngineChange`): the build would compile the engine module NetCore again. No editor started. |
| `d719d480` | `c59e6cc7` | Build refused, as in `e0edb1e8`. The new check names the cause: the build changed `Engine/Intermediate/Build/Win64/UnrealEditor/Inc/NetCore/UHT/NetCore.init.gen.cpp`. |

### Engine BuildId change

The probe changes engine generated code, and that changes the engine BuildId at the next build of another target. `-NoEngineChanges` protects the engine binaries only.

- The first UnrealHeaderTool pass of a new target reads every engine module. It rewrites an engine output when its text differs. Two such passes of the probe target gave two different NetCore package hashes (`0xFC36040C` at 05:34 UTC, `0x7A7616C1` at 05:48 UTC) with no NetCore source change. The per-header outputs of NetCore did not change. The cause in UnrealHeaderTool is not known.
- The rewritten file is newer than the NetCore object. The next build of any target compiles NetCore again and gives every engine manifest a new BuildId.
- Timeline: BuildId `8fb3a0ed` until 05:33 UTC. A build of `TurboMCPTestEditor` in the `integ` worktree at 05:33 UTC, after run `985351f6`, compiled NetCore again: BuildId `e97ba58d`. Run `e0edb1e8` rewrote the file, and the runner build of the `integ` run `55344972` compiled NetCore again: BuildId `324998ad`. Run `d719d480` rewrote the file again, and the next build of the `integ` test project at 05:49 UTC compiled NetCore again: BuildId `5d949ab0`.
- Run `985351f6` passed `-NoEngineChanges`, so its build did not rewrite the file. Its Live Coding compile is the probable source of the change of 05:33 UTC. That run had no check of the engine outputs yet.
- The package of run `16cd476f` has BuildId `8fb3a0ed`. It does not load in the engine as it is now.

The tool now fails when the build or the Live Coding compile changes an engine UnrealHeaderTool output, and it names the files. It does not restore engine files. Run the `live-coding` profile before the package build of a candidate, or accept a NetCore compile and a new BuildId at the next build.

## Host capture fix and final gate (2026-12-21, eighth pass)

Engine: `C:\Dev\UE_5.9`, commit `3eff67728f3a`. The environment is the environment of the fourth pass. The pass fixes the open S1 defects, then runs the gate on one tree in this order: the `live-coding` profile, the build, the sweep, the compiler gate, the offline gate, the package and the consumers.

### Changes

| Commit | Change |
| --- | --- |
| `82f423eb` | Fix: ten edit paths required their own transaction at depth 1, so they refused every call inside a host undo capture: `EditTurboMCPDelegateRetarget`, the edit tools of `Run` in `TurboMCPGraphRefactorTools.cpp` (Connect, SplitValue, Sequence, Remove, BindFunction, BindNewEvent), `EditTurboMCPBatchEdit` and the repoint core that it joins, `EditTurboMCPGraphSwapCall` (`ApplyCore`), `EditTurboMCPGraphRepoint`, `EditTurboMCPGraphCopy`, `EditTurboMCPLocalVars` and `EditTurboMCPDataTableRows`. The pin default rollback and the joined graph append had the same check. Each path now compares the depth with `TurboMCPTransactionGuard::OwnedTransactionDepth()`: 2 inside a capture, 1 everywhere else. The search for the check found six paths more than the four of the S1 record. |
| `82f423eb` | Fix: inside a capture, `FTurboMCPRollback::EndAndUndoActiveTransaction` logged `Rollback refused` and could end the capture step when the caller had no own transaction. It now returns false with no change. Each rollback that did not run calls `TurboMCPTransactionGuard::NoteHostUndo()`, and the call recorder adds one line to the answer: `host_undo: the call runs inside the undo capture of the host, so use the undo of the host`. The graph replace answer uses the same line. Outside a capture nothing changes. |
| `179947df` | `TurboMCP.HostCapture.UndoCapture` part d: each fixed path runs once in a capture and once from an MCP client. Part b2 checks the host undo note. |
| `ced08852` | `Tools/live-coding-recorder.py`: a change of engine generated code by the probe editor and the Live Coding compile is a notice that names the files. A change by the probe build stays a failure. |
| `b8f4c961` | `docs/audit/capabilities.json` for plugin tree `a9566fb0`. `site/tools.json` has no change. |

The plugin tree changes from `a6d49320` to `a9566fb0`.

### Host capture results

`TurboMCP.HostCapture.UndoCapture` passes in run `368701bb` (uncommitted tree of `82f423eb` and `179947df`; the run status is failed because a document changed during the run) and in run `e8b98c55` of the sweep on `b8f4c961`. Each row of part d is one capture case and one MCP client case.

| Path | Tool of the case | Capture case | MCP client case |
| --- | --- | --- | --- |
| Create Event retarget | `EditTurboMCPDelegateRetarget` | Pass | Pass |
| `Run` of the refactor tools | `EditTurboMCPGraphConnect`, `EditTurboMCPGraphRemove` | Pass | Pass |
| Batch edit and the joined repoint core | `EditTurboMCPBatchEdit` | Pass | Pass |
| Call swap (`ApplyCore`) | `EditTurboMCPGraphSwapCall` | Pass | Pass |
| Repoint | `EditTurboMCPGraphRepoint` | Pass | Pass |
| Graph copy | `EditTurboMCPGraphCopy` | Pass | Pass |
| Local value promotion | `EditTurboMCPLocalVars` | Pass | Pass |
| DataTable rows | `EditTurboMCPDataTableRows` | Pass | Pass |

A capture case passes when the edit succeeds with no `host_undo` line, the capture holds one closed step, the editor undo history does not change, and one host undo restores the state of every graph (nodes, positions, pins, defaults, links, delegate functions, local variables) or the table text. A client case passes when the edit adds one TurboMCP editor transaction, and one editor undo restores the same state. Part b2 checks that a failed append inside a capture leaves the host undo note and logs no error. A failure answer with the `host_undo` line through the recorder has no runtime case: no edit tool fails after a change on demand.

### S7 Live Coding probe

| Run | Commit | Result |
| --- | --- | --- |
| `31f9bfea` | `179947df` | Every S7 check passes: Live Coding `Result: Success`, the registry replaced the read toolset, the recorder wrapped it again, and each of the three calls after the reload wrote one start and one end record. The run fails on one check: the probe editor and the Live Coding compile rewrote `NetCore.init.gen.cpp`. The engine BuildId did not change. `ced08852` makes this change a notice. |
| `c2597ccf` | `ced08852` | Build refused (`-NoEngineChanges`): the probe build rewrote `NetCore.init.gen.cpp` to the hash `0xFC36040C`. No editor started. |
| `78f7cdd9` | `ced08852` | Pass. Probe build with no engine change, Live Coding `Result: Success` with "1 class changed, 17 classes unchanged, 162 functions remapped", the read toolset replaced and wrapped again (1 toolset), one start and one end record for the call before the reload and for each of the three calls after it. No engine generated code changed. Engine BuildId `674d535d` at the start and at the end. |

Engine BuildId timeline of this pass: the first build with the fix compiled NetCore again, and the engine BuildId was then `fe82cbd1`. After run `31f9bfea`, a build compiled NetCore again: `653a4e17`. After run `c2597ccf`, a build compiled NetCore again with the probe hash: `674d535d`. Run `78f7cdd9` then found no difference, and the gate build after it was up to date. Every later step of this pass ran on BuildId `674d535d`.

### Gate results

Build: `Build.bat TurboMCPTestEditor Win64 Development` on `ced08852` after run `78f7cdd9`: up to date, zero errors, zero warnings. The build of the fix compiled the changed files and the module with zero errors and zero warnings (MSVC 14.50.35739).

| Run | Commit | Suites | Result |
| --- | --- | --- | --- |
| `29a6a9ee` | `b8f4c961` | 37: the suites of run `71cf9387` | 37 passed |
| `9e961328` | `b8f4c961` | 36: the suites of run `1859175e` | 36 passed |
| `8b9f72f2` | `b8f4c961` | 35: the suites of run `e63359bf` | 35 passed |
| `87fd3456` | `b8f4c961` | 36: the suites of run `ffbb1cf9` | 35 passed, test-widget-persistence blocked (expected) |
| `e8b98c55` | `b8f4c961` | 2: test-host-capture, test-mcp-media-runtime | 2 passed |
| `fbb0607d` | `b8f4c961` | 8: the V1 gate suites | 8 passed |

Result: all 146 catalogued engine suites on plugin tree `a9566fb0`, 145 pass and 1 blocked by design (test-widget-persistence, until R04-FOLLOWUP-PERSISTENCE). The four large requests use the suite lists and the order of the fourth pass. The two suites that need a rendering editor run in their own request, as in run `dde7e2d8`. Each runner build was up to date, with zero errors and zero compiler warnings. The V1 gate request passed at the first attempt.

Compiler gate: `python Tools/compile-matrix.py --full` on a clean tree at `b8f4c961` (plugin tree `a9566fb0`), matrix `e205c4ea`, report `.local/compile-matrix/e205c4ea45ac495c88ffc5937c0e343c/report.json`: pass. Leg A MSVC 14.50 (runner build `5d67d861`, up to date; the build of the fix compiled the same plugin code with MSVC 14.50.35739), leg B MSVC 14.44.35229 (266 translation units), leg C clang-cl 22.1.3 (266 translation units). Each leg has zero errors and zero warnings. The new translation unit is `TurboMCPHostCaptureTest.cpp`.

Offline gate: `python Tools/validate.py` on `b8f4c961`, with Windows PowerShell 5.1 first on `PATH` as `pwsh.exe` (validation `869465af`): 52 of 52 entries pass. The new entry since validation `e9ee9b0b` is test-live-coding-harness.

### Package and clean consumers

Before the package, the archive of run `16cd476f` moved from `release/artifacts` to `D:\Dependencies\TurboMCP_59\package-out\superseded\`. The consumer request ran directly after the package request, with no other build between them. The engine BuildId was `674d535d-cb17-41cd-a3a0-73ee188064d6` before the package, after it and after the consumer phases. The archive and its manifest are also in `D:\Dependencies\TurboMCP_59\package-out\rc-b8f4c961\`.

| Run | Commit | Profile | Result |
| --- | --- | --- | --- |
| `a6dc7473` | `b8f4c961` | package | Pass. BuildPlugin with `-NoCompile`, 271 compile actions, zero errors, zero warnings. |
| `44d17c65` | `b8f4c961` | consumer | Both phases pass on the archive of `a6dc7473`: bp-only (285 s) and cpp (299 s). |

Package of run `a6dc7473`:

| Item | Value |
| --- | --- |
| Archive | `TurboMCP-2.0.0-Win64-UE5.9.0-b8f4c9617bcd-a6dc747351e949128f67c69cdafbf939.zip` |
| Size | 42567316 bytes, 406 files with the PDB |
| SHA-256 | `447023a1a93ad52bd2f4f51db06e166fe207c9a58e3043231c981fa1865ce1c8` |
| Manifest SHA-256 | `3ad84f2be022d78940d95d2f1e60015929c9436a4ff9e7875d58093b0ad52f7c` |
| Source | `b8f4c961`, plugin tree `a9566fb0` |
| Module BuildId | `674d535d-cb17-41cd-a3a0-73ee188064d6`, equal to the engine at the package and the consumer runs |
| DLL SHA-256 | `2cfdc5b0fb605c6c454fdeb717c7d26a1f0e3623cb70b10fb1ca7fc6f44e1e57` |
| Tree check | `python Tools/binary_package.py --tree <stage>/build/TurboMCP --commit b8f4c961 --engine-version 5.9.0 --engine C:/Dev/UE_5.9`: PASS, 406 files, 34 build products. The `build_products` notice is still pending. |

The DLL is built on a source engine. It loads only in the engine binaries with that BuildId. It does not load in a Launcher 5.9.0 installation or in another source build. A public archive needs a build on a Launcher 5.9.0 installation.

The consumer phases check the exact archive and manifest hashes, install 406 files, load `UnrealEditor-TurboMCP.dll` from the project plugin folder (the DLL hash of the archive), and run `ReadTurboMCPAssetDescribe` and `EditTurboMCPFunctionLibraryCreate` (create, then a refused duplicate). The C++ phase builds the consumer module and loads `UnrealEditor-ConsumerCpp.dll` as well. Port 8000 and port 18000 were free after the request.

This package and these consumer runs replace run `16cd476f` and run `126a2066` as the evidence of E9 and E10. The archive has one file more than the archive of run `16cd476f`: the source of `TurboMCPHostCaptureTest.cpp`.

## Open items

- Closed on 2026-12-19: the port 8000 interference. The runner editor serves MCP on port 18000 (`5fc9d1ff`); test-graph-append and test-node-search-json pass with no `socket_send_failure`.
- Closed on 2026-12-19: test-vision-workflow (#70). A test defect, the same on `origin/main` and not a regression of the node type ID work; fixed in `bb00024c`. See [the second pass](#full-engine-sweep-on-590-release-2026-12-19-second-pass).
- Closed on 2026-12-19: `DefaultEditor.ini`. No setting stops the write; the runner restores the file and names it in the run report (`1ca0c258`).
- Closed on 2026-12-19: the test drift of test-capture-asset, test-capture and test-panel (`66e78725`, `558d4015`).
- Closed on 2026-12-19: `Tools/make-test-widget.py` ran on 5.9.0 through test-native-widget-toolset, and a native `DataTableToolset` row write over MCP leaves no undo entry (test-native-datatable-undo).
- Closed on 2026-12-19: the fixture admission on 5.9 and the access violation of test-widget-roundtrip, as recorded by the first pass.
- Closed on 2026-12-19: the failures of the second pass. The final sweep on `0bc18010` gives 142 pass, 1 fail and 1 blocked of 144 engine suites. All 12 suites of the second pass that had test or runner drift pass, and test-graph-swap-call passes on the committed acceptance asset. See [the third pass](#final-verification-on-590-release-2026-12-19-third-pass).
- Partly closed on 2026-12-20: test-tidy-loop-cascade passes after `442b8f73` (run `9d334167`). Issues #6 and #7 are partly resolved: a visual acceptance of the full cascade is still open. test-widget-persistence stays blocked by design until R04-FOLLOWUP-PERSISTENCE.
- Closed on 2026-12-19: the committed `TestProject/Content/Tests/TurboMCPAcceptance.uasset` was older than `Tools/make-acceptance-asset.ps1`. `3eb882ec` rebuilt it on 5.9.0. It still compiles with 7 errors by design (value cycles for the cycle guard of the reader).
- Closed on 2026-12-21: S7. The `live-coding` runner profile builds a probe project whose folder name is its project name. In run `985351f6` a Live Coding reload replaced `UTurboMCPReadToolset`, the recorder wrapped the replacement again, and each call after the reload wrote one start record and one end record. See [the seventh pass](#s7-live-coding-probe-2026-12-21-seventh-pass). Run `78f7cdd9` of the [eighth pass](#host-capture-fix-and-final-gate-2026-12-21-eighth-pass) passes again on plugin tree `a9566fb0`, with no change of engine generated code.
- Partly closed on 2026-12-21: the probe runs changed the engine generated code of NetCore, and builds after them gave the engine new BuildIds (`8fb3a0ed`, then `e97ba58d`, `324998ad` and `5d949ab0`). The package of run `16cd476f` does not load in the engine as it is now. See [Engine BuildId change](#engine-buildid-change). The eighth pass runs the `live-coding` profile first and builds after it. The package of run `a6dc7473` has the engine BuildId `674d535d` of the package and the consumer runs. Open: the UnrealHeaderTool output of NetCore differs between targets with no source change, and the cause is not known. A later probe run or a build of another target can change the engine BuildId again, and the package then no longer loads in that engine.
- Closed on 2026-12-21: S1, B2 and B3 pass at run time (run `dde7e2d8`), and the S1 defects are fixed: every edit path that owns its transaction runs inside a host undo capture, and every failure answer in a capture names the host undo (`82f423eb`, run `e8b98c55`). See [the eighth pass](#host-capture-fix-and-final-gate-2026-12-21-eighth-pass). Not covered: the record store rollback of the AI Assistant (`FAgentUndoManager`), and a run of the AI Assistant itself. The host undo of the check stands in for them.
- Closed on 2026-12-20: `Tools/package-plugin.ps1` runs on Windows PowerShell 5.1. `python Tools/validate.py` passes 51 of 51 with 5.1 as `pwsh` (52 of 52 in validation `869465af` of the eighth pass), the package profile and both consumer phases pass. See [the package section](#package-and-clean-consumers-2026-12-20). A run with PowerShell 7 itself did not happen on this machine; GitHub Actions runs the offline gate with PowerShell 7.
- Closed on 2026-12-21: the compiler gate (E3). Matrix `c58841ab` passes three legs with zero errors and zero warnings, after the clang-cl warning fixes. See [the fifth pass](#compiler-gate-and-sweep-on-the-final-plugin-tree-2026-12-21-fifth-pass). Matrix `e205c4ea` passes again on plugin tree `a9566fb0`. See [the eighth pass](#host-capture-fix-and-final-gate-2026-12-21-eighth-pass).
- Closed on 2026-12-21: the package and the consumer runs on the final plugin tree `a9566fb0` (package `a6dc7473`, consumer `44d17c65`). See [the eighth pass](#host-capture-fix-and-final-gate-2026-12-21-eighth-pass). They replace package `16cd476f` and consumer `126a2066` of plugin tree `01ea4a51` ([the sixth pass](#package-and-clean-consumers-on-the-final-plugin-tree-2026-12-21-sixth-pass)).
- Open: the package DLL is built on the source engine and loads only in that engine build. A Launcher 5.9.0 build and its consumer runs are still needed for the public archive.
- Engine fact for the owner: the 5.9.0 registry refuses an unknown parameter name and a missing parameter without a C++ default. A client must send the exact parameter names.
- The Windows prompt about an unverified publisher of `UnrealEditor.exe` did not appear in the runs of 2026-12-19.
