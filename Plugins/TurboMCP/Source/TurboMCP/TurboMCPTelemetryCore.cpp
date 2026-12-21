// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPTelemetryCore.h"

#include "Containers/StringConv.h"
#include "Misc/SecureHash.h"

namespace
{
	const TCHAR* OverflowName = TEXT("(overflow)");

	struct FFamilyRule
	{
		const TCHAR* Family;
		const TCHAR* Keyword;
	};

	// docs/design/v2-telemetry-and-friction.md section 5.4. Tools/friction-report.py reads this
	// table from this file and its test fails when the two disagree. One keyword per row, first
	// match wins, a keyword matches whole words of the CamelCase text.
	const FFamilyRule FamilyRules[] = {
		{ TEXT("material"), TEXT("Material") },
		{ TEXT("material"), TEXT("Materials") },
		{ TEXT("widget"), TEXT("Widget") },
		{ TEXT("widget"), TEXT("Widgets") },
		{ TEXT("widget"), TEXT("UMG") },
		{ TEXT("widget"), TEXT("CommonUI") },
		{ TEXT("widget"), TEXT("MVVM") },
		{ TEXT("widget"), TEXT("Slate") },
		{ TEXT("widget"), TEXT("Menu") },
		{ TEXT("vision"), TEXT("Capture") },
		{ TEXT("vision"), TEXT("Screenshot") },
		{ TEXT("vision"), TEXT("Viewport") },
		{ TEXT("play"), TEXT("Play") },
		{ TEXT("play"), TEXT("PIE") },
		{ TEXT("play"), TEXT("Input") },
		{ TEXT("diagnostics"), TEXT("Log") },
		{ TEXT("diagnostics"), TEXT("Logs") },
		{ TEXT("diagnostics"), TEXT("Trace") },
		{ TEXT("diagnostics"), TEXT("Stat") },
		{ TEXT("diagnostics"), TEXT("Stats") },
		{ TEXT("diagnostics"), TEXT("Diagnostic") },
		{ TEXT("diagnostics"), TEXT("Diagnostics") },
		{ TEXT("diagnostics"), TEXT("Console") },
		{ TEXT("diagnostics"), TEXT("Perf") },
		{ TEXT("diagnostics"), TEXT("Profiler") },
		{ TEXT("asset-and-data"), TEXT("Asset") },
		{ TEXT("asset-and-data"), TEXT("Assets") },
		{ TEXT("asset-and-data"), TEXT("DataTable") },
		{ TEXT("asset-and-data"), TEXT("DataAsset") },
		{ TEXT("asset-and-data"), TEXT("Enum") },
		{ TEXT("asset-and-data"), TEXT("Struct") },
		{ TEXT("asset-and-data"), TEXT("SourceControl") },
		{ TEXT("asset-and-data"), TEXT("Vcs") },
		{ TEXT("asset-and-data"), TEXT("Checkout") },
		{ TEXT("asset-and-data"), TEXT("Save") },
		{ TEXT("asset-and-data"), TEXT("Package") },
		{ TEXT("asset-and-data"), TEXT("Refs") },
		{ TEXT("asset-and-data"), TEXT("Redirector") },
		{ TEXT("graph"), TEXT("Graph") },
		{ TEXT("graph"), TEXT("Blueprint") },
		{ TEXT("graph"), TEXT("Node") },
		{ TEXT("graph"), TEXT("Nodes") },
		{ TEXT("graph"), TEXT("Pin") },
		{ TEXT("graph"), TEXT("Pins") },
		{ TEXT("graph"), TEXT("Function") },
		{ TEXT("graph"), TEXT("Variable") },
		{ TEXT("graph"), TEXT("Variables") },
		{ TEXT("graph"), TEXT("Vars") },
		{ TEXT("graph"), TEXT("Event") },
		{ TEXT("graph"), TEXT("Knot") },
		{ TEXT("graph"), TEXT("Knots") },
		{ TEXT("graph"), TEXT("Comment") },
		{ TEXT("graph"), TEXT("Comments") },
		{ TEXT("graph"), TEXT("Tidy") },
	};

	const TCHAR* OtherFamily = TEXT("other");

	struct FEventSchema
	{
		const TCHAR* Event;
		const TCHAR* Fields;
	};

	// Section 5: the exact allowlist. Tools/test-friction-report.py compares it with the design.
	const FEventSchema EventSchemas[] = {
		{ TEXT("TurboMCP.Session.Start"), TEXT("Schema,ProjectTag,PluginVersion,EngineVersion,Context,ToolsetCount,FlushIntervalSeconds,PerCallEvents") },
		{ TEXT("TurboMCP.Session.End"), TEXT("Schema,ProjectTag,PluginVersion,EngineVersion,Context,ToolsetCount,SessionSeconds,Windows,DroppedWindows,RejectedEvents") },
		{ TEXT("TurboMCP.ToolUsage.Window"), TEXT("Schema,ProjectTag,Window,WindowSeconds,Origin,Toolset,Tool,AccessMode,Resolved,Calls,Succeeded,Failed,Blocked,DurationMsP50,DurationMsP95,DurationMsMax") },
		{ TEXT("TurboMCP.Error.Category"), TEXT("Schema,ProjectTag,Window,Code,Count") },
		{ TEXT("TurboMCP.Friction.Window"), TEXT("Schema,ProjectTag,Window,Toolset,Tool,RefusalCode,Refusals,FallbackToEngine,Retries,OversizeResponses") },
		{ TEXT("TurboMCP.Call"), TEXT("Schema,ProjectTag,Origin,Toolset,Tool,AccessMode,Resolved,Outcome,RefusalCode,DurationMs,Oversize") },
	};

	bool IsAsciiUpper(TCHAR C) { return C >= TEXT('A') && C <= TEXT('Z'); }
	bool IsAsciiLower(TCHAR C) { return C >= TEXT('a') && C <= TEXT('z'); }
	bool IsAsciiDigit(TCHAR C) { return C >= TEXT('0') && C <= TEXT('9'); }

	using FWords = TArray<FStringView, TInlineAllocator<16>>;

	/**
	 * CamelCase words. A word ends at a non-alphanumeric character, before an upper-case letter that
	 * follows a lower-case letter or a digit, before the last capital of an acronym that a lower-case
	 * letter follows, and between letters and digits. friction-report.py uses the same rule.
	 */
	void SplitWords(FStringView Text, FWords& Out)
	{
		Out.Reset();
		int32 Start = INDEX_NONE;
		for (int32 Index = 0; Index < Text.Len(); ++Index)
		{
			const TCHAR C = Text[Index];
			if (!IsAsciiUpper(C) && !IsAsciiLower(C) && !IsAsciiDigit(C))
			{
				if (Start != INDEX_NONE)
				{
					Out.Add(Text.Mid(Start, Index - Start));
					Start = INDEX_NONE;
				}
				continue;
			}
			if (Start == INDEX_NONE)
			{
				Start = Index;
				continue;
			}
			const TCHAR Previous = Text[Index - 1];
			const bool bNextLower = Index + 1 < Text.Len() && IsAsciiLower(Text[Index + 1]);
			const bool bBoundary =
				(IsAsciiUpper(C) && (IsAsciiLower(Previous) || IsAsciiDigit(Previous)))
				|| (IsAsciiUpper(C) && IsAsciiUpper(Previous) && bNextLower)
				|| (IsAsciiDigit(C) != IsAsciiDigit(Previous));
			if (bBoundary)
			{
				Out.Add(Text.Mid(Start, Index - Start));
				Start = Index;
			}
		}
		if (Start != INDEX_NONE)
		{
			Out.Add(Text.Mid(Start));
		}
	}

	bool ContainsWords(const FWords& Haystack, const FWords& Needle)
	{
		for (int32 Start = 0; Start + Needle.Num() <= Haystack.Num(); ++Start)
		{
			bool bMatch = true;
			for (int32 Offset = 0; Offset < Needle.Num() && bMatch; ++Offset)
			{
				bMatch = Haystack[Start + Offset].Equals(Needle[Offset], ESearchCase::IgnoreCase);
			}
			if (bMatch && Needle.Num() > 0)
			{
				return true;
			}
		}
		return false;
	}

	const TArray<FWords>& KeywordWords()
	{
		static const TArray<FWords> Words = []()
		{
			TArray<FWords> Result;
			Result.SetNum(static_cast<int32>(UE_ARRAY_COUNT(FamilyRules)));
			for (int32 Index = 0; Index < static_cast<int32>(UE_ARRAY_COUNT(FamilyRules)); ++Index)
			{
				SplitWords(FamilyRules[Index].Keyword, Result[Index]);
			}
			return Result;
		}();
		return Words;
	}

	const TMap<FString, TArray<FString>>& SchemaMap()
	{
		static const TMap<FString, TArray<FString>> Map = []()
		{
			TMap<FString, TArray<FString>> Result;
			for (const FEventSchema& Schema : EventSchemas)
			{
				TArray<FString> Fields;
				FString(Schema.Fields).ParseIntoArray(Fields, TEXT(","));
				Result.Add(FString(Schema.Event), MoveTemp(Fields));
			}
			return Result;
		}();
		return Map;
	}

	const TCHAR* OriginToken(ETurboMCPTelemetryOrigin Origin)
	{
		return Origin == ETurboMCPTelemetryOrigin::Engine ? TEXT("Engine") : TEXT("TurboMCP");
	}

	const TCHAR* OutcomeToken(ETurboMCPCallOutcome Outcome)
	{
		switch (Outcome)
		{
		case ETurboMCPCallOutcome::Succeeded: return TEXT("Succeeded");
		case ETurboMCPCallOutcome::Blocked:   return TEXT("Blocked");
		default:                              return TEXT("Failed");
		}
	}

	void AddCommon(FTurboMCPTelemetryEvent& Event, const TCHAR* Name, const FString& ProjectTag)
	{
		Event.Name = Name;
		Event.Attributes.Reset();
		Event.AddInteger(TEXT("Schema"), 1);
		if (!ProjectTag.IsEmpty())
		{
			Event.AddString(TEXT("ProjectTag"), ProjectTag);
		}
	}

	void AddSessionFacts(FTurboMCPTelemetryEvent& Event, const FTurboMCPTelemetrySessionInfo& Info)
	{
		Event.AddString(TEXT("PluginVersion"), Info.PluginVersion);
		Event.AddString(TEXT("EngineVersion"), Info.EngineVersion);
		Event.AddString(TEXT("Context"), Info.Context);
		Event.AddInteger(TEXT("ToolsetCount"), Info.ToolsetCount);
	}

	bool IsUsableDuration(double Ms)
	{
		return FMath::IsFinite(Ms) && Ms >= 0.0;
	}
}

void FTurboMCPTelemetryEvent::AddString(const TCHAR* InName, const FString& InValue)
{
	FTurboMCPTelemetryAttribute& Attribute = Attributes.AddDefaulted_GetRef();
	Attribute.Name = InName;
	Attribute.Kind = FTurboMCPTelemetryAttribute::EKind::String;
	Attribute.Text = InValue;
}

void FTurboMCPTelemetryEvent::AddInteger(const TCHAR* InName, int64 InValue)
{
	FTurboMCPTelemetryAttribute& Attribute = Attributes.AddDefaulted_GetRef();
	Attribute.Name = InName;
	Attribute.Kind = FTurboMCPTelemetryAttribute::EKind::Integer;
	Attribute.Integer = InValue;
}

void FTurboMCPTelemetryEvent::AddNumber(const TCHAR* InName, double InValue)
{
	FTurboMCPTelemetryAttribute& Attribute = Attributes.AddDefaulted_GetRef();
	Attribute.Name = InName;
	Attribute.Kind = FTurboMCPTelemetryAttribute::EKind::Number;
	Attribute.Number = InValue;
}

void FTurboMCPTelemetryEvent::AddBoolean(const TCHAR* InName, bool bInValue)
{
	FTurboMCPTelemetryAttribute& Attribute = Attributes.AddDefaulted_GetRef();
	Attribute.Name = InName;
	Attribute.Kind = FTurboMCPTelemetryAttribute::EKind::Boolean;
	Attribute.bBoolean = bInValue;
}

const FTurboMCPTelemetryAttribute* FTurboMCPTelemetryEvent::Find(const TCHAR* InName) const
{
	return Attributes.FindByPredicate([InName](const FTurboMCPTelemetryAttribute& Attribute)
	{
		return Attribute.Name.Equals(InName, ESearchCase::CaseSensitive);
	});
}

void FTurboMCPTelemetryNaming::Publish(ETurboMCPTelemetryOrigin InOrigin, const FString& InToolset, const FString& InTool,
	FString& OutToolset, FString& OutTool) const
{
	using namespace TurboMCPTelemetry;

	if (InToolset == OverflowName)
	{
		OutToolset = OverflowName;
		OutTool = OverflowName;
		return;
	}

	// A clear name that fails the value check is hashed, so no rule below can leak free text.
	auto Clear = [](const FString& Name)
	{
		return IsAllowedValue(Name) ? Name : HashName(Name);
	};

	if (InOrigin == ETurboMCPTelemetryOrigin::TurboMCP)
	{
		OutToolset = KnownTurboMCPToolsets.Contains(InToolset) ? Clear(InToolset) : HashName(InToolset);
		OutTool = KnownTurboMCPTools.Contains(InTool) ? Clear(InTool) : HashName(InTool);
		return;
	}

	// The provider writes an unresolved name as "(engine tool ending <12 hex digits>)". The digits
	// are already a one-way hash, so they are sent as they are.
	auto Unresolved = [](const FString& Name, FString& Out)
	{
		const TCHAR* Prefix = TEXT("(engine tool ending ");
		if (!Name.StartsWith(Prefix, ESearchCase::CaseSensitive))
		{
			return false;
		}
		FString Digits = Name.Mid(FCString::Strlen(Prefix));
		Digits.RemoveFromEnd(TEXT(")"));
		Out = TEXT("hash:") + Digits;
		if (!IsAllowedValue(Out))
		{
			Out = HashName(Name);
		}
		return true;
	};
	const bool bToolsetHashed = Unresolved(InToolset, OutToolset);
	const bool bToolHashed = Unresolved(InTool, OutTool);
	if (bToolsetHashed && bToolHashed)
	{
		return;
	}

	bool bEngineOwned = false;
	if (InToolset == TEXT("(top-level)"))
	{
		bEngineOwned = true;
	}
	else if (!bToolsetHashed)
	{
		// FFunctionLibraryToolset::GetToolsetClassName builds "<Module>.<Class>".
		FString Module;
		if (!InToolset.Split(TEXT("."), &Module, nullptr))
		{
			Module = InToolset;
		}
		bEngineOwned = IsEngineModule && IsEngineModule(Module);
	}
	if (!bToolsetHashed)
	{
		OutToolset = bEngineOwned ? Clear(BareName(InToolset)) : HashName(InToolset);
	}
	if (!bToolHashed)
	{
		OutTool = bEngineOwned ? Clear(BareName(InTool)) : HashName(InTool);
	}
}

FTurboMCPTelemetryAggregator::FTurboMCPTelemetryAggregator(const FTurboMCPTelemetryLimits& InLimits)
	: Limits(InLimits)
{
	KeyBuffer.Reserve(160);
}

FTurboMCPTelemetryToolRow& FTurboMCPTelemetryAggregator::FindOrAddTool(const FTurboMCPTelemetryCall& InCall)
{
	KeyBuffer.Reset();
	KeyBuffer.AppendChar(InCall.Origin == ETurboMCPTelemetryOrigin::Engine ? TEXT('e') : TEXT('t'));
	KeyBuffer.AppendChar(TEXT('|'));
	KeyBuffer += InCall.Toolset;
	KeyBuffer.AppendChar(TEXT('|'));
	KeyBuffer += InCall.Tool;
	if (FTurboMCPTelemetryToolRow* Existing = Window.Tools.Find(KeyBuffer))
	{
		return *Existing;
	}

	const bool bOverflow = Window.Tools.Num() >= Limits.MaxToolsPerWindow;
	if (bOverflow)
	{
		KeyBuffer.Reset();
		KeyBuffer.AppendChar(InCall.Origin == ETurboMCPTelemetryOrigin::Engine ? TEXT('e') : TEXT('t'));
		KeyBuffer += TEXT("|(overflow)");
		if (FTurboMCPTelemetryToolRow* Existing = Window.Tools.Find(KeyBuffer))
		{
			return *Existing;
		}
	}

	FTurboMCPTelemetryToolRow& Row = Window.Tools.Add(KeyBuffer);
	Row.Toolset = bOverflow ? FString(OverflowName) : InCall.Toolset;
	Row.Tool = bOverflow ? FString(OverflowName) : InCall.Tool;
	Row.Origin = InCall.Origin;
	Row.bResolved = bOverflow || InCall.bResolved;
	return Row;
}

FTurboMCPTelemetryFrictionRow& FTurboMCPTelemetryAggregator::FindOrAddFriction(
	const FString& InToolset, const FString& InTool, ETurboMCPRefusal InCode)
{
	KeyBuffer.Reset();
	KeyBuffer += InToolset;
	KeyBuffer.AppendChar(TEXT('|'));
	KeyBuffer += InTool;
	KeyBuffer.AppendChar(TEXT('|'));
	KeyBuffer += TurboMCPRefusal::ToToken(InCode);
	if (FTurboMCPTelemetryFrictionRow* Existing = Window.Friction.Find(KeyBuffer))
	{
		return *Existing;
	}

	const bool bOverflow = Window.Friction.Num() >= Limits.MaxToolsPerWindow;
	if (bOverflow)
	{
		KeyBuffer = TEXT("(overflow)|");
		KeyBuffer += TurboMCPRefusal::ToToken(InCode);
		if (FTurboMCPTelemetryFrictionRow* Existing = Window.Friction.Find(KeyBuffer))
		{
			return *Existing;
		}
	}

	FTurboMCPTelemetryFrictionRow& Row = Window.Friction.Add(KeyBuffer);
	Row.Toolset = bOverflow ? FString(OverflowName) : InToolset;
	Row.Tool = bOverflow ? FString(OverflowName) : InTool;
	Row.Code = InCode;
	return Row;
}

void FTurboMCPTelemetryAggregator::AddSample(FTurboMCPTelemetryToolRow& Row, double InDurationMs)
{
	Row.MaxMs = FMath::Max(Row.MaxMs, InDurationMs);
	++Row.SamplesSeen;
	if (Row.DurationsMs.Num() < Limits.MaxSamplesPerTool)
	{
		Row.DurationsMs.Add(static_cast<float>(InDurationMs));
		return;
	}
	// Seeded reservoir rule: each sample keeps an equal chance, and a run is repeatable.
	ReservoirState = ReservoirState * 1664525u + 1013904223u;
	const int32 Slot = static_cast<int32>(ReservoirState % static_cast<uint32>(Row.SamplesSeen));
	if (Slot < Row.DurationsMs.Num())
	{
		Row.DurationsMs[Slot] = static_cast<float>(InDurationMs);
	}
}

void FTurboMCPTelemetryAggregator::Add(const FTurboMCPTelemetryCall& InCall)
{
	++CallIndex;
	const double DurationMs = IsUsableDuration(InCall.DurationMs) ? InCall.DurationMs : 0.0;

	FTurboMCPTelemetryToolRow& Row = FindOrAddTool(InCall);
	++Row.Calls;
	switch (TurboMCPRefusal::OutcomeOf(InCall.Refusal))
	{
	case ETurboMCPCallOutcome::Succeeded: ++Row.Succeeded; break;
	case ETurboMCPCallOutcome::Blocked:   ++Row.Blocked; break;
	case ETurboMCPCallOutcome::Failed:    ++Row.Failed; break;
	}
	AddSample(Row, DurationMs);
	if (InCall.Refusal != ETurboMCPRefusal::None)
	{
		++Window.ErrorCounts[static_cast<int32>(InCall.Refusal)];
	}

	const uint64 Now = CallIndex;
	const double NowSeconds = InCall.TimeSeconds;
	RecentRefusals.RemoveAll([this, Now, NowSeconds](const FRecentRefusal& Entry)
	{
		return Now - Entry.CallIndex > static_cast<uint64>(Limits.FallbackMaxCalls)
			|| NowSeconds - Entry.TimeSeconds > Limits.FallbackMaxSeconds;
	});

	if (InCall.Origin == ETurboMCPTelemetryOrigin::Engine)
	{
		const TCHAR* Family = TurboMCPTelemetry::FamilyOfCall(InCall.Origin, InCall.Toolset, InCall.Tool);
		if (FCString::Strcmp(Family, OtherFamily) == 0)
		{
			return;
		}
		for (int32 Index = RecentRefusals.Num() - 1; Index >= 0; --Index)
		{
			// String compare: equal literals in different rows need not share one address.
			if (FCString::Strcmp(RecentRefusals[Index].Family, Family) == 0)
			{
				const FRecentRefusal& Matched = RecentRefusals[Index];
				++FindOrAddFriction(Matched.Toolset, Matched.Tool, Matched.Code).FallbackToEngine;
				RecentRefusals.RemoveAt(Index);
				break;
			}
		}
		return;
	}

	if (InCall.Refusal != ETurboMCPRefusal::None)
	{
		++FindOrAddFriction(InCall.Toolset, InCall.Tool, InCall.Refusal).Refusals;
		FRecentRefusal& Entry = RecentRefusals.AddDefaulted_GetRef();
		Entry.Toolset = InCall.Toolset;
		Entry.Tool = InCall.Tool;
		Entry.Family = TurboMCPTelemetry::FamilyOfCall(InCall.Origin, InCall.Toolset, InCall.Tool);
		Entry.Code = InCall.Refusal;
		Entry.TimeSeconds = NowSeconds;
		Entry.CallIndex = Now;
	}

	if (InCall.ResultChars >= Limits.OversizeChars)
	{
		++FindOrAddFriction(InCall.Toolset, InCall.Tool, InCall.Refusal).OversizeResponses;
	}

	if (InCall.ArgumentsHash == 0)
	{
		return;
	}
	RecentCalls.RemoveAll([this, Now, NowSeconds](const FRecentCall& Entry)
	{
		return Now - Entry.CallIndex > static_cast<uint64>(Limits.RetryMaxCalls)
			|| NowSeconds - Entry.TimeSeconds > Limits.RetryMaxSeconds;
	});
	for (int32 Index = RecentCalls.Num() - 1; Index >= 0; --Index)
	{
		const FRecentCall& Earlier = RecentCalls[Index];
		if (Earlier.ArgumentsHash == InCall.ArgumentsHash && Earlier.Tool == InCall.Tool && Earlier.Toolset == InCall.Toolset)
		{
			++FindOrAddFriction(InCall.Toolset, InCall.Tool, Earlier.Code).Retries;
			break;
		}
	}
	FRecentCall& Entry = RecentCalls.AddDefaulted_GetRef();
	Entry.Toolset = InCall.Toolset;
	Entry.Tool = InCall.Tool;
	Entry.ArgumentsHash = InCall.ArgumentsHash;
	Entry.Code = InCall.Refusal;
	Entry.TimeSeconds = NowSeconds;
	Entry.CallIndex = Now;
}

void FTurboMCPTelemetryAggregator::TakeWindow(FTurboMCPTelemetryWindow& OutWindow)
{
	OutWindow = MoveTemp(Window);
	Window = FTurboMCPTelemetryWindow();
}

namespace TurboMCPTelemetry
{
	FString BareName(const FString& InName)
	{
		int32 LastDot = INDEX_NONE;
		if (!InName.FindLastChar(TEXT('.'), LastDot) || LastDot + 1 >= InName.Len())
		{
			return InName;
		}
		return InName.Mid(LastDot + 1);
	}

	FString HashName(const FString& InName)
	{
		const FTCHARToUTF8 Utf8(*InName, InName.Len());
		uint8 Digest[FSHA1::DigestSize];
		FSHA1::HashBuffer(Utf8.Get(), Utf8.Length(), Digest);
		return TEXT("hash:") + BytesToHexLower(Digest, 6);
	}

	const TCHAR* FamilyOf(const FString& InText)
	{
		FWords Words;
		SplitWords(InText, Words);
		const TArray<FWords>& Keywords = KeywordWords();
		for (int32 Index = 0; Index < static_cast<int32>(UE_ARRAY_COUNT(FamilyRules)); ++Index)
		{
			if (ContainsWords(Words, Keywords[Index]))
			{
				return FamilyRules[Index].Family;
			}
		}
		return OtherFamily;
	}

	const TCHAR* FamilyOfCall(ETurboMCPTelemetryOrigin InOrigin, const FString& InToolset, const FString& InTool)
	{
		if (InOrigin == ETurboMCPTelemetryOrigin::TurboMCP)
		{
			const int32 Prefix = InTool.Find(TEXT("TurboMCP"), ESearchCase::CaseSensitive);
			return FamilyOf(Prefix == INDEX_NONE ? InTool : InTool.Mid(Prefix + 8));
		}
		return FamilyOf(BareName(InToolset) + TEXT(".") + BareName(InTool));
	}

	const TCHAR* AccessModeOf(ETurboMCPTelemetryOrigin InOrigin, const FString& InTool)
	{
		if (InOrigin == ETurboMCPTelemetryOrigin::Engine)
		{
			return TEXT("Engine");
		}
		static const TCHAR* Modes[] = { TEXT("Read"), TEXT("Look"), TEXT("Preview"), TEXT("Edit") };
		for (const TCHAR* Mode : Modes)
		{
			const int32 Length = FCString::Strlen(Mode);
			if (InTool.StartsWith(Mode, ESearchCase::CaseSensitive)
				&& FStringView(InTool).Mid(Length, 8).Equals(TEXT("TurboMCP"), ESearchCase::CaseSensitive))
			{
				return Mode;
			}
		}
		return TEXT("Unknown");
	}

	bool IsAllowedValue(const FString& InValue)
	{
		if (InValue.IsEmpty() || InValue.Len() > 96)
		{
			return false;
		}
		for (const TCHAR C : InValue)
		{
			const bool bAllowed = IsAsciiUpper(C) || IsAsciiLower(C) || IsAsciiDigit(C)
				|| C == TEXT('_') || C == TEXT('.') || C == TEXT(':') || C == TEXT('(') || C == TEXT(')')
				|| C == TEXT('+') || C == TEXT('-');
			if (!bAllowed)
			{
				return false;
			}
		}
		return true;
	}

	bool IsValidProjectTag(const FString& InTag)
	{
		if (InTag.IsEmpty() || InTag.Len() > 32)
		{
			return false;
		}
		for (const TCHAR C : InTag)
		{
			if (!IsAsciiUpper(C) && !IsAsciiLower(C) && !IsAsciiDigit(C) && C != TEXT('_') && C != TEXT('.') && C != TEXT('-'))
			{
				return false;
			}
		}
		return true;
	}

	double Percentile(const TArray<float>& InSortedSamples, double InFraction)
	{
		if (InSortedSamples.IsEmpty())
		{
			return 0.0;
		}
		const int32 Rank = FMath::CeilToInt32(FMath::Clamp(InFraction, 0.0, 1.0) * InSortedSamples.Num());
		return InSortedSamples[FMath::Clamp(Rank - 1, 0, InSortedSamples.Num() - 1)];
	}

	double RoundDuration(double InMs)
	{
		return IsUsableDuration(InMs) ? FMath::RoundToDouble(InMs * 100.0) / 100.0 : 0.0;
	}

	const TArray<FString>* AllowedFields(const FString& InEventName)
	{
		return SchemaMap().Find(InEventName);
	}

	bool Validate(const FTurboMCPTelemetryEvent& InEvent, FString& OutError)
	{
		const TArray<FString>* Fields = AllowedFields(InEvent.Name);
		if (Fields == nullptr)
		{
			OutError = TEXT("unknown event");
			return false;
		}
		if (InEvent.Find(TEXT("Schema")) == nullptr)
		{
			OutError = TEXT("missing Schema");
			return false;
		}
		for (int32 Index = 0; Index < InEvent.Attributes.Num(); ++Index)
		{
			const FTurboMCPTelemetryAttribute& Attribute = InEvent.Attributes[Index];
			if (!Fields->Contains(Attribute.Name))
			{
				OutError = TEXT("field not in the allowlist");
				return false;
			}
			for (int32 Other = 0; Other < Index; ++Other)
			{
				if (InEvent.Attributes[Other].Name == Attribute.Name)
				{
					OutError = TEXT("duplicate field");
					return false;
				}
			}
			if (Attribute.Kind == FTurboMCPTelemetryAttribute::EKind::String && !IsAllowedValue(Attribute.Text))
			{
				OutError = TEXT("string value outside the allowed characters");
				return false;
			}
			if (Attribute.Kind == FTurboMCPTelemetryAttribute::EKind::Number && !FMath::IsFinite(Attribute.Number))
			{
				OutError = TEXT("number is not finite");
				return false;
			}
		}
		return true;
	}

	void BuildSessionStart(const FTurboMCPTelemetrySessionInfo& InInfo, FTurboMCPTelemetryEvent& OutEvent)
	{
		AddCommon(OutEvent, TEXT("TurboMCP.Session.Start"), InInfo.ProjectTag);
		AddSessionFacts(OutEvent, InInfo);
		OutEvent.AddInteger(TEXT("FlushIntervalSeconds"), InInfo.FlushIntervalSeconds);
		OutEvent.AddBoolean(TEXT("PerCallEvents"), InInfo.bPerCallEvents);
	}

	void BuildSessionEnd(const FTurboMCPTelemetrySessionInfo& InInfo, double InSessionSeconds, int32 InWindows,
		int32 InDroppedWindows, int32 InRejectedEvents, FTurboMCPTelemetryEvent& OutEvent)
	{
		AddCommon(OutEvent, TEXT("TurboMCP.Session.End"), InInfo.ProjectTag);
		AddSessionFacts(OutEvent, InInfo);
		OutEvent.AddNumber(TEXT("SessionSeconds"), RoundDuration(InSessionSeconds));
		OutEvent.AddInteger(TEXT("Windows"), InWindows);
		OutEvent.AddInteger(TEXT("DroppedWindows"), InDroppedWindows);
		OutEvent.AddInteger(TEXT("RejectedEvents"), InRejectedEvents);
	}

	void BuildWindowEvents(const FTurboMCPTelemetryWindow& InWindow, int32 InWindowIndex, double InWindowSeconds,
		const FTurboMCPTelemetryNaming& InNaming, const FString& InProjectTag, TArray<FTurboMCPTelemetryEvent>& OutEvents)
	{
		OutEvents.Reserve(OutEvents.Num() + InWindow.Tools.Num() + InWindow.Friction.Num() + static_cast<int32>(ETurboMCPRefusal::Count));
		TArray<float> Sorted;
		FString Toolset;
		FString Tool;

		for (const TPair<FString, FTurboMCPTelemetryToolRow>& Pair : InWindow.Tools)
		{
			const FTurboMCPTelemetryToolRow& Row = Pair.Value;
			InNaming.Publish(Row.Origin, Row.Toolset, Row.Tool, Toolset, Tool);
			Sorted = Row.DurationsMs;
			Sorted.Sort();

			FTurboMCPTelemetryEvent& Event = OutEvents.AddDefaulted_GetRef();
			AddCommon(Event, TEXT("TurboMCP.ToolUsage.Window"), InProjectTag);
			Event.AddInteger(TEXT("Window"), InWindowIndex);
			Event.AddNumber(TEXT("WindowSeconds"), RoundDuration(InWindowSeconds));
			Event.AddString(TEXT("Origin"), OriginToken(Row.Origin));
			Event.AddString(TEXT("Toolset"), Toolset);
			Event.AddString(TEXT("Tool"), Tool);
			Event.AddString(TEXT("AccessMode"), AccessModeOf(Row.Origin, Row.Tool));
			Event.AddBoolean(TEXT("Resolved"), Row.bResolved);
			Event.AddInteger(TEXT("Calls"), Row.Calls);
			Event.AddInteger(TEXT("Succeeded"), Row.Succeeded);
			Event.AddInteger(TEXT("Failed"), Row.Failed);
			Event.AddInteger(TEXT("Blocked"), Row.Blocked);
			Event.AddNumber(TEXT("DurationMsP50"), RoundDuration(Percentile(Sorted, 0.50)));
			Event.AddNumber(TEXT("DurationMsP95"), RoundDuration(Percentile(Sorted, 0.95)));
			Event.AddNumber(TEXT("DurationMsMax"), RoundDuration(Row.MaxMs));
		}

		for (int32 Code = 1; Code < static_cast<int32>(ETurboMCPRefusal::Count); ++Code)
		{
			if (InWindow.ErrorCounts[Code] == 0)
			{
				continue;
			}
			FTurboMCPTelemetryEvent& Event = OutEvents.AddDefaulted_GetRef();
			AddCommon(Event, TEXT("TurboMCP.Error.Category"), InProjectTag);
			Event.AddInteger(TEXT("Window"), InWindowIndex);
			Event.AddString(TEXT("Code"), TurboMCPRefusal::ToToken(static_cast<ETurboMCPRefusal>(Code)));
			Event.AddInteger(TEXT("Count"), InWindow.ErrorCounts[Code]);
		}

		for (const TPair<FString, FTurboMCPTelemetryFrictionRow>& Pair : InWindow.Friction)
		{
			const FTurboMCPTelemetryFrictionRow& Row = Pair.Value;
			if (Row.Refusals == 0 && Row.FallbackToEngine == 0 && Row.Retries == 0 && Row.OversizeResponses == 0)
			{
				continue;
			}
			InNaming.Publish(ETurboMCPTelemetryOrigin::TurboMCP, Row.Toolset, Row.Tool, Toolset, Tool);

			FTurboMCPTelemetryEvent& Event = OutEvents.AddDefaulted_GetRef();
			AddCommon(Event, TEXT("TurboMCP.Friction.Window"), InProjectTag);
			Event.AddInteger(TEXT("Window"), InWindowIndex);
			Event.AddString(TEXT("Toolset"), Toolset);
			Event.AddString(TEXT("Tool"), Tool);
			Event.AddString(TEXT("RefusalCode"), TurboMCPRefusal::ToToken(Row.Code));
			Event.AddInteger(TEXT("Refusals"), Row.Refusals);
			Event.AddInteger(TEXT("FallbackToEngine"), Row.FallbackToEngine);
			Event.AddInteger(TEXT("Retries"), Row.Retries);
			Event.AddInteger(TEXT("OversizeResponses"), Row.OversizeResponses);
		}
	}

	void BuildCallEvent(const FTurboMCPTelemetryCall& InCall, const FTurboMCPTelemetryNaming& InNaming,
		const FString& InProjectTag, int32 InOversizeChars, FTurboMCPTelemetryEvent& OutEvent)
	{
		FString Toolset;
		FString Tool;
		InNaming.Publish(InCall.Origin, InCall.Toolset, InCall.Tool, Toolset, Tool);

		AddCommon(OutEvent, TEXT("TurboMCP.Call"), InProjectTag);
		OutEvent.AddString(TEXT("Origin"), OriginToken(InCall.Origin));
		OutEvent.AddString(TEXT("Toolset"), Toolset);
		OutEvent.AddString(TEXT("Tool"), Tool);
		OutEvent.AddString(TEXT("AccessMode"), AccessModeOf(InCall.Origin, InCall.Tool));
		OutEvent.AddBoolean(TEXT("Resolved"), InCall.bResolved);
		OutEvent.AddString(TEXT("Outcome"), OutcomeToken(TurboMCPRefusal::OutcomeOf(InCall.Refusal)));
		OutEvent.AddString(TEXT("RefusalCode"), TurboMCPRefusal::ToToken(InCall.Refusal));
		OutEvent.AddNumber(TEXT("DurationMs"), RoundDuration(InCall.DurationMs));
		OutEvent.AddBoolean(TEXT("Oversize"), InCall.ResultChars >= InOversizeChars);
	}
}
