# Contributor workflow

[Documentation](README.md) · [Contributing](../CONTRIBUTING.md)

## Find the authoritative document

| Concern | Source |
| --- | --- |
| Agent workflow | [AGENTS.md](../AGENTS.md) |
| Behavioral requirements | [Architecture](architecture.md) |
| Engine baseline | [engine.lock.json](../engine.lock.json) |
| Execution order | [Roadmap](../ROADMAP.md) |
| Task inventory | [TODO.md](../TODO.md), generated from `todo/` |
| Release acceptance | [Tests/acceptance.json](../Tests/acceptance.json) |
| Release readiness | [release/status.json](../release/status.json) |

Use English for comments, documentation, tasks and commits. `Tools/check-language.py` checks candidate text, filenames and encoding. See the [language policy](language.md) for binary, history and semantic review limits.

## Prepare a task

Imported findings retain their original IDs. The [task review](audit/task-review.md) records current source findings, withdrawn diagnoses and remaining evidence. `Review: source-reviewed` is separate from `Readiness: ready`: a reviewed observation may still need a reproduction or approved repair specification. Read the current review before the folded historical evidence.

Use [the task template](../todo/TEMPLATE.txt) to record the problem, scope, dependencies, acceptance criteria and verification. A ready task must include:

- Current source references and the relevant engine APIs.
- A reproducible input or a concrete investigation question.
- Expected success, failure and refusal behavior.
- Ownership of affected files, subsystems and fixtures.
- Exact verification commands and an observable check for each acceptance criterion.

Resolve conflicts with the architecture and record the decision. Link duplicate findings to one primary task. Preserve withdrawn findings with an explanation. Include all facts needed to execute the task; it must not depend on unavailable private notes.

Only set `Readiness: ready` after this review. The integration owner approves new repair tasks and changes to execution order.

## Work independently

The integration owner supplies one reviewed assignment, approved base and clean isolated worktree per implementation worker. Claim the assignment before editing and limit the changes to its authorized paths. Use the [external agent workflow](external-agent-workflow.md) for the claim command, setup and read-only alternative in any harness.

Do not switch another agent's branch or edit its checkout. Queue overlapping file or fixture changes through the integration owner. Binary fixture conflicts require manual review.

Engine builds and editor tests need a shared schedule. Do not share an editor, port or build output between workers. Use Tools/execute-tests.py: its shared kernel locks serialize the engine and fixed port across cooperating worktrees. The editor of the runner serves MCP on port 18000 (`RUNNER_MCP_PORT` in `Tools/tmcp_paths.py`), not on the default port 8000, so MCP clients that poll port 8000 cannot reach it during a test. The runner gives the port to its clients through `TURBOMCP_MCP_PORT`. Per-checkout leases are bookkeeping. One integration owner schedules access; this is not an OS security sandbox.

## Verify and integrate

Commit coherent changes and include the task ID in commit messages. Submit the candidate against the approved base and retain the claim for review. Never weaken a failing check to obtain a pass.

Record commands, exit codes, logs, source commit, artifact hash and engine identity as applicable. Identify tests that could not run. Static checks do not replace runtime acceptance.

Gate evidence must come from a run on the pull request head, with the recorded tree unchanged since that commit. Evidence from a pre-commit tree, or from a commit that has since been amended, does not count, even when the content is identical.

A change under `Plugins/` includes the regenerated [capability inventory](audit/capabilities.json) in the same pull request: run `python Tools/audit-inventory.py` and commit the result. Without it the plugin-tree pin is stale and `validate-repo` fails.

The integration owner applies the [worker submission gate](worker-boundaries.md), reconciles and verifies the change against the current integration main, and records task evidence and status before regenerating TODO.md. Changes enter main through a reviewed PR or an explicitly authorized local merge. Never force-push main.

Follow [public source preparation](public-preparation.md) for the initial publication and the [release guide](release.md) for stable releases.
