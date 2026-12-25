// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPLogCapture.h"

#include "HAL/PlatformTLS.h"
#include "Logging/LogMacros.h"
#include "Logging/StructuredLog.h"
#include "Misc/OutputDeviceRedirector.h"
#include "Misc/StringBuilder.h"

namespace
{
	/**
	 * How many log lines one capture may keep.
	 *
	 * `P6` forbids flooding a result, and a save can raise hundreds of lines. The
	 * count stays exact past this cap because it is kept separately; only the
	 * stored text is capped, and nothing in a result depends on text that was
	 * dropped.
	 */
	constexpr int32 MaxStoredWarnings = 256;

	/** Characters of one log line kept for the summary. */
	constexpr int32 MaxStoredLineChars = 200;

	/** Ensure lines kept. A compile result names only the first one. */
	constexpr int32 MaxStoredEnsures = 16;

	/** The part of a line that the capture stores, without a line break. */
	FString StoredLine(FString Message)
	{
		Message.TrimStartAndEndInline();
		int32 Newline = INDEX_NONE;
		if (Message.FindChar(TEXT('\n'), Newline))
		{
			Message.LeftInline(Newline);
			Message.TrimEndInline();
		}
		return Message;
	}

	FString CutLine(const FString& Line)
	{
		return Line.Len() > MaxStoredLineChars ? Line.Left(MaxStoredLineChars).TrimEnd() + TEXT("...") : Line;
	}
}

FTurboMCPLogCapture::FTurboMCPLogCapture()
{
	OwnerThreadId = FPlatformTLS::GetCurrentThreadId();

	if (GLog != nullptr)
	{
		// GLog routes to every registered device, so adding this one leaves the
		// editor's own log output untouched.
		GLog->AddOutputDevice(this);
		bAttached = true;
	}
}

FTurboMCPLogCapture::~FTurboMCPLogCapture()
{
	Detach();
}

void FTurboMCPLogCapture::Detach()
{
	if (bAttached && GLog != nullptr)
	{
		GLog->RemoveOutputDevice(this);
	}
	bAttached = false;
}

bool FTurboMCPLogCapture::IsRecorded(ELogVerbosity::Type InVerbosity)
{
	const ELogVerbosity::Type Level =
		static_cast<ELogVerbosity::Type>(InVerbosity & ELogVerbosity::VerbosityMask);
	return Level == ELogVerbosity::Warning || Level == ELogVerbosity::Error
		|| Level == ELogVerbosity::Fatal;
}

void FTurboMCPLogCapture::Serialize(
	const TCHAR* InMessage,
	ELogVerbosity::Type InVerbosity,
	const FName& InCategory)
{
	// Only the thread that owns this capture. Engine log lines arrive from many
	// threads, and a warning raised elsewhere during a save belongs to other
	// work, so counting it would blame the wrong asset. The device is unbuffered,
	// so the owner thread is also the thread that logged the line.
	if (FPlatformTLS::GetCurrentThreadId() != OwnerThreadId)
	{
		return;
	}

	RecordLine(InMessage, InVerbosity, InCategory);
}

void FTurboMCPLogCapture::SerializeRecord(const UE::FLogRecord& InRecord)
{
	// The base class formats every structured record before Serialize can
	// filter it. This device sees every line of every thread, so it filters
	// first and formats only the lines that it keeps.
	if (FPlatformTLS::GetCurrentThreadId() != OwnerThreadId || !IsRecorded(InRecord.GetVerbosity()))
	{
		return;
	}

	TStringBuilder<512> Text;
	InRecord.FormatMessageTo(Text);
	RecordLine(*Text, InRecord.GetVerbosity(), InRecord.GetCategory());
}

void FTurboMCPLogCapture::RecordLine(
	const TCHAR* InMessage,
	ELogVerbosity::Type InVerbosity,
	const FName& InCategory)
{
	if (!IsRecorded(InVerbosity))
	{
		return;
	}

	const ELogVerbosity::Type Level =
		static_cast<ELogVerbosity::Type>(InVerbosity & ELogVerbosity::VerbosityMask);
	const bool bIsError = Level != ELogVerbosity::Warning;

	FString Message = InMessage != nullptr ? InMessage : TEXT("");
	Message.TrimStartAndEndInline();

	// Keep the first line only. Engine warnings often carry a multi-line
	// callstack or a dump that has no place in a tool result.
	FString SecondLine;
	int32 Newline = INDEX_NONE;
	if (Message.FindChar(TEXT('\n'), Newline))
	{
		SecondLine = Message.Mid(Newline + 1);
		Message.LeftInline(Newline);
		Message.TrimEndInline();
		int32 SecondNewline = INDEX_NONE;
		if (SecondLine.FindChar(TEXT('\n'), SecondNewline))
		{
			SecondLine.LeftInline(SecondNewline);
		}
		SecondLine.TrimStartAndEndInline();
	}

	Message = CutLine(Message);

	// A compile must state that an ensure fired. The condition line and
	// the message line arrive as two log lines, or as one line with a newline
	// when a debugger is attached.
	if (Message.StartsWith(TEXT("Ensure condition failed:")))
	{
		++EnsureTotal;
		bAwaitEnsureMessage = false;
		if (EnsureLines.Num() < MaxStoredEnsures)
		{
			FString EnsureText = Message;
			if (!SecondLine.IsEmpty())
			{
				EnsureText += TEXT(" -- ") + SecondLine.Left(MaxStoredLineChars);
			}
			else
			{
				bAwaitEnsureMessage = true;
			}
			EnsureLines.Add(MoveTemp(EnsureText));
		}
	}
	else if (bAwaitEnsureMessage)
	{
		bAwaitEnsureMessage = false;
		// A bare ensure() has no message; its next line is the stack heading.
		if (!Message.IsEmpty() && !Message.StartsWith(TEXT("Stack:")))
		{
			EnsureLines.Last() += TEXT(" -- ") + Message;
		}
	}

	if (bIsError)
	{
		// Errors are counted exactly, and their first line is KEPT because `T04` requires a compile to
		// list each error the engine logged. `E-SAVE` still reports only its own error for a failed
		// save, and never asks for these, so the storage costs that path nothing.
		++ErrorCountValue;

		if (ErrorEntries.Num() >= MaxStoredWarnings)
		{
			return;
		}

		FEntry ErrorEntry;
		ErrorEntry.Category = InCategory.ToString();
		ErrorEntry.Message = MoveTemp(Message);
		ErrorEntry.Verbosity = Level;
		ErrorEntries.Add(MoveTemp(ErrorEntry));
		return;
	}

	++WarningTotal;

	if (WarningEntries.Num() >= MaxStoredWarnings)
	{
		// Past the cap only the count grows, so the reported number stays true.
		return;
	}

	FEntry Entry;
	Entry.Category = InCategory.ToString();
	Entry.Message = MoveTemp(Message);
	Entry.Verbosity = Level;
	WarningEntries.Add(MoveTemp(Entry));
}

FString FTurboMCPLogCapture::SummariseSince(int32 InMark, int32 InMax) const
{
	// The mark is a warning TOTAL. The store equals the total until the cap, so
	// the clamp gives the first stored entry after the mark.
	const int32 FirstIndex = FMath::Clamp(InMark, 0, WarningEntries.Num());
	const int32 Available = WarningEntries.Num() - FirstIndex;
	if (WarningCountSince(InMark) <= 0)
	{
		return FString();
	}

	FString Summary;
	const int32 Shown = FMath::Min(Available, InMax);
	for (int32 Index = 0; Index < Shown; ++Index)
	{
		const FEntry& Entry = WarningEntries[FirstIndex + Index];
		Summary += FString::Printf(TEXT("\n      %s: %s"), *Entry.Category, *Entry.Message);
	}

	const int32 NotShown = WarningCountSince(InMark) - Shown;
	if (NotShown > 0)
	{
		Summary += FString::Printf(TEXT("\n      (%d more warning(s) not shown)"), NotShown);
	}

	return Summary;
}

int32 FTurboMCPLogCapture::ErrorCountSince(int32 InMarkErrorTotal) const
{
	return FMath::Max(0, ErrorCountValue - InMarkErrorTotal);
}

FString FTurboMCPLogCapture::SummariseErrorsSince(int32 InMarkErrorTotal, int32 InMax) const
{
	// The mark is an error TOTAL, so the entries it already covered are the ones that total counts.
	// Both are capped at the same value, so the number already stored is the total, until the cap is
	// passed - past it the entries stop growing while the total keeps rising, and only the count is
	// reported for the entries that were never stored.
	const int32 StoredBeforeMark = FMath::Min(InMarkErrorTotal, ErrorEntries.Num());
	const int32 Available = ErrorEntries.Num() - StoredBeforeMark;
	if (Available <= 0)
	{
		return FString();
	}

	FString Summary;
	const int32 Shown = FMath::Min(Available, InMax);
	for (int32 Index = 0; Index < Shown; ++Index)
	{
		const FEntry& Entry = ErrorEntries[StoredBeforeMark + Index];
		Summary += FString::Printf(TEXT("\n      %s: %s"), *Entry.Category, *Entry.Message);
	}

	if (Available > Shown)
	{
		Summary += FString::Printf(TEXT("\n      (%d more error(s) not shown)"), Available - Shown);
	}

	return Summary;
}

void FTurboMCPLogCapture::RemoveCompilerMessages(int32 InWarningMark, int32 InErrorMark,
	const TArray<TSharedRef<FTokenizedMessage>>& InMessages)
{
	static const FString Marker = TEXT("[Compiler] ");
	static const FString Category = TEXT("LogBlueprint");
	int32 UnmatchedWarnings = 0;
	int32 UnmatchedErrors = 0;
	for (const TSharedRef<FTokenizedMessage>& Compiled : InMessages)
	{
		const EMessageSeverity::Type Severity = Compiled->GetSeverity();
		const bool bError = Severity == EMessageSeverity::Error;
		if (!bError && Severity != EMessageSeverity::Warning && Severity != EMessageSeverity::PerformanceWarning)
		{
			continue;
		}
		TArray<FEntry>& Entries = bError ? ErrorEntries : WarningEntries;
		int32& Total = bError ? ErrorCountValue : WarningTotal;
		const FString Text = StoredLine(Compiled->ToText().ToString());
		bool bFound = false;
		for (int32 Index = FMath::Clamp(bError ? InErrorMark : InWarningMark, 0, Entries.Num()); Index < Entries.Num() && !bFound; ++Index)
		{
			const FEntry& Entry = Entries[Index];
			const int32 At = Entry.Category == Category ? Entry.Message.Find(Marker, ESearchCase::CaseSensitive) : INDEX_NONE;
			// The stored line was cut after the asset prefix, so the message is cut at the same column.
			if (At != INDEX_NONE && CutLine(Entry.Message.Left(At + Marker.Len()) + Text) == Entry.Message)
			{
				Entries.RemoveAt(Index);
				--Total;
				bFound = true;
			}
		}
		if (!bFound)
		{
			++(bError ? UnmatchedErrors : UnmatchedWarnings);
		}
	}
	// A line past the storage cap has only its count.
	WarningTotal -= FMath::Clamp(WarningTotal - FMath::Max(InWarningMark, WarningEntries.Num()), 0, UnmatchedWarnings);
	ErrorCountValue -= FMath::Clamp(ErrorCountValue - FMath::Max(InErrorMark, ErrorEntries.Num()), 0, UnmatchedErrors);
}

FString FTurboMCPLogCapture::FirstEnsureSince(int32 InMarkEnsureTotal) const
{
	const int32 Index = FMath::Max(0, InMarkEnsureTotal);
	return EnsureLines.IsValidIndex(Index) ? EnsureLines[Index] : FString();
}
