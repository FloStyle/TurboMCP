// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// Offline cases for the usage telemetry (docs/design/v2-telemetry-and-friction.md section 12). They
// use a fake sink: no engine telemetry session, no provider and no network. They never touch the
// editor emitter or the call log observer.

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Misc/AutomationTest.h"
#include "ModelContextProtocolAnalytics.h"
#include "ToolsetRegistry/Toolset.h"
#include "ToolsetRegistry/ToolsetRegistry.h"

#include "TurboMCPAnalyticsProvider.h"
#include "TurboMCPCallTimeline.h"
#include "TurboMCPTelemetry.h"
#include "TurboMCPTelemetryCore.h"

namespace
{
	class FFakeTelemetrySink final : public ITurboMCPTelemetrySink
	{
	public:
		bool bReady = false;
		TArray<FTurboMCPTelemetryEvent> Events;

		virtual bool IsReady() const override { return bReady; }
		virtual void Record(const FTurboMCPTelemetryEvent& InEvent) override { Events.Add(InEvent); }
	};

	FTurboMCPTelemetryCall MakeCall(const TCHAR* Toolset, const TCHAR* Tool, double TimeSeconds,
		ETurboMCPRefusal Refusal = ETurboMCPRefusal::None, double DurationMs = 1.0,
		ETurboMCPTelemetryOrigin Origin = ETurboMCPTelemetryOrigin::TurboMCP)
	{
		FTurboMCPTelemetryCall Call;
		Call.Toolset = Toolset;
		Call.Tool = Tool;
		Call.Origin = Origin;
		Call.Refusal = Refusal;
		Call.DurationMs = DurationMs;
		Call.TimeSeconds = TimeSeconds;
		return Call;
	}

	FTurboMCPTelemetryCall MakeEngineCall(const TCHAR* Toolset, const TCHAR* Tool, double TimeSeconds)
	{
		FTurboMCPTelemetryCall Call = MakeCall(Toolset, Tool, TimeSeconds, ETurboMCPRefusal::None, 1.0, ETurboMCPTelemetryOrigin::Engine);
		// The same rule as the call log conversion in TurboMCPTelemetry.cpp: a hash name is not resolved.
		const TCHAR* HashPrefix = TEXT("(engine tool ending ");
		Call.bResolved = !FString(Toolset).StartsWith(HashPrefix, ESearchCase::CaseSensitive)
			&& !FString(Tool).StartsWith(HashPrefix, ESearchCase::CaseSensitive);
		return Call;
	}

	FTurboMCPTelemetryNaming MakeNaming()
	{
		FTurboMCPTelemetryNaming Naming;
		Naming.KnownTurboMCPToolsets = { TEXT("TurboMCPReadToolset"), TEXT("TurboMCPEditToolset") };
		Naming.KnownTurboMCPTools = { TEXT("ReadTurboMCPAssetSearch"), TEXT("EditTurboMCPWidgetAddSlot") };
		Naming.IsEngineModule = [](const FString& Module) { return Module == TEXT("UMGToolSet"); };
		return Naming;
	}

	int64 IntegerOf(const FTurboMCPTelemetryEvent& Event, const TCHAR* Name)
	{
		const FTurboMCPTelemetryAttribute* Attribute = Event.Find(Name);
		return Attribute != nullptr ? Attribute->Integer : -1;
	}

	double NumberOf(const FTurboMCPTelemetryEvent& Event, const TCHAR* Name)
	{
		const FTurboMCPTelemetryAttribute* Attribute = Event.Find(Name);
		return Attribute != nullptr ? Attribute->Number : -1.0;
	}

	FString TextOf(const FTurboMCPTelemetryEvent& Event, const TCHAR* Name)
	{
		const FTurboMCPTelemetryAttribute* Attribute = Event.Find(Name);
		return Attribute != nullptr ? Attribute->Text : FString();
	}

	const FTurboMCPTelemetryEvent* FindEvent(const TArray<FTurboMCPTelemetryEvent>& Events, const TCHAR* Name,
		const TCHAR* Field = nullptr, const TCHAR* Value = nullptr)
	{
		return Events.FindByPredicate([Name, Field, Value](const FTurboMCPTelemetryEvent& Event)
		{
			return Event.Name == Name && (Field == nullptr || TextOf(Event, Field) == Value);
		});
	}

	const FTurboMCPTelemetryFrictionRow* FindFriction(const FTurboMCPTelemetryWindow& Window, const TCHAR* Tool, ETurboMCPRefusal Code)
	{
		for (const TPair<FString, FTurboMCPTelemetryFrictionRow>& Pair : Window.Friction)
		{
			if (Pair.Value.Tool == Tool && Pair.Value.Code == Code)
			{
				return &Pair.Value;
			}
		}
		return nullptr;
	}

	FTurboMCPCallLog::FEntry MakeEntry(const TCHAR* Phase, const TCHAR* Source, const TCHAR* Toolset, const TCHAR* Tool)
	{
		FTurboMCPCallLog::FEntry Entry;
		Entry.Phase = Phase;
		Entry.Source = Source;
		Entry.Toolset = Toolset;
		Entry.Tool = Tool;
		Entry.DurationMs = 2.0;
		return Entry;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTurboMCPCallNamesTest,
	"TurboMCP.Diagnostics.CallNames",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPCallNamesTest::RunTest(const FString& Parameters)
{
	// The engine event of each tool that the server can run gives a name, not a hash.
	const UE::ToolsetRegistry::FToolsetRegistry* Toolsets = UE::ToolsetRegistry::FToolsetRegistry::Get();
	if (!TestNotNull(TEXT("the toolset registry exists"), Toolsets))
	{
		return false;
	}
	auto CheckName = [this](const FString& Name)
	{
		FString Resolved;
		const bool bFound = FTurboMCPAnalyticsProvider::ResolveName(
			UE::ModelContextProtocol::Analytics::HashToolIdentifier(Name), Resolved);
		if (!bFound || Resolved != Name)
		{
			AddError(FString::Printf(TEXT("the call log cannot name '%s'"), *Name));
		}
	};
	int32 TurboMCPTools = 0;
	int32 EngineTools = 0;
	Toolsets->ForEachToolset([&](const FString& Name, const UE::ToolsetRegistry::FToolset& Toolset)
	{
		CheckName(Name);
		for (const FString& Tool : Toolset.ListToolNames())
		{
			CheckName(Tool);
			CheckName(UE::ModelContextProtocol::Analytics::ParseToolsetName(Tool));
			++(Name.StartsWith(TEXT("TurboMCP.")) ? TurboMCPTools : EngineTools);
		}
	});
	CheckName(FString());
	CheckName(TEXT("call_tool"));
	TestTrue(TEXT("the registry lists the TurboMCP tools"), TurboMCPTools > 100);
	TestTrue(TEXT("the registry lists engine tools"), EngineTools > 0);
	FString Unknown;
	TestFalse(TEXT("an unknown hash stays unresolved"), FTurboMCPAnalyticsProvider::ResolveName(TEXT("no such hash"), Unknown));

	// The dispatcher record and the record of the tool that ran are one call.
	auto EngineRecord = [](const TCHAR* Toolset, const TCHAR* Tool, const TCHAR* Session, double DurationMs)
	{
		FTurboMCPCallLog::FEntry Entry = MakeEntry(TEXT("end"), TEXT("engine"), Toolset, Tool);
		Entry.SessionId = Session;
		Entry.DurationMs = DurationMs;
		return Entry;
	};
	const FTurboMCPCallLog::FEntry Dispatch = EngineRecord(TEXT("(top-level)"), TEXT("call_tool"), TEXT("a"), 5.0);
	TArray<FTurboMCPCallLog::FEntry> Records = {
		MakeEntry(TEXT("start"), TEXT("plugin"), TEXT("TurboMCPReadToolset"), TEXT("ReadTurboMCPNodeResolve")),
		MakeEntry(TEXT("end"), TEXT("plugin"), TEXT("TurboMCPReadToolset"), TEXT("ReadTurboMCPNodeResolve")),
		Dispatch,
		EngineRecord(TEXT("TurboMCP.TurboMCPReadToolset"), TEXT("TurboMCP.TurboMCPReadToolset.ReadTurboMCPNodeResolve"), TEXT("a"), 5.0),
		Dispatch,
		EngineRecord(TEXT("UMGToolSet.UMGToolSet"), TEXT("UMGToolSet.UMGToolSet.AddWidget"), TEXT("a"), 5.0) };
	const TArray<FTurboMCPCallLog::FEntry> Calls = FTurboMCPCallTimeline::RepresentativeRecords(Records);
	if (TestEqual(TEXT("two dispatched tools are two calls"), Calls.Num(), 2))
	{
		TestEqual(TEXT("the plugin row gets the session"), Calls[0].SessionId, FString(TEXT("a")));
		TestEqual(TEXT("the engine row names the tool"), Calls[1].Tool, FString(TEXT("UMGToolSet.UMGToolSet.AddWidget")));
	}
	Records = { Dispatch, EngineRecord(TEXT("UMGToolSet.UMGToolSet"), TEXT("AddWidget"), TEXT("b"), 5.0), Dispatch };
	TestEqual(TEXT("a dispatch that ran no tool stays a call"), FTurboMCPCallTimeline::RepresentativeRecords(Records).Num(), 3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTurboMCPTelemetryAggregationTest,
	"TurboMCP.Telemetry.Aggregation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPTelemetryAggregationTest::RunTest(const FString& Parameters)
{
	// Nearest-rank percentiles.
	TArray<float> Hundred;
	for (int32 Value = 1; Value <= 100; ++Value)
	{
		Hundred.Add(static_cast<float>(Value));
	}
	TestEqual(TEXT("P50 of 1..100"), TurboMCPTelemetry::Percentile(Hundred, 0.50), 50.0);
	TestEqual(TEXT("P95 of 1..100"), TurboMCPTelemetry::Percentile(Hundred, 0.95), 95.0);
	TestEqual(TEXT("P100 of 1..100"), TurboMCPTelemetry::Percentile(Hundred, 1.0), 100.0);
	TestEqual(TEXT("percentile of no sample"), TurboMCPTelemetry::Percentile(TArray<float>(), 0.5), 0.0);
	TestEqual(TEXT("durations round to 0.01 ms"), TurboMCPTelemetry::RoundDuration(1.23456), 1.23);

	FTurboMCPTelemetryAggregator Aggregator;
	const double Durations[] = { 4.0, 1.0, 3.0, 2.0 };
	double Time = 10.0;
	for (const double Duration : Durations)
	{
		Aggregator.Add(MakeCall(TEXT("TurboMCPReadToolset"), TEXT("ReadTurboMCPAssetSearch"), Time += 1.0, ETurboMCPRefusal::None, Duration));
	}
	Aggregator.Add(MakeCall(TEXT("TurboMCPReadToolset"), TEXT("ReadTurboMCPAssetSearch"), Time += 1.0, ETurboMCPRefusal::NotFound, 9.0));
	Aggregator.Add(MakeCall(TEXT("TurboMCPReadToolset"), TEXT("ReadTurboMCPAssetSearch"), Time += 1.0, ETurboMCPRefusal::Policy, 0.5));
	Aggregator.Add(MakeEngineCall(TEXT("(engine tool ending 0123456789ab)"), TEXT("(engine tool ending ba9876543210)"), Time += 1.0));

	FTurboMCPTelemetryWindow Window;
	Aggregator.TakeWindow(Window);
	TestTrue(TEXT("the aggregator starts a new window"), Aggregator.PeekWindow().IsEmpty());
	TestEqual(TEXT("two tool rows"), Window.Tools.Num(), 2);
	TestEqual(TEXT("one not_found error"), Window.ErrorCounts[static_cast<int32>(ETurboMCPRefusal::NotFound)], 1);
	TestEqual(TEXT("one policy error"), Window.ErrorCounts[static_cast<int32>(ETurboMCPRefusal::Policy)], 1);

	TArray<FTurboMCPTelemetryEvent> Events;
	TurboMCPTelemetry::BuildWindowEvents(Window, 3, 300.0, MakeNaming(), TEXT("TeamA"), Events);
	const FTurboMCPTelemetryEvent* Usage = FindEvent(Events, TEXT("TurboMCP.ToolUsage.Window"), TEXT("Tool"), TEXT("ReadTurboMCPAssetSearch"));
	if (TestNotNull(TEXT("usage event of the read tool"), Usage))
	{
		TestEqual(TEXT("calls"), IntegerOf(*Usage, TEXT("Calls")), 6ll);
		TestEqual(TEXT("succeeded"), IntegerOf(*Usage, TEXT("Succeeded")), 4ll);
		TestEqual(TEXT("failed"), IntegerOf(*Usage, TEXT("Failed")), 1ll);
		TestEqual(TEXT("blocked"), IntegerOf(*Usage, TEXT("Blocked")), 1ll);
		TestEqual(TEXT("window index"), IntegerOf(*Usage, TEXT("Window")), 3ll);
		TestEqual(TEXT("P50 over 0.5, 1, 2, 3, 4, 9"), NumberOf(*Usage, TEXT("DurationMsP50")), 2.0);
		TestEqual(TEXT("P95 over 0.5, 1, 2, 3, 4, 9"), NumberOf(*Usage, TEXT("DurationMsP95")), 9.0);
		TestEqual(TEXT("max"), NumberOf(*Usage, TEXT("DurationMsMax")), 9.0);
		TestEqual(TEXT("access mode"), TextOf(*Usage, TEXT("AccessMode")), FString(TEXT("Read")));
		TestEqual(TEXT("origin"), TextOf(*Usage, TEXT("Origin")), FString(TEXT("TurboMCP")));
		TestEqual(TEXT("project tag"), TextOf(*Usage, TEXT("ProjectTag")), FString(TEXT("TeamA")));
	}
	const FTurboMCPTelemetryEvent* Engine = FindEvent(Events, TEXT("TurboMCP.ToolUsage.Window"), TEXT("Origin"), TEXT("Engine"));
	if (TestNotNull(TEXT("usage event of the unresolved engine tool"), Engine))
	{
		TestEqual(TEXT("the unresolved tool stays a hash"), TextOf(*Engine, TEXT("Tool")), FString(TEXT("hash:ba9876543210")));
		TestEqual(TEXT("the unresolved toolset stays a hash"), TextOf(*Engine, TEXT("Toolset")), FString(TEXT("hash:0123456789ab")));
		const FTurboMCPTelemetryAttribute* Resolved = Engine->Find(TEXT("Resolved"));
		TestTrue(TEXT("resolved is false"), Resolved != nullptr && !Resolved->bBoolean);
	}
	const FTurboMCPTelemetryEvent* NotFound = FindEvent(Events, TEXT("TurboMCP.Error.Category"), TEXT("Code"), TEXT("not_found"));
	TestTrue(TEXT("an error category event counts not_found"), NotFound != nullptr && IntegerOf(*NotFound, TEXT("Count")) == 1);
	TestNull(TEXT("no error category for a code without calls"), FindEvent(Events, TEXT("TurboMCP.Error.Category"), TEXT("Code"), TEXT("budget")));

	// The tool row limit merges further tools into one overflow row.
	FTurboMCPTelemetryLimits Limits;
	Limits.MaxToolsPerWindow = 2;
	FTurboMCPTelemetryAggregator Small(Limits);
	Small.Add(MakeCall(TEXT("TurboMCPReadToolset"), TEXT("ReadTurboMCPA"), 1.0));
	Small.Add(MakeCall(TEXT("TurboMCPReadToolset"), TEXT("ReadTurboMCPB"), 2.0));
	Small.Add(MakeCall(TEXT("TurboMCPReadToolset"), TEXT("ReadTurboMCPC"), 3.0));
	Small.Add(MakeCall(TEXT("TurboMCPReadToolset"), TEXT("ReadTurboMCPD"), 4.0));
	TestEqual(TEXT("two rows plus one overflow row"), Small.PeekWindow().Tools.Num(), 3);
	const FTurboMCPTelemetryToolRow* Overflow = Small.PeekWindow().Tools.Find(TEXT("t|(overflow)"));
	TestTrue(TEXT("the overflow row holds the two extra calls"), Overflow != nullptr && Overflow->Calls == 2);

	// A sample beyond the cap keeps the maximum exact.
	Limits.MaxSamplesPerTool = 4;
	FTurboMCPTelemetryAggregator Capped(Limits);
	for (int32 Index = 0; Index < 50; ++Index)
	{
		Capped.Add(MakeCall(TEXT("TurboMCPReadToolset"), TEXT("ReadTurboMCPA"), Index, ETurboMCPRefusal::None, Index == 31 ? 500.0 : 1.0));
	}
	const FTurboMCPTelemetryToolRow* CappedRow = Capped.PeekWindow().Tools.Find(TEXT("t|TurboMCPReadToolset|ReadTurboMCPA"));
	TestTrue(TEXT("samples stay within the cap"), CappedRow != nullptr && CappedRow->DurationsMs.Num() == 4);
	TestTrue(TEXT("the maximum stays exact"), CappedRow != nullptr && CappedRow->MaxMs == 500.0 && CappedRow->Calls == 50);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTurboMCPTelemetryFrictionTest,
	"TurboMCP.Telemetry.Friction",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPTelemetryFrictionTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("a widget tool is in the widget family"), FString(TurboMCPTelemetry::FamilyOf(TEXT("WidgetAddSlot"))), FString(TEXT("widget")));
	TestEqual(TEXT("UMG is a widget word"), FString(TurboMCPTelemetry::FamilyOf(TEXT("UMGToolSet.AddWidget"))), FString(TEXT("widget")));
	TestEqual(TEXT("a material graph is material first"), FString(TurboMCPTelemetry::FamilyOf(TEXT("MaterialGraphTidy"))), FString(TEXT("material")));
	TestEqual(TEXT("source control is a two-word keyword"), FString(TurboMCPTelemetry::FamilyOf(TEXT("SourceControlToolset.GetState"))), FString(TEXT("asset-and-data")));
	TestEqual(TEXT("a word part does not match"), FString(TurboMCPTelemetry::FamilyOf(TEXT("StateTreeToolset.Catalog"))), FString(TEXT("other")));
	TestEqual(TEXT("an acronym ends before a capital word"), FString(TurboMCPTelemetry::FamilyOf(TEXT("PIEClientTarget"))), FString(TEXT("play")));

	const TCHAR* Widget = TEXT("EditTurboMCPWidgetAddSlot");
	const TCHAR* Edit = TEXT("TurboMCPEditToolset");

	// A refusal, then an engine call of the same family within the bounds: one fallback.
	{
		FTurboMCPTelemetryAggregator Aggregator;
		Aggregator.Add(MakeCall(Edit, Widget, 100.0, ETurboMCPRefusal::UnsupportedKind));
		Aggregator.Add(MakeCall(TEXT("TurboMCPReadToolset"), TEXT("ReadTurboMCPAssetSearch"), 101.0));
		Aggregator.Add(MakeEngineCall(TEXT("UMGToolSet.UMGToolSet"), TEXT("AddWidget"), 102.0));
		Aggregator.Add(MakeEngineCall(TEXT("UMGToolSet.UMGToolSet"), TEXT("AddWidget"), 103.0));
		const FTurboMCPTelemetryFrictionRow* Row = FindFriction(Aggregator.PeekWindow(), Widget, ETurboMCPRefusal::UnsupportedKind);
		TestTrue(TEXT("the refusal is counted"), Row != nullptr && Row->Refusals == 1);
		TestTrue(TEXT("one refusal triggers one fallback"), Row != nullptr && Row->FallbackToEngine == 1);
	}
	// The call bound: more than 5 calls between the refusal and the engine call.
	{
		FTurboMCPTelemetryAggregator Aggregator;
		Aggregator.Add(MakeCall(Edit, Widget, 100.0, ETurboMCPRefusal::UnsupportedKind));
		for (int32 Index = 0; Index < 5; ++Index)
		{
			Aggregator.Add(MakeCall(TEXT("TurboMCPReadToolset"), TEXT("ReadTurboMCPAssetSearch"), 101.0 + Index));
		}
		Aggregator.Add(MakeEngineCall(TEXT("UMGToolSet.UMGToolSet"), TEXT("AddWidget"), 110.0));
		const FTurboMCPTelemetryFrictionRow* Row = FindFriction(Aggregator.PeekWindow(), Widget, ETurboMCPRefusal::UnsupportedKind);
		TestTrue(TEXT("no fallback after 6 calls"), Row != nullptr && Row->FallbackToEngine == 0);
	}
	// The time bound, the family rule and the window change.
	{
		FTurboMCPTelemetryAggregator Aggregator;
		Aggregator.Add(MakeCall(Edit, Widget, 100.0, ETurboMCPRefusal::UnsupportedKind));
		Aggregator.Add(MakeEngineCall(TEXT("UMGToolSet.UMGToolSet"), TEXT("AddWidget"), 221.0));
		const FTurboMCPTelemetryFrictionRow* Row = FindFriction(Aggregator.PeekWindow(), Widget, ETurboMCPRefusal::UnsupportedKind);
		TestTrue(TEXT("no fallback after 121 s"), Row != nullptr && Row->FallbackToEngine == 0);

		Aggregator.Add(MakeCall(Edit, Widget, 300.0, ETurboMCPRefusal::UnsupportedKind));
		Aggregator.Add(MakeEngineCall(TEXT("EditorToolset.SourceControlToolset"), TEXT("GetAssetSourceControlState"), 301.0));
		Row = FindFriction(Aggregator.PeekWindow(), Widget, ETurboMCPRefusal::UnsupportedKind);
		TestTrue(TEXT("no fallback to another family"), Row != nullptr && Row->FallbackToEngine == 0);

		FTurboMCPTelemetryWindow Discarded;
		Aggregator.TakeWindow(Discarded);
		Aggregator.Add(MakeEngineCall(TEXT("UMGToolSet.UMGToolSet"), TEXT("AddWidget"), 302.0));
		Row = FindFriction(Aggregator.PeekWindow(), Widget, ETurboMCPRefusal::UnsupportedKind);
		TestTrue(TEXT("a fallback in the next window still counts"), Row != nullptr && Row->FallbackToEngine == 1 && Row->Refusals == 0);
	}
	// Retries and oversize responses.
	{
		FTurboMCPTelemetryAggregator Aggregator;
		FTurboMCPTelemetryCall First = MakeCall(Edit, Widget, 100.0, ETurboMCPRefusal::NotFound);
		First.ArgumentsHash = 42;
		FTurboMCPTelemetryCall Second = MakeCall(Edit, Widget, 101.0);
		Second.ArgumentsHash = 42;
		FTurboMCPTelemetryCall Different = MakeCall(Edit, Widget, 102.0);
		Different.ArgumentsHash = 43;
		FTurboMCPTelemetryCall Unhashed = MakeCall(Edit, Widget, 103.0);
		Aggregator.Add(First);
		Aggregator.Add(Second);
		Aggregator.Add(Different);
		Aggregator.Add(Unhashed);
		Aggregator.Add(Unhashed);
		const FTurboMCPTelemetryFrictionRow* Retry = FindFriction(Aggregator.PeekWindow(), Widget, ETurboMCPRefusal::NotFound);
		TestTrue(TEXT("a retry goes to the code of the earlier call"), Retry != nullptr && Retry->Retries == 1);
		const FTurboMCPTelemetryFrictionRow* Plain = FindFriction(Aggregator.PeekWindow(), Widget, ETurboMCPRefusal::None);
		TestTrue(TEXT("a different or missing hash is not a retry"), Plain == nullptr || Plain->Retries == 0);

		FTurboMCPTelemetryCall Large = MakeCall(TEXT("TurboMCPReadToolset"), TEXT("ReadTurboMCPAssetSearch"), 104.0);
		Large.ResultChars = 20000;
		FTurboMCPTelemetryCall Below = Large;
		Below.ResultChars = 19999;
		Aggregator.Add(Large);
		Aggregator.Add(Below);
		const FTurboMCPTelemetryFrictionRow* Oversize = FindFriction(Aggregator.PeekWindow(), TEXT("ReadTurboMCPAssetSearch"), ETurboMCPRefusal::None);
		TestTrue(TEXT("one oversize response at the threshold"), Oversize != nullptr && Oversize->OversizeResponses == 1);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTurboMCPTelemetryAllowlistTest,
	"TurboMCP.Telemetry.Allowlist",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPTelemetryAllowlistTest::RunTest(const FString& Parameters)
{
	FTurboMCPTelemetrySessionInfo Info;
	Info.PluginVersion = TEXT("2.0.0");
	Info.EngineVersion = TEXT("5.9.0");
	Info.Context = TEXT("Editor");
	Info.ToolsetCount = 4;
	Info.ProjectTag = TEXT("team-a");

	TArray<FTurboMCPTelemetryEvent> Events;
	TurboMCPTelemetry::BuildSessionStart(Info, Events.AddDefaulted_GetRef());
	TurboMCPTelemetry::BuildSessionEnd(Info, 12.5, 2, 1, 0, Events.AddDefaulted_GetRef());

	FTurboMCPTelemetryAggregator Aggregator;
	FTurboMCPTelemetryCall Refused = MakeCall(TEXT("TurboMCPEditToolset"), TEXT("EditTurboMCPWidgetAddSlot"), 1.0, ETurboMCPRefusal::Budget);
	Refused.ResultChars = 50000;
	Aggregator.Add(Refused);
	Aggregator.Add(MakeEngineCall(TEXT("UMGToolSet.UMGToolSet"), TEXT("UMGToolSet.UMGToolSet.AddWidget"), 2.0));
	Aggregator.Add(MakeEngineCall(TEXT("(top-level)"), TEXT("describe_tools"), 3.0));
	Aggregator.Add(MakeEngineCall(TEXT("SecretGame.SecretToolset"), TEXT("SecretGame.SecretToolset.DoSecret"), 4.0));
	Aggregator.Add(MakeCall(TEXT("TurboMCPReadToolset"), TEXT("Read /Game/Secret path"), 5.0, ETurboMCPRefusal::UnknownTool));
	FTurboMCPTelemetryWindow Window;
	Aggregator.TakeWindow(Window);
	const FTurboMCPTelemetryNaming Naming = MakeNaming();
	TurboMCPTelemetry::BuildWindowEvents(Window, 1, 300.0, Naming, Info.ProjectTag, Events);
	TurboMCPTelemetry::BuildCallEvent(Refused, Naming, Info.ProjectTag, 20000, Events.AddDefaulted_GetRef());

	TSet<FString> Names;
	for (const FTurboMCPTelemetryEvent& Event : Events)
	{
		FString Error;
		TestTrue(FString::Printf(TEXT("%s passes the allowlist (%s)"), *Event.Name, *Error), TurboMCPTelemetry::Validate(Event, Error));
		Names.Add(Event.Name);
	}
	TestEqual(TEXT("every event kind was built"), Names.Num(), 6);

	TestNotNull(TEXT("an engine plugin tool keeps its bare name"),
		FindEvent(Events, TEXT("TurboMCP.ToolUsage.Window"), TEXT("Tool"), TEXT("AddWidget")));
	TestNotNull(TEXT("a top-level engine tool keeps its name"),
		FindEvent(Events, TEXT("TurboMCP.ToolUsage.Window"), TEXT("Tool"), TEXT("describe_tools")));
	for (const FTurboMCPTelemetryEvent& Event : Events)
	{
		for (const FTurboMCPTelemetryAttribute& Attribute : Event.Attributes)
		{
			TestFalse(TEXT("no project toolset name leaves"), Attribute.Text.Contains(TEXT("Secret")));
		}
	}
	TestEqual(TEXT("a name hash is 12 hex digits of SHA-1"), TurboMCPTelemetry::HashName(TEXT("abc")), FString(TEXT("hash:a9993e364706")));

	// Negative cases: the validator is the last gate before the sink.
	FString Error;
	FTurboMCPTelemetryEvent Extra = Events[0];
	Extra.AddString(TEXT("AssetPath"), TEXT("Game.Hero"));
	TestFalse(TEXT("a field outside the allowlist fails"), TurboMCPTelemetry::Validate(Extra, Error));
	FTurboMCPTelemetryEvent Unknown = Events[0];
	Unknown.Name = TEXT("TurboMCP.Arguments");
	TestFalse(TEXT("an unknown event fails"), TurboMCPTelemetry::Validate(Unknown, Error));
	FTurboMCPTelemetryEvent FreeText;
	FreeText.Name = TEXT("TurboMCP.Error.Category");
	FreeText.AddInteger(TEXT("Schema"), 1);
	FreeText.AddString(TEXT("Code"), TEXT("could not find /Game/Hero"));
	TestFalse(TEXT("free text fails"), TurboMCPTelemetry::Validate(FreeText, Error));
	FTurboMCPTelemetryEvent Duplicate = Events[0];
	Duplicate.AddInteger(TEXT("Schema"), 1);
	TestFalse(TEXT("a duplicate field fails"), TurboMCPTelemetry::Validate(Duplicate, Error));
	FTurboMCPTelemetryEvent NoSchema;
	NoSchema.Name = TEXT("TurboMCP.Error.Category");
	TestFalse(TEXT("an event without Schema fails"), TurboMCPTelemetry::Validate(NoSchema, Error));

	TestTrue(TEXT("a valid project tag"), TurboMCPTelemetry::IsValidProjectTag(TEXT("Team_A-2.0")));
	TestFalse(TEXT("a tag with a space"), TurboMCPTelemetry::IsValidProjectTag(TEXT("Team A")));
	TestFalse(TEXT("a tag over 32 characters"), TurboMCPTelemetry::IsValidProjectTag(FString::ChrN(33, TEXT('a'))));
	TestFalse(TEXT("an empty tag"), TurboMCPTelemetry::IsValidProjectTag(FString()));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTurboMCPTelemetryGatesTest,
	"TurboMCP.Telemetry.Gates",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPTelemetryGatesTest::RunTest(const FString& Parameters)
{
	using FEmitter = FTurboMCPTelemetryEmitter;
	TestTrue(TEXT("setting off"), FEmitter::EvaluateGate(false, FString()) == ETurboMCPTelemetryGate::OffBySetting);
	TestTrue(TEXT("setting on"), FEmitter::EvaluateGate(true, FString()) == ETurboMCPTelemetryGate::On);
	TestTrue(TEXT("kill switch 0"), FEmitter::EvaluateGate(true, TEXT("0")) == ETurboMCPTelemetryGate::OffByKillSwitch);
	TestTrue(TEXT("kill switch OFF with spaces"), FEmitter::EvaluateGate(true, TEXT(" OFF ")) == ETurboMCPTelemetryGate::OffByKillSwitch);
	TestTrue(TEXT("kill switch false"), FEmitter::EvaluateGate(true, TEXT("false")) == ETurboMCPTelemetryGate::OffByKillSwitch);
	TestTrue(TEXT("the variable cannot enable"), FEmitter::EvaluateGate(false, TEXT("1")) == ETurboMCPTelemetryGate::OffBySetting);
	TestTrue(TEXT("another value keeps the setting"), FEmitter::EvaluateGate(true, TEXT("1")) == ETurboMCPTelemetryGate::On);

	// Section 3.1: which records count.
	FTurboMCPTelemetryCall Call;
	TestFalse(TEXT("a start record is skipped"),
		FEmitter::ToCall(MakeEntry(TEXT("start"), TEXT("plugin"), TEXT("TurboMCPReadToolset"), TEXT("ReadTurboMCPAssetSearch")), 1.0, Call));
	TestFalse(TEXT("a rotation marker is skipped"),
		FEmitter::ToCall(MakeEntry(TEXT("rotate"), TEXT("plumbing"), TEXT(""), TEXT("")), 1.0, Call));
	TestFalse(TEXT("the engine record of a TurboMCP tool is skipped"),
		FEmitter::ToCall(MakeEntry(TEXT("end"), TEXT("engine"), TEXT("TurboMCP.TurboMCPReadToolset"), TEXT("ReadTurboMCPAssetSearch")), 1.0, Call));
	TestFalse(TEXT("the dispatcher record is skipped"),
		FEmitter::ToCall(MakeEntry(TEXT("end"), TEXT("engine"), TEXT("(top-level)"), TEXT("call_tool")), 1.0, Call));
	FTurboMCPCallLog::FEntry EngineError = MakeEntry(TEXT("end"), TEXT("engine"), TEXT("UMGToolSet.UMGToolSet"), TEXT("AddWidget"));
	EngineError.bError = true;
	TestTrue(TEXT("an engine end record counts"), FEmitter::ToCall(EngineError, 1.0, Call));
	TestTrue(TEXT("an engine error is engine_error"), Call.Refusal == ETurboMCPRefusal::EngineError && Call.Origin == ETurboMCPTelemetryOrigin::Engine);
	FTurboMCPCallLog::FEntry Plugin = MakeEntry(TEXT("end"), TEXT("plugin"), TEXT("TurboMCPEditToolset"), TEXT("EditTurboMCPWidgetAddSlot"));
	Plugin.Refusal = ETurboMCPRefusal::PlaySession;
	Plugin.ArgumentsHash = 7;
	TestTrue(TEXT("a plugin end record counts"), FEmitter::ToCall(Plugin, 1.0, Call));
	TestTrue(TEXT("the record code and hash are kept"), Call.Refusal == ETurboMCPRefusal::PlaySession && Call.ArgumentsHash == 7);

	// The engine session is absent: nothing is recorded, the window is dropped, the start is held.
	const TSharedRef<FFakeTelemetrySink> Sink = MakeShared<FFakeTelemetrySink>();
	FEmitter::FOptions Options;
	Options.Session.PluginVersion = TEXT("2.0.0");
	Options.Session.EngineVersion = TEXT("5.9.0");
	Options.Session.Context = TEXT("Editor");
	Options.Naming = MakeNaming();
	FEmitter Emitter(Sink, Options, 0.0);
	Emitter.Observe(Plugin, 1.0);
	Emitter.Flush(300.0);
	TestEqual(TEXT("no event without a session"), Sink->Events.Num(), 0);
	TestEqual(TEXT("the window is dropped"), Emitter.GetStats().DroppedWindows, 1);
	TestFalse(TEXT("the start event is held"), Emitter.GetStats().bStartSent);

	// The session starts: the start event comes first, then the window.
	Sink->bReady = true;
	Emitter.Observe(Plugin, 301.0);
	Emitter.Flush(600.0);
	TestTrue(TEXT("the start event comes first"), Sink->Events.Num() > 1 && Sink->Events[0].Name == TEXT("TurboMCP.Session.Start"));
	TestNotNull(TEXT("the window is sent"), FindEvent(Sink->Events, TEXT("TurboMCP.ToolUsage.Window")));
	TestEqual(TEXT("one window sent"), Emitter.GetStats().Windows, 1);

	Emitter.End(700.0);
	Emitter.End(800.0);
	int32 EndEvents = 0;
	for (const FTurboMCPTelemetryEvent& Event : Sink->Events)
	{
		EndEvents += Event.Name == TEXT("TurboMCP.Session.End") ? 1 : 0;
	}
	TestEqual(TEXT("one end event"), EndEvents, 1);
	const FTurboMCPTelemetryEvent& Last = Sink->Events.Last();
	TestTrue(TEXT("the end event counts the dropped window"), Last.Name == TEXT("TurboMCP.Session.End") && IntegerOf(Last, TEXT("DroppedWindows")) == 1);
	const int32 AfterEnd = Sink->Events.Num();
	Emitter.Observe(Plugin, 900.0);
	Emitter.Flush(900.0);
	TestEqual(TEXT("nothing after the end"), Sink->Events.Num(), AfterEnd);

	// A session that never starts sends no end event, and the debug events follow the option.
	const TSharedRef<FFakeTelemetrySink> Silent = MakeShared<FFakeTelemetrySink>();
	FEmitter Never(Silent, Options, 0.0);
	Never.Observe(Plugin, 1.0);
	Never.End(2.0);
	TestEqual(TEXT("no end event without a start"), Silent->Events.Num(), 0);

	const TSharedRef<FFakeTelemetrySink> Debug = MakeShared<FFakeTelemetrySink>();
	Debug->bReady = true;
	Options.Session.bPerCallEvents = true;
	FEmitter PerCall(Debug, Options, 0.0);
	PerCall.Observe(Plugin, 1.0);
	PerCall.Observe(MakeEntry(TEXT("start"), TEXT("plugin"), TEXT("TurboMCPEditToolset"), TEXT("EditTurboMCPWidgetAddSlot")), 1.0);
	const FTurboMCPTelemetryEvent* PerCallEvent = FindEvent(Debug->Events, TEXT("TurboMCP.Call"));
	TestTrue(TEXT("one debug event per counted call"), Debug->Events.Num() == 1 && PerCallEvent != nullptr);
	TestTrue(TEXT("the debug event reports a blocked call"), PerCallEvent != nullptr && TextOf(*PerCallEvent, TEXT("Outcome")) == TEXT("Blocked"));
	return true;
}

#endif
