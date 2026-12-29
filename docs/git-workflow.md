# Git workflow

[Contributing](../CONTRIBUTING.md) | [Release process](release.md)

## Two long-lived branches

| Name | Purpose | Update rule |
| --- | --- | --- |
| `main` | Development | Review focused changes and require passing validation. Daily source snapshots come from this branch. |
| `stable` | Accepted stable releases | Create it at the first approved stable release. Advance it only to later accepted version tags. No daily snapshot or unaccepted preview belongs here. |

Short-lived task branches (`dev/*`, `feat/*`, `fix/*`, `codex/*`) are not extra release channels. Remove them after integration.

## Tags

- `vX.Y.Z`: accepted stable release. Keep the tag fixed.
- `vX.Y.Z-dev.YYYYMMDD`: manually approved development preview. Keep the tag fixed.
- `daily-YYYY-MM-DD`: rolling development snapshot for that Europe/Paris date. Later validated pushes on the same day may move this tag. Always record the exact commit when reporting a daily build.

Daily publication is owner-authorized for this repository. It follows successful `main` push validation and never publishes `stable`, a `v*` tag or installation binaries. See [release process](release.md).

## Work and integration

Use FloStyle/TurboMCP for new cleaned-history work. Never merge or push unsanitized ancestry from the old recovery repository. The owner controls the public visibility change; retire the recovery host after verified cutover.

Each implementation assignment needs an approved base, exact file scope and task claim. Keep engine runs serialized through the existing supervisor. Follow [AGENTS.md](../AGENTS.md) and the [contributor workflow](contributing.md).

## History correction of 29 December 2026

The owner removed the co-author trailers of AI tools from the commit messages. The commits from 19 December 2026 on have new IDs, and the tag `v2.0.0` names the new ID of the same release. The files, the authors and the dates of each commit are the same. The documents name the new IDs. The names of the packages and the old run reports keep the old IDs.

A clone or a branch from before this date holds the old commits. Make a new clone. Do not merge or push an old branch.

## Protection

Require PR validation on `main`. Protect `stable` and immutable version tags before using them. Restrict publication credentials and do not run untrusted PR code on privileged engine runners. The hosting plan may require public visibility before these controls are available; verify the actual settings.
