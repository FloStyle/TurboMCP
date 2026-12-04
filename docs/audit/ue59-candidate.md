# Unreal 5.9 candidate branch

[Unreal 5.9 planning](../engine-compatibility.md)

Branch: `codex/ue59-preparation`. Target: tag `5.9.0-preview-2`. This branch joins the 5.9 pull request branches, so that one build and one test session cover all of them. It does not change the supported baseline (5.8.4) and does not claim 5.9 support.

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
| test-agent-help | Fail: 2 checks about index totals and the read toolset count | Pass |
| test-save-undo-workflow | Fail: the fixture admission (`execution_runtime.py --authorize`) refuses with "not a live ancestor" | Pass |
| test-widget-roundtrip | Fail: the editor stopped with an access violation (address 0x28) after it compiled the test widget Blueprints | Not run |
| test-capture-asset | Fail: 8 checks | Not run |
| test-panel | Fail: 1 check | Fail: the same check, a test defect on main |
| test-capture | Fail: 6 checks | Fail: the same checks, test drift on main |

The 5.9 MCP server renames the meta-tool `describe_toolset` to `describe_toolsets` (a `toolset_names` list and `include_schemas`), and adds `describe_tools`. The audit did not list this. `Tools/tmcp.py` and the plugin help now use the meta-tool that the server offers.

## Open items

- The access violation in test-widget-roundtrip on 5.9. Read the minidump with symbols.
- The fixture admission refusal of test-save-undo-workflow on 5.9: find out whether the process ancestry or the token differs in the editor's child process.
- The two index checks of test-agent-help on 5.9, and a 5.8.4 run of test-capture-asset to compare.
- S7: the recorder fix for the Live Coding replacement is on this branch. Test it with a Live Coding reload of a TurboMCP toolset class. See the [safety and overlap review](ue59-safety-and-overlap-review.md).
- `Tools/make-test-widget.py` uses the native `UMGToolSet` tools, so it does not work on 5.9.
- The rest of the 5.9 test session: media blocks, null values, undo capture and fixtures.
