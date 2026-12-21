# Hide native tools in a project (opt-in)

[Documentation](../README.md) · [Tool reference](tools.md)

Unreal 5.9 can hide native tools for a whole project. TurboMCP does not install this recipe. A project owner adds it by hand, if the team wants it. The recipe applies to Unreal 5.9.0. It comes from the engine source, not from a run in the editor.

## What the engine does

The engine reads two lists from the project settings class `UToolsetRegistrySettings` (`Engine/Plugins/Experimental/ToolsetRegistry/Source/ToolsetRegistry/Public/ToolsetRegistry/ToolsetRegistrySettings.h`):

| Setting | Effect |
| --- | --- |
| `BlockedNames` | A toolset or a tool whose name matches a pattern is hidden from discovery and refused by `call_tool`. |
| `AllowedNames` | When the list is not empty, only matching toolsets and tools stay visible. Block wins over allow. |

The rules for a pattern:

- A pattern between slashes, for example `/^Foo$/`, is a regular expression. It is case-sensitive, and it matches anywhere in the name unless you anchor it.
- Any other pattern is a case-insensitive substring. A short substring can match many tools.
- A pattern that matches a toolset name hides the whole toolset. A pattern that matches a full tool name hides that tool. A full tool name has the form `<Module>.<Class>.<Tool>`, for example `SourceControl.SourceControlHelpers.SubmitChanges`.
- The engine reads the lists when the toolset registry starts. Restart the editor after a change.

## Recipe

Add this section to `Config/DefaultGame.ini` of the project. The file is shared, so the change applies to every user of the project.

```ini
[/Script/ToolsetRegistry.ToolsetRegistrySettings]
; Source control operations on the depot or the workspace.
+BlockedNames=/(^|[.])SourceControlHelpers[.]SubmitChanges$/
+BlockedNames=/(^|[.])SourceControlHelpers[.]SubmitChangelist$/
+BlockedNames=/(^|[.])SourceControlHelpers[.]Revert$/
+BlockedNames=/(^|[.])SourceControlHelpers[.]Delete$/
+BlockedNames=/(^|[.])SourceControlHelpers[.]ResolveTheirs$/
+BlockedNames=/(^|[.])SourceControlHelpers[.]SwitchBranch$/
+BlockedNames=/(^|[.])SourceControlHelpers[.]MergeBranch$/
+BlockedNames=/(^|[.])SourceControlHelpers[.]RestoreAsLatest$/
+BlockedNames=/(^|[.])SourceControlHelpers[.]DeleteBranch$/
; Process and shell commands.
+BlockedNames=/(^|[.])ShellToolset[.]RunProcess$/
+BlockedNames=/(^|[.])ShellToolset[.]RunShellCommand$/
; File writes and downloads outside the asset tools.
+BlockedNames=/(^|[.])FileSystemToolset[.]WriteTextFile$/
+BlockedNames=/(^|[.])FileSystemToolset[.]EditTextByAnchor$/
+BlockedNames=/(^|[.])FileSystemToolset[.]EditTextByLineRange$/
+BlockedNames=/(^|[.])FileSystemToolset[.]DeleteFile$/
+BlockedNames=/(^|[.])FileSystemToolset[.]DownloadUrl$/
```

Each pattern names one tool, is anchored at both ends and uses `[.]` for a literal dot. Keep that form when you add a pattern.

Optional lines, for a team that uses only the TurboMCP route for these jobs:

```ini
; Force delete of assets and folders. TurboMCP route: PreviewTurboMCPAssetDelete, then EditTurboMCPAssetDelete.
+BlockedNames=/(^|[.])AssetToolset[.]Delete$/
; Data table row removal with no undo entry over MCP. TurboMCP route: PreviewTurboMCPDataTableRows, then EditTurboMCPDataTableRows.
+BlockedNames=/(^|[.])DataTableToolset[.]RemoveRows$/
```

## Warnings

- Do not set `AllowedNames` to hide native tools. A non-empty allow list hides every toolset that it does not name, the four TurboMCP toolsets included.
- Do not use a bare word such as `Delete` as a pattern. It is a substring pattern, so it hides every tool whose name contains the word, also TurboMCP tools such as `EditTurboMCPAssetDelete`.
- A hidden tool is refused also when an agent calls it directly. Remove the line to restore the tool.
- TurboMCP adds its own session filters at startup, for example for the native data table row writes. These filters are separate from the project settings.

## Check the result

After a restart, call `list_toolsets` and `describe_toolsets` for the toolsets that the patterns name. The blocked tools must be absent. If a tool is still listed, check the pattern for a missing anchor or a case difference, and check that the section name is exact.

Unreal config parsing of these values was not tested in a running editor. The `[.]` form avoids backslashes, so no escape rule applies.
