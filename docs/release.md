# Release process

[2.1.0 record](release-2.1.0.md) | [2.0.0 record](release-2.0.0.md) | [1.0.0 plan](release-1.0.0.md) | [Release manager](release-manager.md) | [Git workflow](git-workflow.md)

## Daily source snapshots

The owner authorizes automatic daily source prereleases in FloStyle/TurboMCP.

1. A push to `main` runs **Repository validation**.
2. **Daily source release** runs only after that push succeeds. Failed, cancelled, PR and other-branch runs do not publish.
3. The publisher checks that the validated commit is still `main`. A stale run is skipped.
4. It creates or updates `daily-YYYY-MM-DD` using the Europe/Paris date. An unchanged commit is skipped.
5. The GitHub Release is a prerelease, includes its exact commit and CI link, and offers source downloads. It is never marked as the latest stable release.

Several successful pushes on one day update the same daily tag and page. A day without a validated change creates no release. These tags are mutable; immutable `v*` tags are never updated by this workflow. Native and installation acceptance are not implied. No binary package is produced; a binary archive belongs to a tagged release only (see below).

The repository and its published source releases are public. The workflow does not change repository visibility.

## Released: 2.1.0

`v2.1.0` is the current stable release. It is at commit `05a1a73a`, for the same Unreal Engine 5.9.0 source build as 2.0.0. The [`stable`](https://github.com/FloStyle/TurboMCP/tree/stable) branch is at the commit of this tag. The release is source only: the Win64 archive for the Launcher 5.9.0 install stays deferred. The [2.1.0 record](release-2.1.0.md) gives the scope, the defects of 2.0.0 that it corrects, the behavior changes and the evidence.

## Released: 2.0.0

`v2.0.0` is released at commit `ee2d32fd`, built and tested against the Unreal Engine 5.9.0 source build pinned in `engine.lock.json` (tag `5.9.0-release`, commit `3eff6772`). Unreal 5.8.4 is not verified from 2.0.0; 1.0.0 stays the release for 5.8.4. The release is source only: the Win64 archive for the Launcher 5.9.0 install is deferred, as the next section requires. The [2.0.0 record](release-2.0.0.md) gives the scope, the behavior changes and the evidence.

## Released: 1.0.0

`v1.0.0` is released at commit `ef1d1e1f`, built and tested against the Unreal Engine 5.8.4 source build (`f45729c0`) that was pinned at that time. The package is `TurboMCP-1.0.0-Win64-UE5.8.4-ef1d1e1fbd15-04d2c06d468a4e249f41cea3b567f5cf.zip`, SHA-256 `59b28032ae6d8f72fc079e601f937efb89ed8e9b5870452f99a42e59db6c02fe`. Both clean consumers passed on that exact archive (run `b8dd28b1`). The [`stable`](https://github.com/FloStyle/TurboMCP/tree/stable) branch starts at that commit.

Launcher builds are not certified. See the [1.0.0 checklist](release-1.0.0.md) for the accepted scope and the deferred work.

## Source and installation packages

The source release contains the complete reviewed tracked tree. A plugin installation package is a separate artifact, tested for an exact engine distribution.

## Binary archive of a tagged release (2026-12-19)

The owner decided that 2.0.0 ships a precompiled Win64 archive as well as source. This rule applies to a tagged `v*` release only. Daily source snapshots stay source-only, and `daily_release.py` attaches no binary.

1. Build the archive against the Epic Games Launcher 5.9.0 installation. A DLL from a source build loads only in the engine binaries that built it.
2. Check it with `Tools/binary_package.py` and test the exact ZIP in both clean consumers.
3. Attach `TurboMCP-<version>-UE5.9.0-Win64.zip` and its `.sha256` file to the release by hand. No workflow uploads it.

The [binary package guide](binary-package.md) gives the load rules, the archive contents, the install steps, the checklist and a proposed Horde job.

Preview the source export in a new output directory:

```powershell
python Tools/export-public.py --preview --output .local/source-preview
```

The exporter verifies tracked files and refuses unsafe content. Preview does not grant stable release approval. Follow the [release manager](release-manager.md) for accepted evidence, package hashes, complete export and final owner approval.

## GitHub Pages

The **Documentation site** workflow uses the same successful-main validation gate. It uploads only the static `site` content. Set the Pages source to **GitHub Actions** and repository variable `PAGES_ENABLED=true` after Pages is available and configured.

Pages is enabled at https://flostyle.github.io/TurboMCP/. Deployment follows successful main validation. The workflow does not change repository visibility.
