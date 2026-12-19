# 2.0.0 release notes: binary archive section

[Binary package](binary-package.md) | [Release guide](release.md)

The integrator merges the section below into `docs/release-2.0.0.md` and the GitHub release text. Replace each `<...>` value with the value of the tested archive and the Launcher build. Do not publish the section while a value is open.

## Section to merge

### Download

| File | Content |
| --- | --- |
| `TurboMCP-2.0.0-UE5.9.0-Win64.zip` | Plugin folder `TurboMCP/` with the precompiled Win64 editor module, its source, license and notices |
| `TurboMCP-2.0.0-UE5.9.0-Win64.zip.sha256` | SHA-256 of the archive |

SHA-256: `<archive sha256>`

### Engine build

The DLL matches only one engine build: the Epic Games Launcher build of Unreal Engine 5.9.0, changelist `<changelist>`, BuildId `<build id>`. Unreal loads a plugin module only when the BuildId of its `UnrealEditor.modules` file equals the BuildId of the running engine.

- A Launcher 5.9.0 installation loads the DLL without a C++ toolchain.
- A source build of Unreal 5.9.0 does not load the DLL. Build the plugin from the `Source` folder of the archive, or from the repository.
- Another engine version is not supported.

### Install

1. Check the download: `Get-FileHash TurboMCP-2.0.0-UE5.9.0-Win64.zip -Algorithm SHA256` must print the value above.
2. Close the editor.
3. Extract the archive to one location only:
   - `<Project>/Plugins/TurboMCP` for one project. The plugin is enabled by default there.
   - `<Engine>/Engine/Plugins/Marketplace/TurboMCP` for every project. Enable it per project in **Edit > Plugins**.
4. Start the editor. If it reports "missing or built with a different engine version", your engine build is not the build above: answer No and build from source.
5. Enable **Edit > Editor Preferences > Plugins > TurboMCP** and restart. The preference defaults to off.

### Known limits

- Windows only.
- `<state of the Launcher acceptance: both clean consumers passed on run <id>, or the open items>`
- `<code signing: the DLL is signed by <certificate>, or the DLL is not signed>`
