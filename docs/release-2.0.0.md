# 2.0.0 release plan

Status: in preparation. Not released. The evidence below is pending, and `release/status.json` records `readiness: not_ready`.

[Releases](https://github.com/FloStyle/TurboMCP/releases) | [Issue map](github-issues.md) | [1.0.0 record](release-1.0.0.md) | [Engine compatibility](engine-compatibility.md)

## Owner decisions: 19 December 2026

- The next release is version 2.0.0. It is a major version.
- Its only supported engine is the Unreal Engine 5.9.0 source build: tag `5.9.0-release`, commit `3eff67728f3af055923319b71972e86b39cc77bd`. `engine.lock.json` pins this commit.
- Unreal 5.8.4 is no longer the pinned and verified engine. TurboMCP 1.0.0 stays the release for 5.8.4.
- The 5.8 branches of the version adapters (`TURBOMCP_UE59_OR_LATER` in `Public/TurboMCPEngineCompat.h`) stay in the source as unverified code. Their removal is follow-up debt.

Support stays limited to Windows and a source build. Launcher (installed) engines are not certified.

## Scope

2.0.0 is the candidate branch `codex/ue59-preparation` and the release records of this change. The branch contains two groups of work.

The binary package (a prebuilt DLL in the plugin ZIP) has its own record: [2.0.0 binary package](release-2.0.0-binary.md).

### Unreal 5.9 support

| Change | Commits on the candidate branch |
| --- | --- |
| Access mode (`AIAccessMode`) on every TurboMCP tool (B1) | `e2a0eb33` |
| Call recorder identity, MCP server settings for both setting modules, test project without `SemanticSearchToolset` (C1, C8, C9) | `fc38f715` |
| Version adapters for the recorder, the panel and the build modules (C2, C4, C5) | `a74b10da` |
| Client handling of 5.9 image blocks and JSON `null`, safety filters for the 5.9 native tool names (B2, B3, S2) | `96073c09` |
| TurboMCP edits inside a 5.9 host undo capture (S1) | `0dab2c6b` |
| Recorder wrapper after a 5.9 Live Coding replacement (S7) | `12f0540c` |
| The two compile errors of the first 5.9 build | `584d3fec` |
| Widget edits through `UWidgetBlueprintEditorSubsystem` instead of the deprecated helper | `e00c8e65` |
| The 5.9 meta-tool `describe_toolsets`, TurboMCP toolsets first in the tool index | `f2f0af90`, `d79dccfb` |
| Test runner on a compatibility engine, then the pin change of this record | `8e148c6d`, `800b4eeb`, `41088ce8` |

### Fixes and new tools from the field reports of December 2026

The issues stay open on GitHub until the evidence below exists. This table does not close them.

| Issue | Change | Main commits |
| --- | --- | --- |
| [#56](https://github.com/FloStyle/TurboMCP/issues/56) | The trace subscribes to engine events only while a point is armed. | `4c092b8b` |
| [#57](https://github.com/FloStyle/TurboMCP/issues/57) | Trace arm resolves the long and the short node ID form. | `2a192794` |
| [#58](https://github.com/FloStyle/TurboMCP/issues/58) | A DataTable row write refreshes the composite data tables that include the table. | `6b9d4fe8` |
| [#59](https://github.com/FloStyle/TurboMCP/issues/59) | The per-call log capture receives the lines on the calling thread. | `ad847b46`, `26b52cbf` |
| [#60](https://github.com/FloStyle/TurboMCP/issues/60), [#66](https://github.com/FloStyle/TurboMCP/issues/66) | A failed save and a read-only package file give a save result. They no longer stop the editor. | `17e8350d`, `596fd976` |
| [#61](https://github.com/FloStyle/TurboMCP/issues/61) | Module shutdown removes the focus guard, the play check hooks and the trace subscription. | `fa5ac566`, `24e932d1` |
| [#62](https://github.com/FloStyle/TurboMCP/issues/62) | The play check locks its records, closes the capture at session end, and times from the start. | `ea4d2a91` |
| [#63](https://github.com/FloStyle/TurboMCP/issues/63) | TurboMCP transactions have a stable context. More write tools give one undo step. | `471918a9`, `4e0be3f9`, `6eea1990`, `1df1d70e`, `3361602f`, `59cf7444`, `1b954fc7` |
| [#64](https://github.com/FloStyle/TurboMCP/issues/64) | Every graph tool applies one node identity rule. | `1fe8b28a` |
| [#65](https://github.com/FloStyle/TurboMCP/issues/65) | Lower cost of the editor log device. The asset editors stay as they were after an asset editor capture. | `24e787d7`, `e95d748b`, `370afdb8` |
| [#67](https://github.com/FloStyle/TurboMCP/issues/67) | New checked property write with read-back: `PreviewTurboMCPPropertyValues`, `EditTurboMCPPropertyValues`. | `9a87bb0d`, `164efbd6`, `a053ff4f` |
| [#68](https://github.com/FloStyle/TurboMCP/issues/68) | `EditTurboMCPAssetDelete` accepts a Blueprint, names the checkout step and names the other asset of a package. | `c21fba86`, `fd46bdd1` |
| [#69](https://github.com/FloStyle/TurboMCP/issues/69) | The variable remove scan follows class inheritance and redirectors, up to 4096 packages. | `accfcac9`, `8a8d647e`, `1b869362` |
| [#70](https://github.com/FloStyle/TurboMCP/issues/70) | Bound events and dispatcher nodes get creation IDs with their class. | `f2be9f3d` |
| [#71](https://github.com/FloStyle/TurboMCP/issues/71) | `EditTurboMCPWidgetAdd` and its preview set parent-slot fields. | `1e8a12a1`, `be22e588` |
| [#72](https://github.com/FloStyle/TurboMCP/issues/72) | One play-session rule for all TurboMCP read tools. | `bf85f67c` |
| [#73](https://github.com/FloStyle/TurboMCP/issues/73) | `ReadTurboMCPNodeFind` searches a folder or the project, and matches a quoted phrase. | `8788acc5` |
| [#74](https://github.com/FloStyle/TurboMCP/issues/74) | Smaller output: a DataTable `rows` include, a tool help name listing and one-tool schema, the overlap count of graph append. | `6f7c9586`, `6dd4964e`, `f4819c5c` |
| [#75](https://github.com/FloStyle/TurboMCP/issues/75) | The compile result states that an engine ensure fired. | `5dfd480a` |
| [#76](https://github.com/FloStyle/TurboMCP/issues/76) | New tools: `PreviewTurboMCPBlueprintCreate`, `EditTurboMCPBlueprintCreate`, `PreviewTurboMCPAssetDuplicate`, `EditTurboMCPAssetDuplicate`. | `0e718297` |

Other commits on the branch: the compile matrix gate (`4f8fa48a`), the read-only mode design (`33a1b4a8`), screen capture with several play worlds (`8f6ec182`, refs #8), the play-state check name in the edit refusal (`5256de22`, refs #4), Windows PowerShell 5.1 for the editor launcher and the suite runner (`66ff4e90`), and execution-context refusal messages (`9fa12aa6`, `66bb67dd`, `504046c2`, `fe2d067d`, `d09d0283`, `9d0ce026`), the tidy drop channel between a loop node and its body box (`442b8f73`, refs #6 and #7), the package helper on Windows PowerShell 5.1 (`36af1957`, `71abe6a0`, `80e8c7be`), the consumer harness on 5.9 (`aafca07b`, `3180a123`, `ab7b5c8c`, `af339709`), the compile matrix on 5.9 (`80458c15`, `afce54b4`, `2411c4b0`, `0d48356b`, `5ed663b5`, `ff3c7fb1`), and the fixes of the 69 clang-cl warnings (`a1697d9e`, `3afabeec`, `7856a260`, `02ac762a`, `6015b884`).

## Behavior changes that a user must know

Engine:

- TurboMCP 2.0.0 supports Unreal 5.9.0 only. Use TurboMCP 1.0.0 on Unreal 5.8.4.
- The 5.9 MCP server describes toolsets with `describe_toolsets`, which takes a `toolset_names` list. `describe_toolset` of 5.8 does not exist on 5.9.
- Every TurboMCP tool declares an access mode. `Read*`, `Look*` and `Preview*` tools are `Read`. A host can use the mode to decide which calls need approval.
- On 5.9 the engine has its own widget tools in `UMGEditor.WidgetBlueprintEditorSubsystem`. See [the widget correction](audit/ue59-safety-and-overlap-review.md#correction-of-2026-12-19-widget-tools-in-unreal-590).

Tools:

- `EditTurboMCPVariableRemove` refuses event dispatchers and delegates. Its reference check cannot see dispatcher call, bind and bound-event nodes. `EditTurboMCPVariableRename` keeps its dispatcher refusal.
- `ReadTurboMCPNodeFind` has the default scope `auto`. An empty `Asset` searches the project. An existing content folder searches that folder. Any other value names one asset. A double-quoted phrase in `Words` is one term. An unterminated quote is refused.
- During a play session, `ReadTurboMCPDataAssetProperty` and the other reads of named assets run. `ReadTurboMCPNodeFind` and `ReadTurboMCPWidgetInventory` are refused, because they can load many packages. See [Reads during a play session](user/tools.md#reads-during-a-play-session).
- The per-call log capture now receives the log lines. Compile, widget preview, play invoke and reparent results can now report warnings and errors that 1.0.0 did not report. The compile result also gives the engine ensure count.
- Trace arm needs the node in a loaded graph. It accepts the long and the short node ID form, and refuses an ID that matches no node or several nodes.
- `EditTurboMCPAssetUndo` accepts only a transaction with the TurboMCP context. Inside a 5.9 host undo capture it refuses, because the host owns the undo.
- A failed save and a read-only package file give a failed save result. They do not stop the editor.

New tools and inputs:

- `PreviewTurboMCPPropertyValues` and `EditTurboMCPPropertyValues`: several class default or designer widget property values in one transaction, with read-back.
- `PreviewTurboMCPBlueprintCreate` and `EditTurboMCPBlueprintCreate`: a Blueprint or Widget Blueprint from a native parent class.
- `PreviewTurboMCPAssetDuplicate` and `EditTurboMCPAssetDuplicate`: a copy of one asset with the editor duplicate operation.
- `EditTurboMCPWidgetAdd` and its preview: an optional `SlotFieldsJSON` object of parent-slot fields. An unknown field is refused by name.
- `ReadTurboMCPToolHelp`: `ToolName=names` lists every tool of one toolset, and `ToolName=schema:<tool>` gives the full schema of one tool.
- `ReadTurboMCPDataTable`: a `rows` include value.

## Evidence

Items E2, E4 and E8 have evidence of 2026-12-19. E3, E5 and E6 have evidence of 2026-12-21 on the final plugin tree `01ea4a51` (commit `5df93b33`). E1, E9 and E10 have evidence of 2026-12-21 on the same plugin tree, on a source build, with the limits that their rows state. E7, E11 and E12 are pending. The 5.9.0-preview-2 runs in [the candidate record](audit/ue59-candidate.md) used an earlier engine and earlier commits. They are not 2.0.0 evidence.

The test owner fills each item with the run ID, the source commit, the engine commit and the result. A failure stays in the record until a fix or an owner decision resolves it.

| # | Item | Evidence |
| --- | --- | --- |
| E1 | Offline gate: `python Tools/validate.py` on the final commit, with PowerShell 7 present. | 2026-12-21 on `3debad70` (plugin tree `01ea4a51`) with Windows PowerShell 5.1 as `pwsh` (validation `e9ee9b0b`): 51 of 51 entries pass. 2026-12-20 on `af339709` with Windows PowerShell 5.1 as `pwsh` (validation `b38d8841`): 51 of 51 entries pass. `36af1957` and `71abe6a0` make `Tools/package-plugin.ps1` run on Windows PowerShell 5.1 and keep the PowerShell 7 code path. PowerShell 7 is not installed on this machine; GitHub Actions runs the same gate with PowerShell 7. Earlier: 50 of 51 on `0bc18010` (validation `2f815516`), test-execution-runtime failed on the PowerShell 7 APIs. |
| E2 | Build on the pin: `python Tools/execute-tests.py --profile build --execute` with `Tools/doctor.py` on commit `3eff67728f3a`. Zero errors. Record the warning count. | 2026-12-19: build on engine commit `3eff67728f3a`, zero errors, zero compiler warnings, MSVC 14.50.35739. Plugin code of the final commit (plugin tree `7b8734fa`): `Build.bat TurboMCPTestEditor` on `79f6006f`, then the runner builds of the final sweep on `0bc18010` (runs `09f716bf`, `00bf8302`, `6e5b6937`, `c5588cca`), each up to date with no warning. `Tools/doctor.py` passed in each run. Earlier plugin tree `ac0d930e`: runs `a5a13011` and `536731ed`. 2026-12-21, plugin tree `6682b0f5`: `Build.bat TurboMCPTestEditor` on `b7a9f770` was up to date, and the runner builds of runs `782f291f`, `7a609fa6`, `934de607`, `4d59fe7a`, `8bc737cf` and `6be5a064` had zero errors and zero compiler warnings. 2026-12-21, plugin tree `01ea4a51`: build `5692cf3b` on `5ed663b5` compiled the 37 changed files with MSVC 14.50.35739, zero errors and zero warnings; the runner builds of the fifth pass were up to date with no warning. |
| E3 | Compiler gate: `python Tools/compile-matrix.py`, and `python Tools/check-toolchain.py --log <build log>` against the 5.9.0 `Windows_SDK.json`. | 2026-12-21, engine `3eff67728f3a`: `python Tools/compile-matrix.py --full` on a clean tree at `ff3c7fb1` (plugin tree `01ea4a51`), matrix `c58841ab`, report `.local/compile-matrix/c58841abbc28489db6d1b4cc94dd91fe/report.json`: pass. Leg A MSVC 14.50 (runner build `c5e797a8`, up to date; build `5692cf3b` compiled the same plugin tree with MSVC 14.50.35739), leg B MSVC 14.44.35229 (toolset 14.44.35207, 265 translation units), leg C clang-cl 22.1.3 (265 translation units). Each leg has zero errors and zero warnings in TurboMCP sources. The first clang-cl leg found 69 plugin warnings; `a1697d9e`, `3afabeec`, `7856a260`, `02ac762a` and `6015b884` fix them with no behavior change. Since `5ed663b5` the leg C report lists clang-cl diagnostics. See [the fifth pass](audit/ue59-candidate.md#compiler-gate-and-sweep-on-the-final-plugin-tree-2026-12-21-fifth-pass). 2026-12-19: `python Tools/check-toolchain.py --log <build log of plugin tree 7b8734fa> --engine C:/Dev/UE_5.9` passes: MSVC 14.50.35739 (family 14.50.35717) is preferred for 5.9.0. |
| E4 | Fixture admission on 5.9.0: the open refusal of the execution context (helper process and suite runner) in [the candidate record](audit/ue59-candidate.md#open-items) is resolved, or each affected suite is recorded as blocked. | Resolved 2026-12-19: test-save-undo-workflow and test-asset-recovery pass the admission on 5.9.0 (runs `2f441cf2`, `d71973c0`, `2c9c4e26`), and again on `0bc18010` (runs `c5588cca`, `09f716bf`). See [the candidate record](audit/ue59-candidate.md#results-on-590-release-2026-12-19). |
| E5 | Engine suites on 5.9.0: the catalogued engine suites (`Tests/catalog.json`, 144 engine entries) through `python Tools/execute-tests.py --profile engine --suites <suites> --execute`. Record each suite result. Name the suites that cover #56 to #76. | 2026-12-21, engine `3eff67728f3a`: all 144 catalogued engine suites ran on the final plugin tree, commit `5df93b33` (plugin tree `01ea4a51`), in four requests (runs `71cf9387`, `1859175e`, `e63359bf`, `ffbb1cf9`): 143 pass, 1 blocked. Earlier the same day on `b7a9f770` (plugin tree `6682b0f5`): runs `782f291f`, `7a609fa6`, `934de607`, `4d59fe7a`, with the same result. The block is test-widget-persistence, by design until R04-FOLLOWUP-PERSISTENCE. Each build had zero errors and zero compiler warnings. Each result is in [the candidate record](audit/ue59-candidate.md#compiler-gate-and-sweep-on-the-final-plugin-tree-2026-12-21-fifth-pass). This replaces the result of 2026-12-19 and 2026-12-20 on two commits (`0bc18010`, then run `9d334167` on `ab7b5c8c`). test-tidy-loop-cascade passes, but its suite states "baseline evidence checkpoint only; layout acceptance remains false": issues #6 and #7 are partly resolved, and a visual acceptance of the full cascade is still open. Suites for #56 to #76 pass: test-trace, test-play-check, test-compile-ensure, test-editor-log, test-save-undo-workflow, test-asset-recovery, test-batch-rollback, test-member-rename, test-datatable-quality, test-widget-add-slot, test-variable-dispatcher-refusal, test-blueprint-create, test-node-search-json, test-node-reader-output, test-tool-controls, test-agent-help. |
| E6 | Focused release fixtures: the fixtures of the V1 gates in `Tests/acceptance.json`, run again on 5.9.0 in one supervised request. | 2026-12-21, engine `3eff67728f3a`: run `81c5f6c9` on `5df93b33` (plugin tree `01ea4a51`) ran the eight V1 gate suites in one supervised request at the first attempt: all eight pass. Earlier the same day, run `6be5a064` on `b7a9f770` (plugin tree `6682b0f5`) ran the V1 gate suites test-replace-plan, test-graph-edit-workflow, test-graph-append, test-append-failure, test-call-log-sink, test-data-asset-create, test-datatable-rows and test-widget-roundtrip in one supervised request, with the command of `Tests/acceptance.json`. All eight pass. The request before it, run `8bc737cf`, failed only on test-replace-plan: the editor Home Screen connection check to `www.google.com` timed out during the first native test, and the suite refuses any engine warning. This is the network of this machine, see [the candidate record](audit/ue59-candidate.md#sweep-on-one-tree-2026-12-21-fourth-pass). Earlier: runs `a5a13011` and `715d56a3` (2026-12-19) on older plugin trees. |
| E7 | 5.9 runtime checks from [the safety and overlap review](audit/ue59-safety-and-overlap-review.md): the S1 host undo capture (success, failed edit, host undo, the same edits from an MCP client), the S7 Live Coding reload, and the B2 and B3 image and null results. | Pending. S7: not verified at run time. On 2026-12-21 a test harness on `b7a9f770` with uncommitted edits started a Live Coding compile in the runner editor (runs `02b85ffe`, `219fb0ed`). No class reloaded: 5.9.0 Live Coding maps the build virtual file system root by the `.uproject` name (`TurboMCPTest`), and UnrealBuildTool uses the folder name (`TestProject`), so Live++ finds no changed code in the project and plugin modules. No harness is committed. The cause and the three possible changes are in [the candidate record](audit/ue59-candidate.md#s7-live-coding-reload). S1, B2 and B3: verified at run time on 2026-12-21, engine `3eff67728f3a`, run `dde7e2d8` on `1a506ba9` (plugin tree `a6d49320`): test-host-capture and test-mcp-media-runtime pass. The suites near the changed code pass in run `0f0ac003`: test-graph-replace, test-replace-plan, test-append-failure and test-graph-append. S1: `TurboMCP.HostCapture.UndoCapture` calls the edit tools through the toolset registry with a capture buffer in the call context, as the 5.9 AI Assistant does. A successful edit and a graph replace each land in one capture step, and one host undo reverts each. A refused edit changes nothing, and the same capture accepts the next edit. A failure after a change leaves the capture open, and the host undo restores the graph. The same edit from an MCP client has its own TurboMCP transaction, and a foreign transaction still blocks it. The check found one defect: `EditTurboMCPGraphReplace` refused every call inside a capture and left its transaction open, fixed in `962ee3cc`. Open: four other edit paths still refuse inside a capture, before any change, and the host undo of the check stands in for the record store of the AI Assistant. B2: the native `Screenshot` answer has a text block, then one PNG image block whose URI the text holds; `tmcp.py` keeps the image. No TurboMCP tool returns an image: `LookTurboMCPCapture` answers with text only. B3: the native `ToggleWidgetAsVariable` answers `{"returnValue":null}`, and the client gives `null`. See [the candidate record](audit/ue59-candidate.md#s1-b2-and-b3-runtime-checks-2026-12-21). |
| E8 | Native widget toolset: `python Tools/make-test-widget.py` on 5.9.0. This run verifies the toolset name `UMGEditor.WidgetBlueprintEditorSubsystem`, the tool names and the inputs. Also record whether the 5.9.0 editor registers `CommonUIToolset`. | 2026-12-19: test-native-widget-toolset runs `Tools/make-test-widget.py` on a new Widget Blueprint in the 5.9.0 editor (runs `2f306d9c`, `59eee8a3`, `715d56a3`, and `6e5b6937` on `0bc18010`). `CreateWidgetBlueprint`, `CreateAndAddWidget` (a root canvas and two text blocks), `GetWidgets` (three widgets) and `ToggleWidgetAsVariable` work; the toggle answers JSON `null` and `bIsVariable` reads back `true`. The editor registers `CommonUIToolset.CommonUIToolset`, of 167 toolsets in all. |
| E9 | Package: `Tools/package-plugin.ps1` on the final commit. Record the ZIP name `TurboMCP-2.0.0-Win64-UE5.9.0-<commit>-<run>.zip` and its SHA-256. | Source-build evidence, 2026-12-21: `python Tools/execute-tests.py --profile package --execute`, run `16cd476f` on `be015a8a` (plugin tree `01ea4a51`, the final plugin tree), Windows PowerShell 5.1 as `pwsh`. BuildPlugin with `-NoCompile` (`80e8c7be`), 267 compile actions, zero errors, zero warnings. Archive `TurboMCP-2.0.0-Win64-UE5.9.0-be015a8a3485-16cd476f69694b9da9d214f4235ba126.zip`, 42399103 bytes, SHA-256 `edb4b7ef8568b30476f4123e0d4e9b3012517151871599da908c50458b02a431`, 405 files. Module BuildId `8fb3a0ed-7fac-435b-ba5b-1bd1b3c037a9`, equal to the engine. `python Tools/binary_package.py --tree` passes: 405 files, 34 build products. The DLL is built on the 5.9.0 source build and loads only in that engine build, not in a Launcher 5.9.0 installation. The public archive still needs a build on a Launcher 5.9.0 installation (see [Binary package](binary-package.md)). The `build_products` notice is still pending. The package of run `5ce32f63` (plugin tree `6682b0f5`) and the rehearsals on `0bc18010` and `ceca53e2` are replaced. |
| E10 | Clean consumers: the Blueprint-only and the C++ consumer on that exact ZIP. | Source-build evidence, 2026-12-21: consumer run `126a2066` on `be015a8a` with the archive and manifest of run `16cd476f`, directly after the package and with no other build between them. bp-only passes (286 s), cpp passes (302 s): exact hashes, 405 installed files, the packaged DLL loads, create and refused duplicate of the smoke asset, a four-action C++ consumer build. The engine BuildId stayed `8fb3a0ed-7fac-435b-ba5b-1bd1b3c037a9`. Harness drift fixed before the first pass: the cache path limit (`aafca07b`), the readiness time (`3180a123`), the 5.9 build with UBA (`ab7b5c8c`) and the 5.9 metadata format (`af339709`). See [the candidate record](audit/ue59-candidate.md#package-and-clean-consumers-on-the-final-plugin-tree-2026-12-21-sixth-pass). The same check on a Launcher 5.9.0 installation is still open. Consumer run `aff32985` (plugin tree `6682b0f5`) is replaced. |
| E11 | Owner approval: `release/status.json` with `readiness: ready`, `public_export_approved: true` and the validated plugin tree, committed before the final evidence. | Pending: an owner decision. `release/status.json` records `readiness: not_ready` and `public_export_approved: false`. E7 is open. E9 and E10 have source-build evidence only, of plugin tree `01ea4a51`. |
| E12 | Release gate: `python Tools/release-check.py --evidence .local/release/evidence.json` on the approved commit. | Pending: needs E11 and the evidence file of the approved commit. |

Open decisions for the owner and the test owner:

- Which acceptance gates apply to 2.0.0. `Tests/acceptance.json` still records the V1 gates and the 1.0.0 release scope.
- The proposals of [the widget overlap table](audit/ue59-safety-and-overlap-review.md#overlap-of-the-turbomcp-widget-tools).
- When to remove the 5.8 adapter branches.

See [release manager](release-manager.md) for the evidence format and the final gate.
