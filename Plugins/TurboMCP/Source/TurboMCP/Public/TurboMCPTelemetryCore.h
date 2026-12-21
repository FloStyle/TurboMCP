// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// The pure core of the usage telemetry: windows, percentiles, friction rules, public names and the
// event allowlist. docs/design/v2-telemetry-and-friction.md sections 5 and 6 define the behavior.
// This file uses no engine telemetry type, so an automation test runs it with a fake sink and no
// network. TurboMCPTelemetry.cpp connects it to the call log and to FStudioTelemetry.

#pragma once

#include "CoreMinimal.h"
#include "TurboMCPRefusal.h"

/** Which writer of the call log produced the call. */
enum class ETurboMCPTelemetryOrigin : uint8
{
	TurboMCP,
	Engine,
};

/** One completed call, as the aggregator receives it. It holds no argument and no result text. */
struct FTurboMCPTelemetryCall
{
	/** TurboMCP: the bare toolset name. Engine: the registry name as the provider recorded it. */
	FString Toolset;
	/** TurboMCP: the bare tool name. Engine: the tool name as the provider recorded it. */
	FString Tool;
	ETurboMCPTelemetryOrigin Origin = ETurboMCPTelemetryOrigin::TurboMCP;
	/** False when the engine provider could not resolve the hashed names. */
	bool bResolved = true;
	ETurboMCPRefusal Refusal = ETurboMCPRefusal::None;
	double DurationMs = 0.0;
	/** Characters in the result, or a negative value when the size is not measured. */
	int32 ResultChars = -1;
	/** `args_hash` of the call log record, zero when unknown. */
	uint64 ArgumentsHash = 0;
	/** Monotonic time of the record, in seconds. */
	double TimeSeconds = 0.0;
};

/** One event attribute. The kind decides how the sink encodes the value. */
struct FTurboMCPTelemetryAttribute
{
	enum class EKind : uint8
	{
		String,
		Integer,
		Number,
		Boolean,
	};

	FString Name;
	EKind Kind = EKind::String;
	FString Text;
	int64 Integer = 0;
	double Number = 0.0;
	bool bBoolean = false;
};

/** One event, before the sink converts it. */
struct FTurboMCPTelemetryEvent
{
	FString Name;
	TArray<FTurboMCPTelemetryAttribute> Attributes;

	void AddString(const TCHAR* InName, const FString& InValue);
	void AddInteger(const TCHAR* InName, int64 InValue);
	void AddNumber(const TCHAR* InName, double InValue);
	void AddBoolean(const TCHAR* InName, bool bInValue);

	/** The attribute with this name, or null. */
	const FTurboMCPTelemetryAttribute* Find(const TCHAR* InName) const;
};

/** The destination of the events. The editor uses FStudioTelemetry; the tests use a fake. */
class ITurboMCPTelemetrySink
{
public:
	virtual ~ITurboMCPTelemetrySink() = default;

	/** True when an event sent now can reach a provider. */
	virtual bool IsReady() const = 0;

	/** Sends one event that passed the allowlist. Must be thread safe. */
	virtual void Record(const FTurboMCPTelemetryEvent& InEvent) = 0;
};

/** The bounds of section 5.2 and 5.3. */
struct FTurboMCPTelemetryLimits
{
	int32 FallbackMaxCalls = 5;
	double FallbackMaxSeconds = 120.0;
	int32 RetryMaxCalls = 5;
	double RetryMaxSeconds = 120.0;
	/** Same threshold as `FTurboMCPCallLog::FEntry::LargeCallChars`. */
	int32 OversizeChars = 20000;
	int32 MaxSamplesPerTool = 2048;
	int32 MaxToolsPerWindow = 256;
};

/** The facts that the session events report. */
struct FTurboMCPTelemetrySessionInfo
{
	FString PluginVersion;
	FString EngineVersion;
	FString Context;
	int32 ToolsetCount = 0;
	int32 FlushIntervalSeconds = 300;
	bool bPerCallEvents = false;
	/** Empty, or a tag that passed `TurboMCPTelemetry::IsValidProjectTag`. */
	FString ProjectTag;
};

/** Section 5.5: the rule that decides which names may leave the process. */
struct FTurboMCPTelemetryNaming
{
	/** Bare names of the AICallable functions of the TurboMCP toolsets. */
	TSet<FString> KnownTurboMCPTools;
	/** Bare names of the TurboMCP toolsets. */
	TSet<FString> KnownTurboMCPToolsets;
	/** True when a module belongs to a plugin loaded from the engine directory. Unset means false. */
	TFunction<bool(const FString& InModule)> IsEngineModule;

	/** The public toolset and tool names of one call. */
	void Publish(ETurboMCPTelemetryOrigin InOrigin, const FString& InToolset, const FString& InTool,
		FString& OutToolset, FString& OutTool) const;
};

/** One tool row of a window. */
struct FTurboMCPTelemetryToolRow
{
	FString Toolset;
	FString Tool;
	ETurboMCPTelemetryOrigin Origin = ETurboMCPTelemetryOrigin::TurboMCP;
	bool bResolved = true;
	int32 Calls = 0;
	int32 Succeeded = 0;
	int32 Failed = 0;
	int32 Blocked = 0;
	TArray<float> DurationsMs;
	int32 SamplesSeen = 0;
	double MaxMs = 0.0;
};

/** One friction row of a window: a TurboMCP tool and a refusal code (`None` allowed). */
struct FTurboMCPTelemetryFrictionRow
{
	FString Toolset;
	FString Tool;
	ETurboMCPRefusal Code = ETurboMCPRefusal::None;
	int32 Refusals = 0;
	int32 FallbackToEngine = 0;
	int32 Retries = 0;
	int32 OversizeResponses = 0;
};

/** The counts of one window. */
struct FTurboMCPTelemetryWindow
{
	TMap<FString, FTurboMCPTelemetryToolRow> Tools;
	TMap<FString, FTurboMCPTelemetryFrictionRow> Friction;
	int32 ErrorCounts[static_cast<int32>(ETurboMCPRefusal::Count)] = {};

	bool IsEmpty() const { return Tools.IsEmpty() && Friction.IsEmpty(); }
};

/**
 * Counts calls into windows and applies the friction rules. Not thread safe: the owner holds a lock.
 * The friction history survives a window change, so a fallback can follow a refusal of the
 * previous window.
 */
class FTurboMCPTelemetryAggregator
{
public:
	explicit FTurboMCPTelemetryAggregator(const FTurboMCPTelemetryLimits& InLimits = FTurboMCPTelemetryLimits());

	void Add(const FTurboMCPTelemetryCall& InCall);

	/** Moves the current window out and starts an empty one. */
	void TakeWindow(FTurboMCPTelemetryWindow& OutWindow);

	const FTurboMCPTelemetryWindow& PeekWindow() const { return Window; }

private:
	struct FRecentRefusal
	{
		FString Toolset;
		FString Tool;
		const TCHAR* Family = nullptr;
		ETurboMCPRefusal Code = ETurboMCPRefusal::None;
		double TimeSeconds = 0.0;
		uint64 CallIndex = 0;
	};

	struct FRecentCall
	{
		FString Toolset;
		FString Tool;
		uint64 ArgumentsHash = 0;
		ETurboMCPRefusal Code = ETurboMCPRefusal::None;
		double TimeSeconds = 0.0;
		uint64 CallIndex = 0;
	};

	FTurboMCPTelemetryToolRow& FindOrAddTool(const FTurboMCPTelemetryCall& InCall);
	FTurboMCPTelemetryFrictionRow& FindOrAddFriction(const FString& InToolset, const FString& InTool, ETurboMCPRefusal InCode);
	void AddSample(FTurboMCPTelemetryToolRow& Row, double InDurationMs);

	FTurboMCPTelemetryLimits Limits;
	FTurboMCPTelemetryWindow Window;
	TArray<FRecentRefusal> RecentRefusals;
	TArray<FRecentCall> RecentCalls;
	uint64 CallIndex = 0;
	uint32 ReservoirState = 0x2545F491u;
	FString KeyBuffer;
};

namespace TurboMCPTelemetry
{
	/** The last dotted segment of a name. */
	FString BareName(const FString& InName);

	/** `hash:` and the first 12 hex digits of the SHA-1 of the UTF-8 name. */
	FString HashName(const FString& InName);

	/** Section 5.4: the family of a TurboMCP tool stem or of an engine `<toolset>.<tool>` text. */
	const TCHAR* FamilyOf(const FString& InText);

	/** The family of one call, as the friction rules use it. */
	const TCHAR* FamilyOfCall(ETurboMCPTelemetryOrigin InOrigin, const FString& InToolset, const FString& InTool);

	/** `Read`, `Look`, `Preview`, `Edit`, `Engine` or `Unknown`. */
	const TCHAR* AccessModeOf(ETurboMCPTelemetryOrigin InOrigin, const FString& InTool);

	/** Section 5.1: the only characters and lengths that a string value may have. */
	bool IsAllowedValue(const FString& InValue);

	/** Section 7: `[A-Za-z0-9_.-]{1,32}`. */
	bool IsValidProjectTag(const FString& InTag);

	/** Nearest-rank percentile of sorted samples, `InFraction` in (0, 1]. Zero for no sample. */
	double Percentile(const TArray<float>& InSortedSamples, double InFraction);

	/** Rounds a duration to 0.01 ms. */
	double RoundDuration(double InMs);

	/** The allowed fields of an event, or null for an unknown event. */
	const TArray<FString>* AllowedFields(const FString& InEventName);

	/** Section 5: the event is known, every field is allowed once, and every value is allowed. */
	bool Validate(const FTurboMCPTelemetryEvent& InEvent, FString& OutError);

	void BuildSessionStart(const FTurboMCPTelemetrySessionInfo& InInfo, FTurboMCPTelemetryEvent& OutEvent);

	void BuildSessionEnd(const FTurboMCPTelemetrySessionInfo& InInfo, double InSessionSeconds, int32 InWindows,
		int32 InDroppedWindows, int32 InRejectedEvents, FTurboMCPTelemetryEvent& OutEvent);

	/** The window events in a stable order: tool usage, error categories, friction. */
	void BuildWindowEvents(const FTurboMCPTelemetryWindow& InWindow, int32 InWindowIndex, double InWindowSeconds,
		const FTurboMCPTelemetryNaming& InNaming, const FString& InProjectTag, TArray<FTurboMCPTelemetryEvent>& OutEvents);

	/** The debug event of one call. */
	void BuildCallEvent(const FTurboMCPTelemetryCall& InCall, const FTurboMCPTelemetryNaming& InNaming,
		const FString& InProjectTag, int32 InOversizeChars, FTurboMCPTelemetryEvent& OutEvent);
}
