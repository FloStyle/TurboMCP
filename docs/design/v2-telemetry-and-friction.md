# V2 usage telemetry, refusal codes and friction reports

[Design index](README.md)

Readiness: designed for 2.0.0. Owner approval: 2026-12-19, in the orchestrating session.
Governing contracts: ARC02 (result line), ARC14 (local trust and logging).
Engine: Unreal 5.9.0 only. The design has no 5.8 branch.

## 1. Owner exception

On 2026-12-19 the owner approved this work for 2.0.0. The approval lifts the "no telemetry" rule of
[v1-call-log-sink.md](v1-call-log-sink.md) for this feature only. The other two rules of that design
stay: no new service and no credential reader. TurboMCP has no URL, no credential and no HTTP
client. The engine `StudioTelemetry` module and the studio `.ini` file own the transport.

## 2. Problem

A tool refusal is free text today. A maintainer learns about friction only when a field tester
writes a report by hand. There is no count of calls, refusals, retries or fallbacks to engine tools.
The 2.0.0 goal is automatic problem reporting with two paths:

| Path | Audience | Transport |
| --- | --- | --- |
| Horde telemetry | Studios that run Horde and opt in per project | Engine `StudioTelemetry`, `AnalyticsHorde` provider |
| Local report | Every user, offline | `Tools/friction-report.py` reads the local call log |

Both paths use the same statistics and the same refusal codes.

## 3. Architecture

```text
FRecordingToolset (TurboMCP calls)  --\
                                       +--> FTurboMCPCallLog::Write --> disk sink (on by default, local)
FTurboMCPAnalyticsProvider (engine) --/            |
                                                   +--> observer --> FTurboMCPTelemetryEmitter
                                                                       |  aggregator (pure core)
                                                                       v
                                                    ITurboMCPTelemetrySink --> FStudioTelemetry::RecordEvent
```

* `FTurboMCPCallLog` stays the single source of truth. A new observer hook in `Write` passes each
  record to the emitter before the disk-log enable check. The disk log and telemetry are
  independent: either one can be on without the other.
* The emitter reads only these record fields: phase, source, toolset, tool, error flag, refusal
  code, duration, result size and argument hash. It never reads the arguments or the result text.
* The call log computes the argument hash. The emitter receives the hash, never the arguments.
* `FTurboMCPTelemetryAggregator` (`TurboMCPTelemetryCore.h`) holds the windows, the percentiles,
  the friction rules and the event allowlist. It uses no engine telemetry type, so an automation
  test runs it with a fake sink and no network.
* `FStudioTelemetrySink` (`TurboMCPTelemetry.cpp`) is the only code that includes
  `StudioTelemetry.h`. It converts a core event into `FAnalyticsEventAttribute` values.

### 3.1 Records that the emitter counts

| Record | Counted as | Reason |
| --- | --- | --- |
| `phase=end`, `source=plugin` | One TurboMCP call | Full detail from the recorder |
| `phase=end`, `source=engine`, toolset is not a TurboMCP toolset | One engine call | Engine event only |
| `phase=end`, `source=engine`, TurboMCP toolset | Skipped | The plugin record already counts the call |
| `phase=end`, `source=engine`, `(top-level).call_tool` | Skipped | The engine writes a second record for the tool that the dispatcher ran |
| `phase=start`, `phase=rotate` | Skipped | Not a completed call |

### 3.2 Threads and locks

`FScopedCall::Finish` can run on a worker thread (future continuation). The emitter guards its
aggregator with one lock. The flush runs on the game thread from `FTSTicker`. The flush takes the
window under the lock, then builds and records the events after it releases the lock. The emitter
MUST NOT call the sink while it holds its lock: `FStudioTelemetry::RecordEvent` takes the engine
lock, and `EndSession` broadcasts `OnEndSession` while it holds that engine lock.

### 3.3 Session lifetime

| Trigger | Action |
| --- | --- |
| Module start, telemetry enabled, sink ready | Send `TurboMCP.Session.Start` |
| Module start, sink not ready | Hold the start event. Send it at the first flush that finds the sink ready |
| Ticker, every `FlushIntervalSeconds` | Send the window events. If the sink is not ready, drop the window and count it |
| `FStudioTelemetry::GetOnEndSession` (engine pre-exit) | Flush the last window, send `TurboMCP.Session.End` |
| Module shutdown, before the engine session ends | Flush the last window, send `TurboMCP.Session.End` |

`TurboMCP.Session.End` is sent once at most. The engine ends its session from
`FCoreDelegates::OnEnginePreExit`, which runs before module shutdown. The `OnEndSession` binding
is therefore the normal path for the last window.

## 4. Refusal codes (part A)

### 4.1 The closed set

| Code | Meaning | Outcome class |
| --- | --- | --- |
| `policy` | Tool controls or the tool policy disabled the tool | Blocked |
| `play_session` | A play or simulate session blocks the call | Blocked |
| `foreign_transaction` | An editor transaction that the call does not own is open | Blocked |
| `unsafe_scope` | The editor state or the request scope is unsafe for the change | Blocked |
| `unknown_tool` | The tool name does not exist in the toolset | Failed |
| `unknown_field` | An argument field is unknown, duplicated or in conflict with its alias | Failed |
| `invalid_argument` | An argument value is malformed or out of range | Failed |
| `not_found` | A target (asset, graph, node, pin, property) does not resolve | Failed |
| `ambiguous_id` | An identifier matches more than one target | Failed |
| `stale_state` | A plan, fingerprint or reader is stale | Failed |
| `read_only_file` | The file on disk is read-only | Failed |
| `checkout_required` | Source control requires a checkout first | Failed |
| `budget` | An output or work budget stops the call | Failed |
| `unsupported_kind` | The asset, node or property kind is not supported | Failed |
| `verify_failed` | The tool cannot verify the state that it made | Failed |
| `engine_error` | The engine dispatch or the plugin reported an internal error | Failed |
| `other` | A refusal or failure that has no stable code | Failed |

A call with no refusal code is `Succeeded`. The outcome class is a fixed function of the code.

### 4.2 The result line

`FTurboMCPResult` gets a field `Refusal`. `RenderLine` appends `"refusal": "<code>"` when the
outcome is `refused` or `failed`. When the writer leaves `Refusal` empty, `RenderLine` derives
the code from `Code` with the table in 4.3. The key is optional and appended, as ARC02 allows. The
Python reader `Tools/tmcp_result.py` accepts the key and rejects a value outside the closed set.

### 4.3 Classification of existing result codes

| Result `code` | Refusal code |
| --- | --- |
| `invalid_request`, `graph_name_required` | `invalid_argument` |
| `pie_active`, `simulating` | `play_session` |
| `foreign_transaction` | `foreign_transaction` |
| `unsafe_edit_context`, `undo_unavailable`, `source_protected`, `compile_baseline_required`, `compile_in_progress`, `busy`, `shutting_down` | `unsafe_scope` |
| `asset_unresolved`, `target_unresolved`, `graph_missing`, `source_missing`, `target_missing`, `reader_missing` | `not_found` |
| `stale_readers` | `stale_state` |
| `readback_mismatch`, `graph_nodecount_mismatch`, `target_not_created`, `rollback_failed`, `rollback_unverified`, `constructor_changed_live_state`, `notification_state_mismatch`, `property_read_incomplete`, `inventory_incomplete` | `verify_failed` |
| `transaction_already_open`, `transaction_not_open` | `engine_error` |
| `compile_required`, `editor_busy`, `editor_not_idle`, `registry_busy` | `unsafe_scope` |
| `source_connections_remaining` | `verify_failed` |
| `connection_refused`, `inventory_registry_failed` | `engine_error` |
| `widget_replace_unsafe` | `unsafe_scope` |
| `widget_class_incompatible` | `unsupported_kind` |
| Any code that a token in 4.1 names exactly | That code |
| Suffix `_missing`, `_unresolved`, `_not_found` | `not_found` |
| Suffix `_ambiguous` | `ambiguous_id` |
| Suffix `_mismatch`, `_unverified`, `_incomplete` | `verify_failed` |
| Prefix `invalid_` | `invalid_argument` |
| Prefix `stale_` | `stale_state` |
| Any other code | `other` |

### 4.4 Classification at the recorder

`FRecordingToolset` is the choke point for every TurboMCP call. It sets the code explicitly for its
own refusals, and it reads the tool answer for the others.

| Recorder decision | Code |
| --- | --- |
| Unknown tool name | `unknown_tool` |
| Tool disabled by policy | `policy` |
| Read refused during play | `play_session` |
| Alias conflict or alias type error | `unknown_field` |
| Asset edit during play | `play_session` |
| Asset edit with an open transaction | `foreign_transaction` |
| Asset edit off the game thread or without an editor | `unsafe_scope` |
| Answer carries a final `tmcp-result-v1` line | Its `refusal` key, else 4.3 applied to its `code`, when the outcome is `refused` or `failed` |
| Answer has no result line, first token `error:`, `refused:` or `failed:` in any case | The text rule below, `other` when no phrase matches |
| Answer has no result line, `unchanged: refused` or `unchanged` with `refused:` on the next line | The text rule below, `other` when no phrase matches |
| Answer has no result line, engine error carrier | `engine_error` |
| Answer has no result line, any other first token | No code |
| Engine record (`source=engine`) with `error=true` | `engine_error`, applied by the readers (emitter and `friction-report.py`) |

The first-token rule is a statistics fallback for tools that do not write a result line yet. It
never writes a result line and never changes the answer. A bare `unchanged:` gives no code, because
that prefix marks both refusals and successful no-op answers. A refusal site with that prefix therefore
writes its result line with `TurboMCPRefuse` or `TurboMCPFail` (`TurboMCPResult.h`). The recorder finds the result line
in the raw answer and in the engine `returnValue` envelope, where its quotes are escaped.

The text rule (`TurboMCPRefusal::FromRefusalText`) reads the first line after the token, up to 512
characters. It first removes quoted values and content paths, so the name of an asset cannot decide
the code. It searches the line without case for the phrases of the `TextRules` table in
`TurboMCPRefusal.cpp`, in table order. The first phrase found gives the code. A specific phrase
comes before a general one, for example `idle editor` (`unsafe_scope`) before `requires`
(`invalid_argument`). `Tools/friction-report.py` holds the same rows, and
`Tools/test-friction-report.py` compares the two tables. The same suite reads every fixed refusal
text of the plugin source and fails when a text gives `other` and is not in its short list of
wrapper texts. A new refusal text therefore needs a phrase row or a result line. The suite also lists
each `unchanged:` site. It fails when a site has no code and is in neither of its two lists: the
successful no-op answers, and the few sites whose code is written elsewhere. It also checks that no
fixed reason of a plan gives `other`.

### 4.5 The call log record

`FTurboMCPCallLog::FEntry` gets two fields. Both are appended to the JSON line only when set, so
the established fields keep their names and order.

| JSON key | Type | Set on |
| --- | --- | --- |
| `refusal` | String, a code from 4.1 | `end` records with a code |
| `args_hash` | String, 16 lowercase hex digits | `end` records of plugin calls with arguments |

`args_hash` is the first 8 bytes of the SHA-1 digest of the UTF-8 argument text. The Python tool
recomputes the same value from a record that keeps its full `arguments` field.

### 4.6 Migration scope

This change classifies at the two central points: `FTurboMCPResult::RenderLine` and the recorder.
It does not change the human text of a refusal. About 1200 refusal sites build free text with
`error:`, `refused:` or `unchanged:` and have no result line. In 2.1.0 the text rule of 4.4
classifies these sites centrally. Of the fixed refusal texts with `error:`, `refused:`,
`failed:` or `unchanged` plus `refused`, 8 wrapper texts keep `other`. Texts that consist only
of a run-time value are classified at run time and have no fixed count. The refusals that start with
a bare `unchanged:` write an exact code at the site.

The text rule does not read an answer that starts with `partial:` or `unconfirmed:`. Such an answer
always has a result line, and its `code` is a code from 4.1:

| Answer | Writer | Outcome in the line |
| --- | --- | --- |
| A write stopped, or its state is not verified | `TurboMCPFail` | `failed`, with `refusal` |
| Nothing was read, for example during the registry scan | `TurboMCPRefuse` | `refused`, with `refusal` |
| A part of the request is done and nothing is lost | `TurboMCPPartial` | `partial`, without `refusal` |

The call log counts no refusal for the outcome `partial`. `Tools/test-friction-report.py` lists each
site and fails when a site has no code.

## 5. Event schema

Every event carries `Schema=1`. Every event carries `ProjectTag` when the setting is not empty.
The allowlist below is exact. A test compares the C++ table with this table. The emitter
validates each event against the allowlist before it calls the sink, and drops an event that fails.

| Event | Fields |
| --- | --- |
| `TurboMCP.Session.Start` | `Schema`, `ProjectTag`, `PluginVersion`, `EngineVersion`, `Context`, `ToolsetCount`, `FlushIntervalSeconds`, `PerCallEvents` |
| `TurboMCP.Session.End` | `Schema`, `ProjectTag`, `PluginVersion`, `EngineVersion`, `Context`, `ToolsetCount`, `SessionSeconds`, `Windows`, `DroppedWindows`, `RejectedEvents` |
| `TurboMCP.ToolUsage.Window` | `Schema`, `ProjectTag`, `Window`, `WindowSeconds`, `Origin`, `Toolset`, `Tool`, `AccessMode`, `Resolved`, `Calls`, `Succeeded`, `Failed`, `Blocked`, `DurationMsP50`, `DurationMsP95`, `DurationMsMax` |
| `TurboMCP.Error.Category` | `Schema`, `ProjectTag`, `Window`, `Code`, `Count` |
| `TurboMCP.Friction.Window` | `Schema`, `ProjectTag`, `Window`, `Toolset`, `Tool`, `RefusalCode`, `Refusals`, `FallbackToEngine`, `Retries`, `OversizeResponses` |
| `TurboMCP.Call` | `Schema`, `ProjectTag`, `Origin`, `Toolset`, `Tool`, `AccessMode`, `Resolved`, `Outcome`, `RefusalCode`, `DurationMs`, `Oversize` |

`TurboMCP.Call` is a debug event. The emitter sends it only when `bEmitPerCallEvents=true`.

### 5.1 Field values

| Field | Values |
| --- | --- |
| `Context` | `Editor`, `Commandlet`, `HordeAgent` (`UE_HORDE_JOBID` or `-HordeJobId=` is set) |
| `Origin` | `TurboMCP`, `Engine` |
| `AccessMode` | `Read`, `Look`, `Preview`, `Edit` from the TurboMCP tool prefix; `Engine` for engine calls; `Unknown` |
| `Outcome` | `Succeeded`, `Failed`, `Blocked` |
| `Code`, `RefusalCode` | A code from 4.1, or `none` in `TurboMCP.Friction.Window` and `TurboMCP.Call` |
| `Window` | Window index in the editor session, from 1 |
| `DurationMs*` | Milliseconds, rounded to 0.01 ms. Nearest-rank percentiles over the window samples |
| `PluginVersion` | `VersionName` of the TurboMCP plugin descriptor |
| `EngineVersion` | `Major.Minor.Patch` only, without changelist or branch |
| Other numbers | Integer counts |

Every string value matches `[A-Za-z0-9_.:()+-]{1,96}`. The check rejects free text, paths with
slashes and spaces. An event that fails the check is dropped and counted in `RejectedEvents`.

### 5.2 Window aggregation

* One `TurboMCP.ToolUsage.Window` event per tool and origin with at least one call in the window.
* One `TurboMCP.Error.Category` event per code with a nonzero count in the window.
* One `TurboMCP.Friction.Window` event per TurboMCP tool and code with a nonzero friction count.
* At most 256 tool rows per window. Further tools merge into the tool `(overflow)`.
* At most 2048 duration samples per tool row. After that, the aggregator replaces samples with a
  seeded reservoir rule. `DurationMsMax` stays exact.

### 5.3 Friction rules (part B)

| Counter | Rule |
| --- | --- |
| `Refusals` | TurboMCP calls in the window with this refusal code |
| `FallbackToEngine` | A TurboMCP refusal, then an engine call of the same family within 5 calls and 120 s. One refusal triggers one fallback at most. The count goes to the row of the refused tool and its code |
| `Retries` | A TurboMCP call with the same tool and the same `args_hash` as one of the 5 previous calls within 120 s. The count goes to the row of the repeated tool and the code of the earlier call (`none` when it had no code) |
| `OversizeResponses` | A TurboMCP call whose result has at least 20000 characters (`FEntry::LargeCallChars`). The count goes to the row of the tool and its code |

"Same session" means the same editor process. The plugin record has no MCP session id: in 5.9,
`FToolCallContext` carries only `ToolCallId`, `CancellationToken` and `CaptureBuffer`. When several
agents share one editor, the 5-call and 120-second bounds limit false fallbacks and false retries.

### 5.4 Tool families for the fallback rule

`docs/audit/tool-routing.json` gives a family to each TurboMCP tool, but engine tools have no
family. A small keyword table gives one family to both sides. The C++ table
(`TurboMCPTelemetryCore.cpp`) and the Python table (`friction-report.py`) are the same; a Python
test compares them. The text is the tool stem after `TurboMCP` (TurboMCP calls) or
`<toolset>.<tool>` with bare names (engine calls). The text and each keyword split into CamelCase
words. A keyword matches a run of whole words, case-insensitive. The first matching row wins.

| Order | Family | Keywords |
| --- | --- | --- |
| 1 | `material` | `Material`, `Materials` |
| 2 | `widget` | `Widget`, `Widgets`, `UMG`, `CommonUI`, `MVVM`, `Slate`, `Menu` |
| 3 | `vision` | `Capture`, `Screenshot`, `Viewport` |
| 4 | `play` | `Play`, `PIE`, `Input` |
| 5 | `diagnostics` | `Log`, `Logs`, `Trace`, `Stat`, `Stats`, `Diagnostic`, `Diagnostics`, `Console`, `Perf`, `Profiler` |
| 6 | `asset-and-data` | `Asset`, `Assets`, `DataTable`, `DataAsset`, `Enum`, `Struct`, `SourceControl`, `Vcs`, `Checkout`, `Save`, `Package`, `Refs`, `Redirector` |
| 7 | `graph` | `Graph`, `Blueprint`, `Node`, `Nodes`, `Pin`, `Pins`, `Function`, `Variable`, `Variables`, `Vars`, `Event`, `Knot`, `Knots`, `Comment`, `Comments`, `Tidy` |
| 8 | `other` | No keyword matched. `other` never matches a fallback |

Whole words keep `Stat` out of `StateTree` and `PIE` out of `Pipeline`.

### 5.5 Names that leave the process

| Tool | Name sent |
| --- | --- |
| TurboMCP tool that is an `AICallable` function of a TurboMCP toolset | Bare name |
| TurboMCP toolset | Bare name |
| Any other name in a TurboMCP record (for example an unknown tool name) | `hash:` and 12 hex digits of SHA-1 |
| Engine tool not resolved by the provider | `hash:` and the 12 BLAKE3 hex digits that the provider keeps |
| Engine top-level tool (`(top-level)` toolset) | Bare name |
| Engine tool whose toolset module belongs to a plugin loaded from the engine directory | Bare names |
| Any other engine tool (project or marketplace toolset) | `hash:` names |

The engine check uses `IPluginManager::GetModuleOwnerPlugin(<module>)` and
`IPlugin::GetLoadedFrom() == EPluginLoadedFrom::Engine`. The module is the first segment of the
registry name, because `FFunctionLibraryToolset::GetToolsetClassName` builds `<Module>.<Class>`.
The emitter caches the answer per toolset and evaluates it on the game thread.

## 6. Privacy rules

* TurboMCP never sends arguments, asset paths, map names, result content or error text.
* TurboMCP never adds a login, a machine name or an IP address.
* An unknown tool name stays a hash (5.5).
* The allowlist and the value check (5.1) enforce these rules at run time, before the sink.
* The local call log keeps its ARC14 status: on by default, local, and it can contain project text.
  `friction-report.py` prints only counts and the names of 5.5.

The engine adds data that TurboMCP does not control. Verified in the 5.9 source:

| Engine data | Source |
| --- | --- |
| Default attributes on every event: `Session_ID`, `Session_StartUTC`, and the session context (`ProjectName`, `ProjectID`, `Build_Configuration`, `Build_BranchName`, `Build_Changelist`, `Config_*`, `Hardware_Platform`) when `SendSessionContext=true` | `StudioTelemetry.cpp`, `StartSession` |
| `Horde_ServerURL`, `Horde_JobID`, `Horde_StepID`, `Horde_StepName`, `Horde_TemplateName` on a Horde job | `StudioTelemetry.cpp`, `StartSession` |
| `User_ID` and the command line only when `SendUserData=true`; CPU and OS data only when `SendHardwareData` or `SendOSData` is true | `StudioTelemetry.cpp`, `StartSession` |
| The OS user name as the ET `UserID` query parameter, always | `StudioTelemetry.cpp` calls `SetUserID(FPlatformProcess::UserName(false))`; `IAnalyticsProviderET.cpp` `ExecuteRequest` appends `&UserID=` |

`BaseEngine.ini` sets `SendHardwareData=true` and `SendOSData=true` in `[StudioTelemetry.Config]`.
The `-ANALYTICSUSERID=` override does not help: the ET provider reads it in its constructor, and
`StartSession` sets the OS user name after that. This is decision D4.

## 7. Settings and consent

`UTurboMCPTelemetrySettings`, section `[/Script/TurboMCP.TurboMCPTelemetrySettings]` of the
project `Config/DefaultEditor.ini` (`config=Editor`, `defaultconfig`). The module samples the
settings at start; a change needs an editor restart.

| Key | Default | Meaning |
| --- | --- | --- |
| `bEnabled` | `false` | Opt-in per project |
| `FlushIntervalSeconds` | `300` | Window length, clamped to 60 to 3600 s |
| `bEmitPerCallEvents` | `false` | Debug only: one `TurboMCP.Call` event per call |
| `ProjectTag` | empty | Optional label, `[A-Za-z0-9_.-]{1,32}`. An invalid tag is not sent |

Kill switch: the environment variable `TURBOMCP_TELEMETRY` with the value `0`, `false`, `off` or
`no` (case-insensitive) stops telemetry for the user. The variable cannot enable telemetry.
Telemetry also requires `Enable TurboMCP` in the user preferences, because the module installs no
hook when TurboMCP is off.

## 8. Engine dependency

| Fact | 5.9 source |
| --- | --- |
| `FStudioTelemetry` is a runtime module `StudioTelemetry` in `Engine/Source/Runtime/StudioTelemetry` | `StudioTelemetry.build.cs` |
| `Engine/Plugins/Experimental/StudioTelemetry` holds only `Resources/Icon128.png`. It has no `.uplugin` and no module | Directory listing |
| `FStudioTelemetry::Get`, `RecordEvent`, `IsSessionRunning`, `GetOnEndSession` are exported non-virtual members of a static instance | `StudioTelemetry.h` |
| `IMPLEMENT_MODULE` creates a second instance. `FModuleManager::GetModulePtr` does not return `Get()` | `StudioTelemetry.cpp` |
| The plugin `EditorTelemetry` (Experimental, `EnabledByDefault=true`, `PostConfigInit`) calls `FStudioTelemetry::Get().StartSession()` | `EditorTelemetryModule.cpp`, `EditorTelemetry.uplugin` |
| `IsSessionRunning` is true only when at least one provider exists | `StudioTelemetry.cpp` |
| `RecordEvent` locks a critical section and does nothing without a session | `StudioTelemetry.cpp` |

Decision: `TurboMCP.Build.cs` adds `StudioTelemetry` and `Analytics` as private module
dependencies. A runtime-optional dependency is not possible: every useful entry point is an
exported non-virtual member, so the plugin must link the module. `TurboMCP.uplugin` needs no
change, because `StudioTelemetry` is an engine module and not a plugin. The plugin does not depend
on `EditorTelemetry`. Without a running session, the sink reports "not ready" and the emitter
drops windows. This is the "absent or not initialised" case.

## 9. Horde configuration example

Put the provider section in the project `Config/DefaultEngine.ini`. The broadcast provider reads
every `GEngineIni` section whose name contains `StudioTelemetry.Provider`.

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

What was verified in the 5.9 source, and what was not:

| Item | Status | Source |
| --- | --- | --- |
| Section match on `StudioTelemetry.Provider`; keys `Enabled` (default true), `UsageType` (required, must contain `Editor` in an editor build), `ProviderModule`, `Name` (required, unique) | Verified | `AnalyticsProviderBroadcast.cpp` |
| `-ST_Provider=<Name>` selects one provider | Verified | `AnalyticsProviderBroadcast.cpp` |
| `[StudioTelemetry.Config]` keys `SendTelemetry`, `SendUserData`, `SendHardwareData`, `SendOSData`, `SendSessionContext`; command line `-ST_SendTelemetry=` and the others | Verified | `StudioTelemetry.cpp` `LoadConfiguration` |
| Keys `APIKeyET`, `APIServerET`, `APIEndpointET`, `AppVersionET`, `UseLegacyProtocol`, `AppEnvironment`, `UploadType` | Verified | `AnalyticsET.h`, `AnalyticsET.cpp` |
| Defaults `AppEnvironment=datacollector-binary`, `UploadType=eteventstream`; empty `APIKeyET` is fatal | Verified | `AnalyticsET.h`, `IAnalyticsProviderET.cpp` |
| `AnalyticsHorde` replaces the server with `-HordeServerUrl=` or `UE_HORDE_URL`, and the path with `-HordeTelemetryApi=` or `UE_HORDE_TELEMETRY_API` | Verified | `AnalyticsHorde.cpp` |
| Horde server routes `POST /api/v1/telemetry` and `POST /api/v1/telemetry/{storeId}`, requires `appId`, `appVersion`, `appEnvironment`, `uploadType`, and accepts only the ET event stream upload type | Verified | `Programs/Horde/Plugins/Analytics/HordeServer.Analytics/Telemetry/TelemetryController.cs` |
| The store id `engine` exists on a given Horde server, and the server binds `eteventstream` to its enum | Not verified | Server configuration |
| An end-to-end delivery to a Horde server | Not verified | No server, no editor build |

## 10. Local path (part C)

`Tools/friction-report.py` reads `Saved/Logs/TurboMCPCalls.jsonl.1` and then
`Saved/Logs/TurboMCPCalls.jsonl` (the call log of `FTurboMCPCallLog::GetLogFilePath`). It applies
the rules of 3.1, 4.4 and 5.3 with the same bounds and family table. For each tool it prints calls,
refusals by code, fallbacks, retries and oversize responses, as a table or as JSON. For a record
without `refusal`, the script applies the first-token rule of 4.4 to the stored result text. For a
record without `args_hash`, it hashes the full `arguments` field, unless the record says that
argument bytes were omitted.

## 11. Session report items (part D)

The `turbomcp-session-report` skill writes JSON Lines items first, then the Markdown report.
`Tools/feedback-items.py` validates the items, allocates IDs, computes the signature
`tool|refusal_code`, merges the statistics of `friction-report.py --json`, and writes one issue
draft per signature. It writes files only. It never calls GitHub. The schema is in
[the item format](../../skills/turbomcp-session-report/references/items-format.md). The flow is in
[the feedback flow](../feedback-flow.md). The user guide is [telemetry](../user/telemetry.md).

## 12. Tests

| Test | Layer | Covers |
| --- | --- | --- |
| `TurboMCP.Refusal.Codes` (C++) | Offline automation | Token round trip, 4.3 table, suffix rules, outcome class, answer classification (raw line, escaped envelope, legacy tokens, `unchanged:`) |
| `TurboMCP.Refusal.Answers` (C++) | Offline automation | `TurboMCPRefuse` and `TurboMCPFail` lines, the code of a refused plan of each graph tool |
| `TurboMCP.Result.RefusalKey` (C++) | Offline automation | `refusal` key on refused and failed lines, absent on other outcomes |
| `TurboMCP.Telemetry.Aggregation` (C++) | Offline automation | Counts, outcome classes, percentiles, maximum, overflow row, error categories |
| `TurboMCP.Telemetry.Friction` (C++) | Offline automation | Fallback bounds and family, one fallback per refusal, retries, oversize |
| `TurboMCP.Telemetry.Allowlist` (C++) | Offline automation | Every built event passes; unknown field, unknown event and free-text value fail |
| `TurboMCP.Telemetry.Gates` (C++) | Offline automation | Setting off, kill switch values, sink not ready (start held, windows dropped), single end event, record conversion and skips |
| `Tools/test-result-contract.py` | Offline | Reader accepts a valid `refusal` and rejects an unknown one |
| `Tools/test-friction-report.py` | Offline | Synthetic log: counts, codes, fallback, retry, oversize, rotation order, table and JSON output, C++ table parity, a code for each `unchanged:` refusal site |
| `Tools/test-feedback-items.py` | Offline | Schema, sanitization, ID allocation, signature, merge, drafts, no overwrite |

## 13. Risks

| Risk | Mitigation |
| --- | --- |
| The build was not run. An API misread is a compile error | Every engine call was read in the 5.9 source (section 8 and the report) |
| The first-token fallback counts some answers wrongly | It is limited to `error:`, `refused:`, `failed:` and marked `other` |
| Engine records for TurboMCP toolsets are skipped by name | The rule is the existing `BareName` rule of the recorder |
| A slow sink stalls the game thread at flush | At most about 1000 events per window; the ET provider queues events and sends them on its own tick |
| The engine sends the OS user name to Horde | Documented; decision D4 |
| Several agents in one editor mix their fallbacks and retries | Bounded by 5 calls and 120 s; documented |

## 14. Decisions for the owner

| ID | Decision | Default taken |
| --- | --- | --- |
| D1 | Channel | Engine `StudioTelemetry` only, no direct endpoint |
| D2 | Consent | Opt-in per project (`bEnabled`), per-user kill switch `TURBOMCP_TELEMETRY=0` |
| D3 | Context | Interactive editor and Horde agents; `Context` tells them apart |
| D4 | The engine sends the OS user name as the ET `UserID` | Document it; do not patch the engine |
| D5 | Retries count identical calls after any outcome, not only after a refusal | Any outcome |
| D6 | The first-token fallback for tools without a result line | On, code `other` |
| D7 | `verify_failed`, `unknown_tool`, `invalid_argument` and `stale_state` extend the proposed code list | Added |
| D8 | Plugin version name for 2.0.0 in `TurboMCP.uplugin` | Not changed by this work |
