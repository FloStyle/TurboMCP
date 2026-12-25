# Verification layers

`python Tools/validate.py` runs the explicit offline tier from catalog.json, serially, with deadlines, logs and exit codes. It does not discover an engine or start an editor. PowerShell and Git are required by infrastructure tests. Tests still have stable Tools/test-* entry points to preserve existing runner imports and task references.

Use `python Tools/execute-tests.py --profile engine --suites <name> --execute` for the engine tier; the supervisor builds first and owns the editor and fixtures. A catalog entry is inventory, not evidence that a test passes. Tests/acceptance.json defines product release cases; its required, unmapped cases block a release. The owner-approved V1-* gates cover the current tool set. The original 97 extended specifications remain tracked under #33; they are not declared passed. Source guards, mocked tests, a compile, and native smoke each prove different things.

`test-ownership.py` runs the real `build.ps1` against a stub engine, not against Unreal. No routine offline test may conditionally start an engine.

For a v1 candidate: reconcile all required acceptance IDs to exact test selectors, record source and binary identity, run each required case, test a fresh public export in a clean project, then validate the release evidence. A skipped, blocked, timed-out or missing case does not pass. A suite prints one `  SKIP <check>` line for each check that it could not run; the runner shows the count in its summary and in `skippedChecks` of `manifest.json`.

See the [infrastructure review and execution gate](../docs/audit/infrastructure-review.md) for bounded local checks and remaining engine-dispatch requirements.
