// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "TurboMCPCallLog.h"
#include "TurboMCPTelemetryCore.h"

/** Why telemetry is on or off for this editor session. */
enum class ETurboMCPTelemetryGate : uint8
{
	On,
	OffBySetting,
	OffByKillSwitch,
};

/**
 * Receives the call log records, counts them in windows and sends aggregated events to a sink.
 * docs/design/v2-telemetry-and-friction.md section 3 defines the lifetime.
 *
 * `Observe` is thread safe. `Flush` and `End` run on the game thread. The emitter never calls the
 * sink while it holds its own lock, because the engine sink takes the engine telemetry lock.
 */
class FTurboMCPTelemetryEmitter
{
public:
	struct FOptions
	{
		FTurboMCPTelemetrySessionInfo Session;
		FTurboMCPTelemetryLimits Limits;
		FTurboMCPTelemetryNaming Naming;
	};

	struct FStats
	{
		int32 Windows = 0;
		int32 DroppedWindows = 0;
		int32 RejectedEvents = 0;
		bool bStartSent = false;
		bool bEnded = false;
	};

	FTurboMCPTelemetryEmitter(TSharedRef<ITurboMCPTelemetrySink> InSink, FOptions InOptions, double InNowSeconds);

	/** Counts one call log record. Skips records that section 3.1 does not count. */
	void Observe(const FTurboMCPCallLog::FEntry& InEntry, double InNowSeconds);

	/** Sends the held start event and the current window. Drops the window when the sink is not ready. */
	void Flush(double InNowSeconds);

	/** Flushes the last window and sends `TurboMCP.Session.End`, once. Later calls do nothing. */
	void End(double InNowSeconds);

	FStats GetStats() const;

	/** Section 3.1: the call of a record, or false for a record that is not counted. */
	static bool ToCall(const FTurboMCPCallLog::FEntry& InEntry, double InNowSeconds, FTurboMCPTelemetryCall& OutCall);

	/** Section 7: the setting and the kill switch value decide. The variable cannot turn telemetry on. */
	static ETurboMCPTelemetryGate EvaluateGate(bool bSettingEnabled, const FString& InKillSwitchValue);

	/** Starts the editor emitter when the gate is on. Called by the module at start. */
	static void StartForEditor();

	/** Ends the editor emitter. Called by the module at shutdown. Safe without a start. */
	static void StopForEditor();

private:
	/** Validates and records one event. Never called with `Mutex` held. */
	void Send(const FTurboMCPTelemetryEvent& InEvent);

	TSharedRef<ITurboMCPTelemetrySink> Sink;
	FOptions Options;

	mutable FCriticalSection Mutex;
	FTurboMCPTelemetryAggregator Aggregator;
	FStats Stats;
	double SessionStartSeconds = 0.0;
	double WindowStartSeconds = 0.0;
	int32 WindowIndex = 0;
};
