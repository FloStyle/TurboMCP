# Documentation

[Repository home](../README.md)

## Use TurboMCP

- [Installation and connection](user/installation.md): prerequisites, project setup and first use.
- [Tool reference](user/tools.md): tools declared by the plugin, grouped by toolset.
- [Troubleshooting](user/troubleshooting.md): connection, plugin loading and unexpected results.
- [Hide native tools in a project](user/native-tool-blocking.md): an opt-in Unreal 5.9 recipe for `BlockedNames`.
- [Usage telemetry and friction reports](user/telemetry.md): opt-in counts, the local report and what leaves the editor.
- [Project status](status.md): release and compatibility limits.

## Contribute

Start with [Contributing](../CONTRIBUTING.md), then [workspace setup](workspace.md). For assigned work, read the task and its linked design rather than the entire documentation tree.

- [Roadmap](../ROADMAP.md): priorities and approved execution order.
- [Task index](../TODO.md): queued work and historical findings.
- [Task review](audit/task-review.md): current decisions for every task and bounded repair contracts.
- [Contributor workflow](contributing.md): ownership, review and completion evidence.
- [Test guide](../Tests/README.md): test layers and commands.
- [Tooling guide](../Tools/README.md): repository scripts.

- [Governance](governance.md), [security policy](../SECURITY.md) and [feedback workflow](../CONTRIBUTING.md).
- [English-language policy](language.md): rules, automated checks and review limits.

- [Reusable agent skills](agent-skills.md): field reporting, session checks and maintainer triage.
- [Feedback flow](feedback-flow.md): session report items, local friction statistics and issue drafts.

## Understand the design

| Document | Question it answers |
| --- | --- |
| [Product scope](product.md) | What are we building, and for whom? |
| [Architecture contracts](architecture.md) | What behavior must the plugin guarantee? |
| [Design index](design/README.md) | How are responsibilities divided? |
| [Acceptance requirements](acceptance.md) | What must be demonstrated before release? |
| [Repository design](repository-design.md) | Where do source, fixtures and local files belong? |
| [Audit findings](audit/findings.md) | What gaps have been identified? |
| [Capability inventory](audit/capabilities.md) | Where is each declared tool implemented and referenced by tests? |
| [Editor log cost](audit/editor-log-cost.md) | What does the log device cost for each log line? |
| [Technical decisions](audit/technical-decisions.md) | Which implementation choices need attention? |

Architecture and design describe required behavior. The audit and acceptance evidence establish what the current implementation actually does.

- [Implementation handoff](agent-handoff.md): next assignment and review evidence.
- [Tool selection](design/tool-selection.md) and [editor experience](design/editor-experience.md): planned discovery and UI behavior.

## Compatibility and releases

- [Epic 5.8.3 / TurboMCP / Epic 5.9 comparison](tool-comparison.md).
- [Engine compatibility](engine-compatibility.md) and [native feature comparison](audit/native-overlap.md).
- [Installed-engine investigation](installed-engine.md) and [binary package](binary-package.md): when Unreal loads the precompiled DLL, and how to build, check and install the archive.
- [Release guide](release.md) and [release manager checklist](release-manager.md).

Agent workflow is defined in [AGENTS.md](../AGENTS.md). Historical task evidence does not override current contracts or authorize additional work.

See the [infrastructure review and execution gate](audit/infrastructure-review.md) for bounded local checks and remaining engine-dispatch requirements.

- [Remaining technical debt](audit/technical-debt.md): risks, owners and bounded refactoring.
- [Worker boundaries](worker-boundaries.md): exact scope and reviewer submission checks.
