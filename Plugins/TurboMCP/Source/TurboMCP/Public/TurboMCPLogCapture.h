// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "Containers/Array.h"
#include "Containers/UnrealString.h"
#include "CoreTypes.h"
#include "Logging/LogVerbosity.h"
#include "Logging/TokenizedMessage.h"
#include "Misc/OutputDevice.h"

/**
 * Counts engine log warnings raised while one tool call runs.
 *
 * `E-SAVE` and `E-COMPILE` must report "no engine log text" (`02_PRINCIPLES.md`
 * P6) while still telling the caller that a save raised warnings, and which
 * asset raised them. Counting is how both can be true: the text never reaches
 * the result, but the number and the owning asset do.
 *
 * Use one instance only for the span of a single tool call. It attaches to
 * `GLog` on construction and detaches on destruction, so a nested or leaked
 * capture cannot swallow warnings from unrelated work.
 *
 * Only messages raised on the thread that created the capture are recorded.
 * A tool call runs on the game thread, and engine logging from other threads
 * during a save belongs to other work, so counting it would attribute a warning
 * to the wrong asset.
 *
 * The device MUST be unbuffered (`CanBeUsedOnMultipleThreads` returns true).
 * The redirector gives a buffered device its lines on the dedicated log thread
 * (`OutputDeviceRedirector.cpp`, `TryStartDedicatedPrimaryThread`), and the
 * thread filter above rejects every line of a buffered device. An unbuffered
 * device gets each line synchronously on the thread that logged it, with or
 * without `-NoLogThread`, so the counts are complete when the call reads them.
 * Lines from other threads only pay one thread id compare.
 */
class FTurboMCPLogCapture : public FOutputDevice
{
public:
	/** One captured warning, with the text kept for the count and the summary. */
	struct FEntry
	{
		FString Category;
		FString Message;
		ELogVerbosity::Type Verbosity = ELogVerbosity::Log;
	};

	FTurboMCPLogCapture();
	~FTurboMCPLogCapture();

	// Not copyable: it owns a registration on GLog.
	FTurboMCPLogCapture(const FTurboMCPLogCapture&) = delete;
	FTurboMCPLogCapture& operator=(const FTurboMCPLogCapture&) = delete;

	//~ Begin FOutputDevice
	virtual void Serialize(const TCHAR* InMessage, ELogVerbosity::Type InVerbosity,
		const FName& InCategory) override;
	virtual void SerializeRecord(const UE::FLogRecord& InRecord) override;
	virtual bool CanBeUsedOnAnyThread() const override { return true; }
	virtual bool CanBeUsedOnMultipleThreads() const override { return true; }
	//~ End FOutputDevice

	/** How many warnings were raised while this capture was attached. Exact past the storage cap. */
	int32 WarningCount() const { return WarningTotal; }

	/** How many errors were raised while this capture was attached. */
	int32 ErrorCount() const { return ErrorCountValue; }

	/**
	 * How many warnings arrived while a labelled span was running.
	 *
	 * Used to attribute warnings to one asset: mark the start, save the asset,
	 * then ask how many arrived since. The engine's save paths do not tag their
	 * log lines with the asset, so a span is the only honest attribution.
	 */
	int32 WarningCountSince(int32 InMark) const
	{
		return FMath::Max(0, WarningTotal - InMark);
	}

	/** The current warning total, to pass back into WarningCountSince later. */
	int32 Mark() const { return WarningTotal; }

	/**
	 * A short phrase for the first warnings since a mark, with no log noise.
	 *
	 * Returns at most InMax entries, trimmed to their first line, because engine
	 * log lines can run long and multi-line and `P6` forbids flooding a result.
	 */
	FString SummariseSince(int32 InMark, int32 InMax = 3) const;

	/**
	 * How many errors arrived while a labelled span was running.
	 *
	 * `T04`: an ensure that fires while `GEnsuresAreErrors` is set is logged at
	 * `Error` rather than at `Warning` (`AssertionMacros.cpp:679`), so a span
	 * that can only answer for warnings is blind to exactly the case that task
	 * exists for. `Mark()` is not index-compatible with this count: marks index
	 * the warning store, while this is a running error total read as a pair.
	 */
	int32 ErrorCountSince(int32 InMarkErrorTotal) const;

	/**
	 * The first errors logged since an error mark, each on its own line.
	 *
	 * A compile that logged an engine error must list it rather than only
	 * counting it, which is what `T04`'s "lists each ensure and each error"
	 * asks for. Bounded by InMax and trimmed to one line each, as the warning
	 * summary is, so `P6` still holds.
	 */
	FString SummariseErrorsSince(int32 InMarkErrorTotal, int32 InMax = 3) const;

	/** The current error total, to pass back into the two methods above. */
	int32 ErrorMark() const { return ErrorCountValue; }

	/**
	 * Removes the log copy of compiler messages from the lines since the two marks, and from the totals.
	 *
	 * The engine also writes each compiler message to `LogBlueprint` (`FCompilerResultsLog::InternalLogMessage`),
	 * so a caller that reports the compiler log would count and print each message two times. One message
	 * removes one line, so the messages of another compile in the same span stay.
	 */
	void RemoveCompilerMessages(int32 InWarningMark, int32 InErrorMark, const TArray<TSharedRef<FTokenizedMessage>>& InMessages);

	/**
	 * How many engine ensures fired while this capture was attached.
	 *
	 * One ensure logs many `Error` lines (heading, message and stack), so the
	 * error count cannot tell a caller that an ensure fired. The engine starts
	 * exactly one line of each ensure with `Ensure condition failed:`
	 * (`AssertionMacros.cpp`), and that line is what this counts.
	 */
	int32 EnsureCount() const { return EnsureTotal; }

	/** The current ensure total, to pass back into the two methods below. */
	int32 EnsureMark() const { return EnsureTotal; }

	/** How many ensures fired since an ensure mark. */
	int32 EnsureCountSince(int32 InMarkEnsureTotal) const
	{
		return FMath::Max(0, EnsureTotal - InMarkEnsureTotal);
	}

	/**
	 * The first line of the first ensure since an ensure mark, with its message.
	 *
	 * Empty when no ensure fired, or when the ensure is past the storage cap.
	 * The text is one line: the condition line, then " -- " and the message line
	 * when the engine logged one.
	 */
	FString FirstEnsureSince(int32 InMarkEnsureTotal) const;

private:
	/** Records one line that the owner thread logged. */
	void RecordLine(const TCHAR* InMessage, ELogVerbosity::Type InVerbosity, const FName& InCategory);

	/** True for the severities that this capture records. */
	static bool IsRecorded(ELogVerbosity::Type InVerbosity);
	/** Detaches from GLog. Called by the destructor and safe to call twice. */
	void Detach();

	/**
	 * The stored warnings.
	 *
	 * Named distinctly from WarningCount() because a member and a member function
	 * sharing one name does not compile.
	 */
	TArray<FEntry> WarningEntries;

	/** Every warning, also the ones past the storage cap. */
	int32 WarningTotal = 0;

	/**
	 * The stored errors, capped exactly as the warnings are.
	 *
	 * Stored as well as counted because `T04` asks a compile to LIST each error
	 * the engine logged. The count stays exact past the cap, so a caller is
	 * never told a smaller number than was raised.
	 */
	TArray<FEntry> ErrorEntries;

	int32 ErrorCountValue = 0;

	/** The first line of each stored ensure, capped. */
	TArray<FString> EnsureLines;

	/** Every ensure, also the ones past the storage cap. */
	int32 EnsureTotal = 0;

	/**
	 * True after an ensure line, until the next recorded line.
	 *
	 * The engine logs the ensure message on the line after the condition line
	 * (`FDebug::LogFormattedMessageWithCallstack`). The condition alone often
	 * does not name the asset, and the message does.
	 */
	bool bAwaitEnsureMessage = false;

	/** The thread that created this capture; only its messages are recorded. */
	uint32 OwnerThreadId = 0;

	/** True while this device is registered on GLog. */
	bool bAttached = false;
};
