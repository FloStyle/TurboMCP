# Unreal 5.9 candidate branch

[Unreal 5.9 planning](../engine-compatibility.md)

Branch: `codex/ue59-preparation`. Target: tag `5.9.0-preview-2`. This branch joins the 5.9 pull request branches, so that one build and one test session cover all of them. It does not change the supported baseline (5.8.4) and does not claim 5.9 support.

## Contents

| Branch | Pull request | Items |
| --- | --- | --- |
| `fix/ue59-phase1-compat` | [#55](https://github.com/FloStyle/TurboMCP/pull/55) | C1, C8, C9 |
| `feat/ue59-access-mode` | [#54](https://github.com/FloStyle/TurboMCP/pull/54) | B1 |
| `feat/ue59-adapters` | None yet | C2, C4, C5, B2, B3, the B5 filters and the S1 capture guard |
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
| 2026-12-02 | First run stopped before the compile: the test project enabled `UMGToolSet`. Fixed on this branch. Second run started. |

## Open items

- S7: the Live Coding replacement of the recorder wrapper. See the [safety and overlap review](ue59-safety-and-overlap-review.md).
- `Tools/make-test-widget.py` uses the native `UMGToolSet` tools, so it does not work on 5.9.
- The 5.9 test session: recorder lifecycle, discovery and schema, media blocks, null values, undo capture, dirty state and fixtures.
