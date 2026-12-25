# Usage telemetry and friction reports

[Documentation](../README.md) | [Troubleshooting](troubleshooting.md) | [Feedback flow](../feedback-flow.md)

TurboMCP 2.0.0 can count how agents use its tools and where they meet friction. Two paths give
the same counts:

| Path | For | Needs |
| --- | --- | --- |
| Telemetry | Studios that collect editor telemetry, for example on Horde | Opt-in per project, an engine Studio Telemetry provider |
| Local report | Every user | The TurboMCP call log, `Tools/friction-report.py` |

Telemetry is off by default. TurboMCP has no server address, no credential and no HTTP client. The
engine `StudioTelemetry` module and your `.ini` files decide where events go.

## What TurboMCP sends

TurboMCP sends counts per window (default 300 s), never one event per call unless you enable the
debug option.

| Event | Content |
| --- | --- |
| `TurboMCP.Session.Start`, `TurboMCP.Session.End` | Plugin version, engine version (`5.9.0` form), context (`Editor`, `Commandlet` or `HordeAgent`), toolset count, session length, sent and dropped windows |
| `TurboMCP.ToolUsage.Window` | Per tool: calls, succeeded, failed, blocked, duration P50, P95 and maximum |
| `TurboMCP.Error.Category` | Per refusal code: count |
| `TurboMCP.Friction.Window` | Per tool and refusal code: refusals, fallbacks to an engine tool, retries with the same arguments, oversize responses |
| `TurboMCP.Call` | Debug only: one event per call with its outcome and duration |

TurboMCP never sends arguments, asset paths, map names, results or error text. A tool name leaves
the editor in clear only when it is a TurboMCP tool, an engine top-level tool or a tool of an
engine plugin. Every other name, for example a project toolset, is sent as `hash:` and 12 hex
digits. A check drops any event that has a field outside the fixed list or a value with free text.

## What the engine adds

The engine `StudioTelemetry` session adds its own data to every event. TurboMCP does not control it.

* `Session_ID`, `Session_StartUTC`, and, when `SendSessionContext=true` (the default), the project
  name and ID, build configuration, branch, changelist and platform.
* On a Horde job: the Horde server URL, job, step and template.
* The OS user name, as the `UserID` of each upload request. The engine sets it at session start,
  also when `SendUserData=false`.
* CPU and OS data when `SendHardwareData` or `SendOSData` is true. `BaseEngine.ini` sets both to
  true; the example below sets them to false.

Read this list with your privacy team before you enable a provider.

## Enable telemetry for a project

1. Enable a Studio Telemetry provider for the editor. The `EditorTelemetry` engine plugin starts the
   session; it is enabled by default in Unreal 5.9.
2. Add to the project `Config/DefaultEditor.ini`, or set **Project Settings > Plugins > TurboMCP
   Telemetry**:

   ```ini
   [/Script/TurboMCP.TurboMCPTelemetrySettings]
   bEnabled=True
   FlushIntervalSeconds=300
   bEmitPerCallEvents=False
   ProjectTag=
   ```

3. Restart the editor. TurboMCP must also be enabled in **Editor Preferences > Plugins > TurboMCP**.
4. Check the Output Log for `LogTurboMCP: TurboMCP telemetry is on`.

`FlushIntervalSeconds` accepts 60 to 3600. `ProjectTag` is an optional label of at most 32
letters, digits, `_`, `.` or `-`.

### Turn it off for one user

Set the environment variable `TURBOMCP_TELEMETRY=0` (`false`, `off` and `no` also work) and restart
the editor. The variable cannot turn telemetry on.

### Example Horde provider

Add to the project `Config/DefaultEngine.ini`. Replace the server address with your own.

```ini
[StudioTelemetry.Config]
SendTelemetry=true
SendUserData=false
SendHardwareData=false
SendOSData=false

[StudioTelemetry.Provider.HordeTurboMCP]
Name=HordeAnalytics
ProviderModule=AnalyticsHorde
Enabled=true
UsageType=Editor
APIKeyET=HordeAnalytics.Prod
APIServerET="https://horde.example.invalid/"
APIEndpointET="api/v1/telemetry/engine"
```

The section and key names were read in the Unreal 5.9 source. On a Horde agent, the
`UE_HORDE_URL` and `UE_HORDE_TELEMETRY_API` variables replace the server and the path. Delivery to
a Horde server was not tested. The `engine` store name in `APIEndpointET` must exist on your
server. The [design](../design/v2-telemetry-and-friction.md) lists what was verified.

## Without telemetry: the local report

1. Check that **Record every tool call** is selected in the TurboMCP panel. It is selected by default.
2. Work with the agent.
3. From a checkout of the TurboMCP repository, run:

   ```powershell
   python Tools/friction-report.py --project <project directory>
   python Tools/friction-report.py --project <project directory> --json > friction.json
   ```

The table shows calls, refusals by code, fallbacks, retries and oversize responses per tool. The
report hashes engine tool names; add `--show-engine-names` for a local diagnosis. To turn the
statistics and a session report into issue drafts, follow [the feedback flow](../feedback-flow.md).

## The call log

The call log is on by default when TurboMCP is enabled. It is a local file. TurboMCP does not send
it, and the telemetry events above never contain its text.

| Item | Value |
| --- | --- |
| Files | `Saved/Logs/TurboMCPCalls.jsonl` and one older file, `TurboMCPCalls.jsonl.1`, in the project directory |
| Size | 4 MB for each file, and 16 KB for each record. A longer text is cut |
| Each record | Time, session identifier, toolset, tool, duration, result size, error flag and refusal code |
| Also, for a TurboMCP tool | The arguments and the start of the result. Both can contain asset names, paths and other project text |

To turn the log off, clear **Record every tool call** in the TurboMCP panel or in **Editor
Preferences > Plugins > TurboMCP**. The change applies immediately and stays after a restart. Only
your user and project change. The existing files stay on disk; delete them if you do not want them.

Do not share the files without a review of their content.

## Refusal codes

A refused or failed TurboMCP answer ends with a `tmcp-result-v1` line. In 2.0.0 that line can carry
a `refusal` key with one code: `policy`, `play_session`, `foreign_transaction`, `unsafe_scope`,
`unknown_tool`, `unknown_field`, `invalid_argument`, `not_found`, `ambiguous_id`, `stale_state`,
`read_only_file`, `checkout_required`, `budget`, `unsupported_kind`, `verify_failed`,
`engine_error` or `other`. The human text of the refusal does not change. Many tools do not write a
result line yet; their refusals count as `other`.

An answer that starts with `partial:` also ends with a result line. When the rest of the work was not
possible, the outcome is `partial` and the `code` key holds one of the same codes. When a write
stopped or is not verified, the line carries the `refusal` key.

## Limits

* When no engine telemetry session runs, TurboMCP drops each window and counts the drops in
  `TurboMCP.Session.End`.
* The fallback and retry rules use the editor process as the session. When several agents share
  one editor, their calls can mix within the 5-call and 120-second bounds.
* The telemetry and the local report need the 2.0.0 call log fields for exact codes. Older logs
  give `other` for most refusals.
