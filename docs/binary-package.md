# Binary package

[Documentation](README.md) | [Release guide](release.md) | [Release manager](release-manager.md) | [Installed-engine support](installed-engine.md)

The owner decided on 2026-12-19 that TurboMCP 2.0.0 ships a precompiled Win64 package (the plugin DLL) as well as source. Unreal Engine 5.9.0 is the only supported engine. This page states when Unreal loads that DLL, how to build and check the archive, how a user installs it, and what a release must prove.

## When Unreal loads a precompiled plugin

The evidence is the 5.9.0-release engine source (tag `5.9.0-release`, commit `3eff6772`). Paths are relative to the engine root.

| Check | Where | Effect |
| --- | --- | --- |
| Module manifest BuildId | `Engine/Source/Runtime/Core/Private/Modules/ModuleManager.cpp`: `FModuleManager::FindModulePathsInDirectory`, `IsManifestFromCurrentBuild`, `GetManifestBuildId` | Hard gate. The engine reads `Binaries/Win64/UnrealEditor.modules` of each plugin. It keeps the modules of that manifest only if its `BuildId` is the same string as the `BuildId` of the running engine's `Engine/Binaries/Win64/UnrealEditor.modules`. Otherwise it logs "Skipping out-of-date modules" and the module has no path. The only exception is `/Engine/Plugins/Bridge/`. |
| Startup compatibility | `Engine/Source/Runtime/Projects/Private/ModuleDescriptor.cpp`: `FModuleDescriptor::CheckModuleCompatibility`; `ModuleManager.cpp`: `IsModuleUpToDate`; `Engine/Source/Runtime/Launch/Private/LaunchEngineLoop.cpp`: `FEngineLoop::AppInit` | A module without a path is "missing or built with a different engine version". The editor asks to rebuild it. A rebuild needs a C++ toolchain and the `Source` folder. With `-unattended` or `-stdout`, the editor stops. |
| Origin of the BuildId | `Engine/Source/Programs/UnrealBuildTool/Configuration/UEBuildTarget.cs`: `PrepareReceipt`; `Configuration/Rules/TargetRules.cs` (`bFormalBuild`); `Modes/WriteMetadataMode.cs` | A formal build (a promoted build with a changelist other than 0) uses the effective compatible changelist as the BuildId. Any other build reuses the BuildId of `Engine/Binaries/Win64/UnrealEditor.version`, or writes a new random GUID (`Guid.NewGuid`). BuildPlugin gives the plugin the BuildId of the engine that built it. |
| `EngineVersion` in the descriptor | `Engine/Source/Programs/AutomationTool/Scripts/BuildPluginCommand.Automation.cs`: `PackagePlugin`; `Engine/Source/Runtime/Projects/Private/PluginManager.cpp`: `IsPluginCompatible` | BuildPlugin writes `Major.Minor.0`, that is `5.9.0`. The editor compares it with `FEngineVersion::CompatibleWith()`, which has patch 0 (see `Engine/Source/Runtime/Launch/Resources/Version.h`). A difference gives a warning and a prompt, not a load refusal. `5.9.0` agrees with every 5.9 hotfix. |
| `Installed` in the descriptor | `BuildPluginCommand.Automation.cs`: `PackagePlugin`; `Engine/Source/Runtime/Projects/Private/ProjectManager.cpp` | BuildPlugin sets `Installed: true` and removes `EnabledByDefault`. The flag changes how the project file records the plugin. It is not a load gate. UnrealBuildTool 5.9 makes no build decision with it. |
| Compatible changelist | `Engine/Build/Build.version` | The source build on the build machine has `Changelist` 0, `CompatibleChangelist` 0 and `IsPromotedBuild` 0. It is not a formal build, so its BuildId is a random GUID. A Launcher build is promoted and has a changelist, so its BuildId is expected to be its compatible changelist. |

Without `EnabledByDefault`, a plugin in a project `Plugins` folder is enabled by default, and a plugin under the engine is disabled by default (`FPlugin::IsEnabledByDefault` in `PluginManager.cpp`).

## Verdict for Launcher installations

A DLL built against a source build of 5.9.0 does not load in an Epic Games Launcher 5.9.0 installation without a rebuild. The source evidence is sufficient for this verdict:

1. The source build on the build machine has the BuildId `3a68a76a-1253-4d41-a0ac-89f9125cf839`, a random GUID.
2. The packaged `UnrealEditor.modules` has the same BuildId.
3. A Launcher build has a different BuildId, which is expected to be its compatible changelist number.
4. `IsManifestFromCurrentBuild` compares the two strings, so the editor skips the module and asks for a rebuild.

The same DLL also does not load in any other source build of 5.9.0, because each source build gets its own GUID. The DLL loads only in the engine binaries that built it. Do not edit the BuildId of a package to force a load: no evidence shows that the two builds are ABI-compatible.

A DLL built with BuildPlugin against the Launcher 5.9.0 installation gets the BuildId of that Launcher build. It loads on every machine that has the same Launcher build. Epic normally keeps the compatible changelist through the hotfixes of one minor version, so a 5.9.x hotfix is expected to load it too.

Only a test on a Launcher 5.9.0 installation can prove these points:

- the actual BuildId and changelist of the Launcher build;
- that the Launcher installation contains loadable `ModelContextProtocol`, `ToolsetRegistry` and `SlateInspectorToolset` plugins (they are Experimental; `Engine/Build/InstalledEngineFilters.xml` does not exclude them);
- that the editor loads the module, registers the toolsets and answers a tool call;
- that a Blueprint-only project loads the package on a machine without a C++ toolchain;
- how a C++ project build treats the plugin in its `Plugins` folder (it must not rebuild or rewrite the packaged files);
- that a 5.9.x hotfix loads the 5.9.0 package.

## Archive

| Item | Value |
| --- | --- |
| Release name | `TurboMCP-<version>-UE<engine>-Win64.zip`, for example `TurboMCP-2.0.0-UE5.9.0-Win64.zip`. Only a package built against a Launcher engine gets this name. |
| Source-build name | `TurboMCP-<version>-UE<engine>-Win64-source-build.zip`. Use it for a rehearsal only. |
| Root | One `TurboMCP/` folder. |
| Checksum | `<archive>.sha256`, one line `<sha256> *<archive>`. |
| Report | `<archive>.json`: source commit, plugin tree, engine identity, module BuildId, DLL and PDB hashes, descriptor changes, build products. |
| Symbols | The PDB is in the archive by default. `--split-symbols` puts it in `TurboMCP-...-Win64-Symbols.zip`. |

The archive contains:

| Path | Origin |
| --- | --- |
| `TurboMCP.uplugin` | Source descriptor with the BuildPlugin rewrite: `Installed: true`, `EngineVersion: 5.9.0`, no `EnabledByDefault`, and no `Icon` or false default keys. |
| `LICENSE`, `NOTICES.json`, `Config/FilterPlugin.ini` | Tracked source files. The filter file makes BuildPlugin copy them. |
| `Source/**`, `Content/**`, `Resources/**` | Tracked source files, byte for byte. MPL-2.0 section 3.2 requires the source with the executable form. |
| `Binaries/Win64/UnrealEditor-TurboMCP.dll`, `.pdb` | Build products. |
| `Binaries/Win64/UnrealEditor.modules`, `UnrealEditor.uclasses` | Module and class manifests with the BuildId. |
| `Intermediate/Build/Win64/UnrealEditor/Inc/TurboMCP/UHT/*` | Generated headers for a C++ project that uses the module. |
| `Intermediate/Build/Win64/x64/UnrealEditor/Development/TurboMCP/UnrealEditor-TurboMCP.lib` | Import library for the same use. |

`python Tools/binary_package.py` refuses any other file. It also refuses a source file that differs from the source commit, a missing tracked file, a forbidden path (`Saved`, `.local`, `.git` and others), a descriptor change beyond the BuildPlugin rewrite, and a receipt BuildId that differs from the given engine. The `build_products` section of `NOTICES.json` covers the build products. `python Tools/plugin_notices.py --package <dir> --release` refuses that section while its status is `unverified`. `--archive` refuses it too for a Launcher-engine package, and it never replaces an existing file.

## Build and check the archive

Build on a Windows machine with the target engine. For a release, that is an Epic Games Launcher 5.9.0 installation.

1. Check out the tagged candidate. Export the plugin tree without line-ending conversion, for example `git -c core.autocrlf=false archive HEAD:Plugins/TurboMCP`. `Tools/package-plugin.ps1` reads the Git blobs directly.
2. Build:

   ```powershell
   & "<engine>\Engine\Build\BatchFiles\RunUAT.bat" -WaitForUATMutex -NoCompile BuildPlugin "-Plugin=<input>\TurboMCP\TurboMCP.uplugin" "-Package=<output>\TurboMCP" -HostPlatforms=Win64 -TargetPlatforms=Win64
   ```

   `-NoCompile` makes UAT use the script modules that the engine build compiled. An installed engine always does this.

   The supervised route is `python Tools/execute-tests.py --profile package --execute` with `engineDistribution` set to `installed-launcher`. It needs `pwsh` (PowerShell 7, or Windows PowerShell 5.1 under that name) and an engine without a running editor.
3. Check the tree against the engine:

   ```powershell
   python Tools/binary_package.py --tree <output>\TurboMCP --commit <sha> --engine-version 5.9.0 --engine <engine>
   ```

4. Run both clean consumer phases on the exact ZIP (`--profile consumer`).
5. Stage the tested bytes under the release name. The copy keeps the tested SHA-256:

   ```powershell
   python Tools/binary_package.py --tested-zip <tested.zip> --commit <sha> --engine-version 5.9.0 --engine <engine> --archive <release-dir>
   ```

On a source build, BuildPlugin also rewrites the engine module manifests with the same BuildId, like every project build. Before you build on a shared source engine, run UnrealBuildTool with `-NoEngineChanges -WriteOutdatedActions=<file>` on a host project, and check that no engine binary is out of date.

## Install the archive

Requirements: Windows, and the Epic Games Launcher build of Unreal Engine 5.9.0 that the release notes name. A source build of the engine cannot load the DLL; build the plugin from its `Source` folder instead.

1. Check the download: `Get-FileHash TurboMCP-2.0.0-UE5.9.0-Win64.zip -Algorithm SHA256` must print the value of the `.sha256` file.
2. Close the editor.
3. Choose one location:

   | Location | Path | Result |
   | --- | --- | --- |
   | One project | `<Project>/Plugins/TurboMCP` | The plugin is enabled by default in that project. |
   | Every project of the engine | `<Engine>/Engine/Plugins/Marketplace/TurboMCP` | Enable the plugin per project in **Edit > Plugins**. The engine folder can need administrator rights. |

4. Extract the archive so that `TurboMCP.uplugin` is directly in that folder. Do not keep a second TurboMCP copy in the other location.
5. Start the editor. If it reports "missing or built with a different engine version", the engine build differs from the package build. Answer No, remove the package, and build from source.
6. Enable **Edit > Editor Preferences > Plugins > TurboMCP**, restart, and follow [Installation and connection](user/installation.md).

## Release checklist for the binary archive

- [ ] The owner approved the distribution terms of the compiled binary, and the `build_products` notice status is `repository_notice`.
- [ ] The build machine has the Launcher 5.9.0 build; its version, changelist and BuildId are recorded.
- [ ] The candidate commit is tagged locally and clean; the package builds from it.
- [ ] `binary_package.py --tree ... --engine <launcher engine>` passes, and the report shows `installed-launcher`.
- [ ] `plugin_notices.py --package <tree> --release` passes.
- [ ] Both clean consumer phases pass on the exact ZIP on the Launcher engine.
- [ ] `binary_package.py --tested-zip ... --archive ...` writes the release name; the SHA-256 equals the tested one.
- [ ] The release notes name the engine build (version, changelist, BuildId) and the SHA-256.
- [ ] The release attaches the ZIP and its `.sha256` file; the symbols archive too, if it is split.
- [ ] Daily source snapshots stay source-only.

## Proposed build job

This is a proposal. No workflow builds the archive.

GitHub-hosted runners cannot build it. They have no Unreal Engine, the Launcher installation needs an Epic account and an interactive sign-in, and the installation is too large for the runner disk and time limits. The public CI stays offline.

A Horde job on an agent that has the Launcher 5.9.0 installation can build it:

1. Agent requirements: Windows, the Launcher 5.9.0 installation at a fixed path, the MSVC version that Epic prefers for 5.9.0, Python 3.13, Git. No running editor.
2. Input: the tag name. The job checks out the tag and refuses a dirty tree.
3. Steps: `engine_distribution.py --json` to record the engine identity; BuildPlugin as above; `binary_package.py --tree` with `--engine`; the two consumer phases; `binary_package.py --tested-zip ... --archive`.
4. Output: the ZIP, the `.sha256`, the `.json` report and the logs as job artifacts. A person attaches them to the GitHub release.

The job is reproducible in identity, not in bytes. The same tag and Launcher build give the same file set, the same source bytes and the same BuildId, and `binary_package.py` writes the ZIP with fixed entry times. The DLL hash changes at each build: `bDeterministic` (`TargetRules.cs`) is off for a Development editor target, and it needs a unique build environment, which a Launcher engine does not allow. Publish the hash of the tested archive.

## Rehearsal record: 2026-12-19

This rehearsal used the source build, so its archive is not a release candidate.

| Item | Value |
| --- | --- |
| Source | `tools/v2-binary-package` at `5ff8da23`, plugin tree `fdf639aa`, `VersionName` 1.0.0 (the 2.0.0 version change is on another branch) |
| Engine | Source build `5.9.0-release` at `C:\Dev\UE_5.9`, BuildId `3a68a76a-1253-4d41-a0ac-89f9125cf839` |
| Command | `RunUAT.bat -WaitForUATMutex -NoCompile BuildPlugin -Plugin=<input>\TurboMCP\TurboMCP.uplugin -Package=<output>\TurboMCP -HostPlatforms=Win64 -TargetPlatforms=Win64` |
| Duration | 34 s, with remote compilation through Unreal Build Accelerator |
| Tree | 393 files, 161 MB; 32 build products |
| DLL | 10059776 bytes, SHA-256 `985acbc4...2e23` |
| PDB | 143298560 bytes, in `Binaries/Win64` |
| Archive | `TurboMCP-1.0.0-UE5.9.0-Win64-source-build.zip`, 41940149 bytes, SHA-256 `8612c64f...065c`; split: 5700785 bytes plus a 36239386-byte symbols archive |

Problems found and their state:

- The stock filter left out `LICENSE` and `NOTICES.json`. `Config/FilterPlugin.ini` now adds them.
- Without `-NoCompile`, UAT failed to compile `IOS.Automation`: the engine clone has no `Engine/Source/Programs/AutomationTool/IOS/Resources/GreenCheck.png`. That file comes from the `Setup.bat` dependencies. Run `Setup.bat` again on the build engine; do not edit engine files. Since 2026-12-19, `Tools/package-plugin.ps1` passes `-NoCompile`.
- A dry run with `-NoEngineChanges` showed that the build rewrites the engine module manifests. All 312 manifests had the same BuildId and no newer module, so UnrealBuildTool kept the BuildId. The engine BuildId was the same after the build.

## Decisions for the owner

1. Install the Launcher 5.9.0 build on the build machine or a Horde agent. Without it, no archive can be released under the plain release name.
2. Approve the distribution terms of the compiled binary (the `build_products` notice).
3. Ship the PDB in the archive (about 42 MB) or in a separate symbols archive (about 6 MB plus 36 MB).
4. Sign the DLL with a code signing certificate, or not. Unreal does not check signatures; Windows SmartScreen and company policies can.
5. Keep the test commandlets and fixture classes in the shipped DLL, or move them to a development module (see [Installed-engine support](installed-engine.md)).
