# Install and connect

[Documentation](../README.md) · [Tool reference](tools.md)

## Prerequisites

Use Windows and the Unreal Engine 5.9.0 source revision pinned in [engine.lock.json](../../engine.lock.json). From TurboMCP 2.0.0, Unreal 5.9.0 is the only supported engine. Unreal 5.8.4 is not verified from 2.0.0; for 5.8.4, use TurboMCP 1.0.0. The plugin requires the engine's ModelContextProtocol, ToolsetRegistry and the other dependencies listed in [TurboMCP.uplugin](../../Plugins/TurboMCP/TurboMCP.uplugin).

Installed-engine packages are not validated. The 2.0.0 evidence on 5.9.0 is pending. See [project status](../status.md).

## Install in a project

1. Copy `Plugins/TurboMCP` from this repository into your project's `Plugins` directory.
2. Enable the TurboMCP plugin in the project using Unreal's plugin manager.
3. Build the project's editor target with the matching engine and toolchain.
4. Open the project in that editor.
5. Open **Edit > Editor Preferences > Plugins > TurboMCP**, select **Enable TurboMCP**, and restart the editor. The preference defaults to **OFF** for a user/project without a saved value. Existing saved choices take precedence; upgrading does not reset them.
6. After restart, connect your client and refresh tool discovery. If TurboMCP tools are absent, check the preference and the `LogTurboMCP` startup message. `ReadTurboMCPStatus` is also unavailable while TurboMCP is disabled.

TurboMCP is editor-only. Only the plugin folder is installed into the project; repository tests, tasks and build tools remain development files. To develop the plugin itself, use [workspace setup](../workspace.md).

## Connect an MCP client

Enable Unreal's MCP server for the local editor and use its generated client configuration. Follow [Epic's connection guide](https://dev.epicgames.com/documentation/en-us/unreal-engine/unreal-mcp-in-unreal-editor?application_version=5.8) for the engine setup.

Keep the listener local. The Unreal Editor also opens TCP port 1985 for its trace control on all network interfaces. This port belongs to the engine, not to TurboMCP; block it in the firewall if other computers can reach yours. Logging can include project paths, arguments and results, so enable it only when appropriate for your project.

## First use

Have the client discover the available toolsets and schemas, then consult the [tool reference](tools.md). Test edits in a version-controlled project and do not send overlapping mutation calls. Inspect the returned outcome metadata: an HTTP success response alone does not confirm that an edit succeeded.

Adding reflected tool declarations during development requires a rebuild and editor restart.

For connection, build or result problems, see [Troubleshooting](troubleshooting.md).

## Disable TurboMCP for yourself

Open **Edit > Editor Preferences > Plugins > TurboMCP** and clear **Enable TurboMCP**, then restart the editor. To enable it again, select the same checkbox and restart. The preference defaults to **OFF**; an existing saved preference takes precedence. It is stored in Unreal's `EditorPerProjectUserSettings` for your user and project. It does not modify the shared project descriptor or `DefaultEditor.ini`.

When disabled at startup, TurboMCP does not register its tools, panel, recording/analytics hooks, focus guard or native-tool safety filters. Unreal's MCP server and unrelated toolsets are left alone. This preference does not unload the plugin binary; use Unreal's plugin manager if you need to prevent the module from loading altogether.

Changes require an editor restart. Until then the current session keeps its previous activation state. While enabled, `ReadTurboMCPStatus` reports both the current state and the saved preference, including a pending restart. When disabled, that tool is absent too; use Editor Preferences or the `LogTurboMCP` startup message to identify the reason.

**Record every tool call** is now a personal preference on the same page, shared with the panel checkbox. Old project-wide call-log configuration no longer controls this per-user setting; check the checkbox after upgrading. Logging still defaults to enabled.

## Choose which TurboMCP tools are available

In **Editor Preferences > Plugins > TurboMCP > Tool Controls**, expand **Disabled Tool Domains** and add any of these exact names: `Blueprint`, `Widget`, `Assets`, `Play`, `Vision`, `Diagnostics`, or `Other`. This disables the tools assigned to those domains after the next editor restart.

Expand **Tool Overrides** to set an exact bare tool name, such as `ReadTurboMCPNodeFind`. A checked value enables that tool; an unchecked value disables it. Remove the entry to inherit the domain setting. An explicit choice overrides the domain, but disabling a matching preview also disables its edit tool. The master **Enable TurboMCP** checkbox overrides everything.

Restart the editor and refresh client discovery. While TurboMCP is enabled, `ReadTurboMCPStatus` remains available for recovery and reports active counts, disabled tools and their domains, unknown entries, and pending preference changes. Disabled tools are hidden from discovery and refused before execution. These settings affect your user and project only; they do not disable Unreal's other MCP toolsets.
