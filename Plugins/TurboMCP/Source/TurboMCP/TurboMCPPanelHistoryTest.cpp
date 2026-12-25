// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Misc/AutomationTest.h"

#include "Framework/Application/SlateApplication.h"
#include "Layout/ArrangedChildren.h"
#include "Layout/Geometry.h"
#include "Rendering/SlateLayoutTransform.h"
#include "Widgets/SWidget.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Panel/STurboMCPPanel.h"
#include "Templates/UniquePtr.h"
#include "TurboMCPCallLog.h"
#include "TurboMCPCallTimeline.h"

struct FTurboMCPPanelHistoryTestAccess
{
	static bool Refresh(STurboMCPPanel& Panel)
	{
		return Panel.RefreshTimelineIfChanged();
	}

	static const TArray<TSharedPtr<FTurboMCPCallTimeline::FListEntry>>& Rows(const STurboMCPPanel& Panel)
	{
		return Panel.TimelineRows;
	}

	static FText Summary(const STurboMCPPanel& Panel)
	{
		return Panel.GetCallLogSummary();
	}

	/** The state of a panel that was open before the engine registered its toolsets. */
	static void ForgetToolLists(STurboMCPPanel& Panel)
	{
		Panel.ToolsetOptions.Reset();
		Panel.OnToolsetChanged(nullptr, ESelectInfo::Direct);
	}

	static void PressRefresh(STurboMCPPanel& Panel) { Panel.OnRefreshClicked(); }
	static const TArray<TSharedPtr<FString>>& Toolsets(const STurboMCPPanel& Panel) { return Panel.ToolsetOptions; }
	static const TArray<TSharedPtr<FString>>& Tools(const STurboMCPPanel& Panel) { return Panel.ToolOptions; }
	static void SelectToolset(STurboMCPPanel& Panel, const TSharedPtr<FString>& Item) { Panel.ToolsetComboBox->SetSelectedItem(Item); }
	static void SelectTool(STurboMCPPanel& Panel, const TSharedPtr<FString>& Item) { Panel.ToolComboBox->SetSelectedItem(Item); }
	static void TypeArguments(STurboMCPPanel& Panel, const TCHAR* Text) { Panel.OnArgumentsChanged(FText::FromString(Text)); }
	static FString Arguments(const STurboMCPPanel& Panel) { return Panel.ArgumentsText.ToString(); }

	/** The selected toolset and tool, or an empty text when a combo box and the panel disagree. */
	static FString Selection(const STurboMCPPanel& Panel)
	{
		return Panel.SelectedToolset.IsValid() && Panel.SelectedTool.IsValid()
			&& Panel.ToolsetComboBox->GetSelectedItem() == Panel.SelectedToolset
			&& Panel.ToolComboBox->GetSelectedItem() == Panel.SelectedTool
			? *Panel.SelectedToolset + TEXT("|") + *Panel.SelectedTool : FString();
	}

	static uint64 Rebuilds(const STurboMCPPanel& Panel)
	{
		return Panel.TimelineRebuildCount;
	}

	static uint64 RenderedRevision(const STurboMCPPanel& Panel)
	{
		return Panel.LastTimelineRevision;
	}

	static STurboMCPPanel::ETurboMCPView View(const STurboMCPPanel& Panel)
	{
		return Panel.ActiveView;
	}

	static void SetView(STurboMCPPanel& Panel, STurboMCPPanel::ETurboMCPView InView)
	{
		Panel.SetView(InView);
	}

	static FText InspectorHeader(const STurboMCPPanel& Panel)
	{
		return Panel.GetSelectedCallHeader();
	}

	static FText InspectorDetail(const STurboMCPPanel& Panel)
	{
		return Panel.GetSelectedCallDetail();
	}

	static void SetToolFilter(STurboMCPPanel& Panel, const FString& Tool)
	{
		Panel.TimelineToolFilter = Tool;
		Panel.RebuildTimelineRows();
	}

	static SWidget* StatusCombo(const STurboMCPPanel& Panel) { return Panel.TimelineStatusComboBox.Get(); }
	static SWidget* ToolsetCombo(const STurboMCPPanel& Panel) { return Panel.ToolsetComboBox.Get(); }
	static SWidget* ToolCombo(const STurboMCPPanel& Panel) { return Panel.ToolComboBox.Get(); }
	static SWidget* HistoryArea(const STurboMCPPanel& Panel) { return Panel.HistoryListBorder.Get(); }
	static SWidget* InspectorArea(const STurboMCPPanel& Panel) { return Panel.InspectorBorder.Get(); }
	static SWidget* ArgumentsArea(const STurboMCPPanel& Panel) { return Panel.ArgumentsBorder.Get(); }
	static SWidget* ResultArea(const STurboMCPPanel& Panel) { return Panel.ResultBorder.Get(); }
	static SWidget* RefreshControl(const STurboMCPPanel& Panel) { return Panel.RefreshButton.Get(); }
	static SWidget* MonitorControl(const STurboMCPPanel& Panel) { return Panel.MonitorButton.Get(); }
	static SWidget* ToolsControl(const STurboMCPPanel& Panel) { return Panel.ToolsButton.Get(); }
	static SWidget* FillExampleControl(const STurboMCPPanel& Panel) { return Panel.FillExampleButton.Get(); }
	static SWidget* CallControl(const STurboMCPPanel& Panel) { return Panel.CallButton.Get(); }
	static SWidget* RecordControl(const STurboMCPPanel& Panel) { return Panel.RecordCheckBox.Get(); }
};

namespace
{
	int32 CallRows(const STurboMCPPanel& Panel)
	{
		int32 Count = 0;
		for (const TSharedPtr<FTurboMCPCallTimeline::FListEntry>& Row : FTurboMCPPanelHistoryTestAccess::Rows(Panel))
		{
			if (Row.IsValid() && !Row->bHeading)
			{
				++Count;
			}
		}
		return Count;
	}

	const FTurboMCPCallTimeline::FListEntry* LastCallRow(
		FAutomationTestBase& Test, const STurboMCPPanel& Panel, const TCHAR* Context)
	{
		const TArray<TSharedPtr<FTurboMCPCallTimeline::FListEntry>>& Rows =
			FTurboMCPPanelHistoryTestAccess::Rows(Panel);
		if (Rows.Num() == 0)
		{
			Test.AddError(FString::Printf(TEXT("%s: the panel history has no rows"), Context));
			return nullptr;
		}
		const TSharedPtr<FTurboMCPCallTimeline::FListEntry>& Row = Rows.Last();
		if (!Row.IsValid())
		{
			Test.AddError(FString::Printf(TEXT("%s: the last history row is invalid"), Context));
			return nullptr;
		}
		if (Row->bHeading)
		{
			Test.AddError(FString::Printf(TEXT("%s: the last history row is a heading, not a call"), Context));
			return nullptr;
		}
		return Row.Get();
	}

	void AddCall(FTurboMCPCallLog& Log, const TCHAR* Tool, const TCHAR* Phase,
		const TCHAR* Source, int32 ResultChars, int32 TokenEstimate)
	{
		FTurboMCPCallLog::FEntry Entry;
		Entry.Timestamp = TEXT("2026-10-18T00:00:00.000Z");
		Entry.Phase = Phase;
		Entry.Source = Source;
		Entry.Toolset = TEXT("SyntheticToolset");
		Entry.Tool = Tool;
		Entry.ResultChars = ResultChars;
		Entry.TokenEstimate = TokenEstimate;
		Log.Write(Entry);
	}

	void AddDetailedCall(FTurboMCPCallLog& Log, const TCHAR* Tool)
	{
		FTurboMCPCallLog::FEntry Entry;
		Entry.Timestamp = TEXT("2026-10-18T00:00:05.000Z");
		Entry.Phase = TEXT("end");
		Entry.Source = TEXT("plugin");
		Entry.Toolset = TEXT("SyntheticToolset");
		Entry.Tool = Tool;
		Entry.Arguments = TEXT("{\"asset\":\"BP_NodeTest\"}");
		Entry.Result = TEXT("known result");
		Entry.ResultChars = 12;
		Entry.TokenEstimate = 3;
		Entry.DurationMs = 5.0;
		Log.Write(Entry);
	}

	void CollectArrangedControls(SWidget& Widget, const FGeometry& Geometry,
		TArray<FArrangedWidget>& Rects)
	{
		FArrangedChildren Arranged(EVisibility::Visible);
		Widget.ArrangeChildren(Geometry, Arranged, false);
		for (int32 Index = 0; Index < Arranged.Num(); ++Index)
		{
			const FArrangedWidget& Child = Arranged[Index];
			Rects.Add(Child);
			CollectArrangedControls(*Child.GetWidgetPtr(), Child.Geometry, Rects);
		}
	}

	void CheckPanelLayout(FAutomationTestBase& Test, STurboMCPPanel& Panel,
		STurboMCPPanel::ETurboMCPView View, const FVector2D& Size)
	{
		FTurboMCPPanelHistoryTestAccess::SetView(Panel, View);
		Panel.SlatePrepass(1.0f);

		FArrangedChildren RootChildren(EVisibility::Visible);
		const FGeometry Root = FGeometry::MakeRoot(Size, FSlateLayoutTransform());
		Panel.ArrangeChildren(Root, RootChildren, true);
		// A second pass lets SWrapBox and AutoWrapText consume the allotted width before the
		// geometry below is read. This is still not a painter or font-metric test.
		Panel.SlatePrepass(1.0f);
		RootChildren.Empty();
		Panel.ArrangeChildren(Root, RootChildren, true);
		const FString Context = FString::Printf(TEXT("panel layout at %.0fx%.0f"),
			Size.X, Size.Y);
		Test.TestTrue(Context + TEXT(" arranges a root child"), RootChildren.Num() > 0);
		bool bPositiveRoot = false;
		for (int32 Index = 0; Index < RootChildren.Num(); ++Index)
		{
			const auto LocalSize = RootChildren[Index].Geometry.GetLocalSize();
			bPositiveRoot = bPositiveRoot || (LocalSize.X > 0.0f && LocalSize.Y > 0.0f);
		}
		Test.TestTrue(Context + TEXT(" gives the active view usable space"), bPositiveRoot);

		TArray<FArrangedWidget> Rects;
		for (int32 Index = 0; Index < RootChildren.Num(); ++Index)
		{
			CollectArrangedControls(*RootChildren[Index].GetWidgetPtr(), RootChildren[Index].Geometry, Rects);
		}

		auto CheckControl = [&](SWidget* Control, const TCHAR* Name, bool bExpectedVisible)
		{
			Test.TestTrue(Context + TEXT(" has a ") + Name + TEXT(" widget"), Control != nullptr);
			if (Control == nullptr)
			{
				return;
			}
			const FArrangedWidget* Found = Rects.FindByPredicate(
				[Control](const FArrangedWidget& Candidate)
				{
					return Candidate.GetWidgetPtr() == Control;
				});
			if (!bExpectedVisible)
			{
				Test.TestFalse(Context + TEXT(" collapses the ") + Name, Found != nullptr);
				return;
			}
			Test.TestTrue(Context + TEXT(" arranges the ") + Name, Found != nullptr);
			if (Found == nullptr)
			{
				return;
			}
			const auto ControlSize = Found->Geometry.GetLocalSize();
			Test.TestTrue(Context + TEXT(" gives the ") + Name + TEXT(" usable area"),
				ControlSize.X > 0.0f && ControlSize.Y > 0.0f);
			const FSlateRect Rect = Found->Geometry.GetLayoutBoundingRect();
			Test.TestTrue(Context + TEXT(" keeps the ") + Name + TEXT(" within the window"),
				Rect.Left >= -1.0f && Rect.Right <= Size.X + 1.0f
				&& Rect.Top >= -1.0f && Rect.Bottom <= Size.Y + 1.0f);
		};

		CheckControl(FTurboMCPPanelHistoryTestAccess::RefreshControl(Panel), TEXT("Refresh button"), true);
		CheckControl(FTurboMCPPanelHistoryTestAccess::MonitorControl(Panel), TEXT("Monitor button"), true);
		CheckControl(FTurboMCPPanelHistoryTestAccess::ToolsControl(Panel), TEXT("Tools button"), true);
		CheckControl(FTurboMCPPanelHistoryTestAccess::RecordControl(Panel), TEXT("recording control"), true);

		if (View == STurboMCPPanel::ETurboMCPView::Monitor)
		{
			CheckControl(FTurboMCPPanelHistoryTestAccess::StatusCombo(Panel), TEXT("status filter"), true);
			CheckControl(FTurboMCPPanelHistoryTestAccess::HistoryArea(Panel), TEXT("history area"), true);
			CheckControl(FTurboMCPPanelHistoryTestAccess::InspectorArea(Panel), TEXT("inspector area"), true);
			CheckControl(FTurboMCPPanelHistoryTestAccess::ToolsetCombo(Panel), TEXT("toolset selector"), false);
			CheckControl(FTurboMCPPanelHistoryTestAccess::ToolCombo(Panel), TEXT("tool selector"), false);
			CheckControl(FTurboMCPPanelHistoryTestAccess::FillExampleControl(Panel), TEXT("Fill example button"), false);
			CheckControl(FTurboMCPPanelHistoryTestAccess::CallControl(Panel), TEXT("Call button"), false);
			CheckControl(FTurboMCPPanelHistoryTestAccess::ArgumentsArea(Panel), TEXT("arguments area"), false);
			CheckControl(FTurboMCPPanelHistoryTestAccess::ResultArea(Panel), TEXT("result area"), false);
		}
		else
		{
			CheckControl(FTurboMCPPanelHistoryTestAccess::StatusCombo(Panel), TEXT("status filter"), false);
			CheckControl(FTurboMCPPanelHistoryTestAccess::HistoryArea(Panel), TEXT("history area"), false);
			CheckControl(FTurboMCPPanelHistoryTestAccess::InspectorArea(Panel), TEXT("inspector area"), false);
			CheckControl(FTurboMCPPanelHistoryTestAccess::ToolsetCombo(Panel), TEXT("toolset selector"), true);
			CheckControl(FTurboMCPPanelHistoryTestAccess::ToolCombo(Panel), TEXT("tool selector"), true);
			CheckControl(FTurboMCPPanelHistoryTestAccess::FillExampleControl(Panel), TEXT("Fill example button"), true);
			CheckControl(FTurboMCPPanelHistoryTestAccess::CallControl(Panel), TEXT("Call button"), true);
			CheckControl(FTurboMCPPanelHistoryTestAccess::ArgumentsArea(Panel), TEXT("arguments area"), true);
			CheckControl(FTurboMCPPanelHistoryTestAccess::ResultArea(Panel), TEXT("result area"), true);
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTurboMCPPanelHistoryTest,
	"TurboMCP.Panel.History",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPPanelHistoryTest::RunTest(const FString& Parameters)
{
	if (!FSlateApplication::IsInitialized())
	{
		AddError(TEXT("Slate is not initialized; the panel history fixture cannot run"));
		return false;
	}

	TUniquePtr<FTurboMCPCallLog> Log(FTurboMCPCallLog::CreateForTest(true));
	if (!Log.IsValid())
	{
		AddError(TEXT("the isolated test log could not be created"));
		return false;
	}

	for (int32 Index = 0; Index < 1000; ++Index)
	{
		AddCall(*Log, *FString::Printf(TEXT("tool-%d"), Index), TEXT("end"), TEXT("plugin"), 0, 0);
	}
	const uint64 SeededRevision = Log->GetRevision();
	TestEqual(TEXT("the isolated log has one revision per seeded write"), SeededRevision, uint64(1000));
	const FTurboMCPCallLog::FSnapshot Seeded = Log->GetSnapshot();
	TestEqual(TEXT("the snapshot entries match the isolated log"), Seeded.Entries.Num(), Log->NumEntries());
	TestEqual(TEXT("the snapshot revision matches the log revision"), Seeded.Revision, SeededRevision);

	TSharedRef<STurboMCPPanel> Panel = SNew(STurboMCPPanel).TestCallLog(Log.Get());
	TestEqual(TEXT("the panel bound the isolated log before its initial read"), CallRows(*Panel), 1000);

	const bool bLogWasEnabled = Log->IsEnabled();
	TestTrue(TEXT("the default view is Monitor"),
		FTurboMCPPanelHistoryTestAccess::View(*Panel) == STurboMCPPanel::ETurboMCPView::Monitor);
	FTurboMCPPanelHistoryTestAccess::SetView(*Panel, STurboMCPPanel::ETurboMCPView::Tools);
	TestTrue(TEXT("the view switches to Tools"),
		FTurboMCPPanelHistoryTestAccess::View(*Panel) == STurboMCPPanel::ETurboMCPView::Tools);
	TestFalse(TEXT("switching views starts no call"), Panel->GetToolRunner().IsCallPending());
	TestFalse(TEXT("switching views leaves the call result unset"), Panel->GetToolRunner().GetResult().bIsComplete);
	TestTrue(TEXT("switching views does not change the recording setting"), Log->IsEnabled() == bLogWasEnabled);
	FTurboMCPPanelHistoryTestAccess::SetView(*Panel, STurboMCPPanel::ETurboMCPView::Monitor);
	TestTrue(TEXT("the view switches back to Monitor"),
		FTurboMCPPanelHistoryTestAccess::View(*Panel) == STurboMCPPanel::ETurboMCPView::Monitor);

	// Refresh reads the registry again, and it keeps the choice and the typed arguments of the user.
	using FAccess = FTurboMCPPanelHistoryTestAccess;
	FAccess::ForgetToolLists(*Panel);
	TestTrue(TEXT("the fixture panel has no tool list"), FAccess::Toolsets(*Panel).IsEmpty() && FAccess::Tools(*Panel).IsEmpty());
	FAccess::PressRefresh(*Panel);
	TestTrue(TEXT("Refresh lists the toolsets"), FAccess::Toolsets(*Panel).Num() > 1);
	TestTrue(TEXT("Refresh lists the tools of the selected toolset"), !FAccess::Tools(*Panel).IsEmpty());
	TestFalse(TEXT("both combo boxes show the panel selection after Refresh"), FAccess::Selection(*Panel).IsEmpty());
	const TSharedPtr<FString>* ReadToolset = FAccess::Toolsets(*Panel).FindByPredicate(
		[](const TSharedPtr<FString>& Option) { return Option->EndsWith(TEXT("TurboMCPReadToolset")); });
	if (TestTrue(TEXT("the read toolset is listed"), ReadToolset != nullptr))
	{
		FAccess::SelectToolset(*Panel, TSharedPtr<FString>(*ReadToolset));
		TestTrue(TEXT("a toolset change lists its tools"), FAccess::Tools(*Panel).Num() > 1);
		FAccess::SelectTool(*Panel, TSharedPtr<FString>(FAccess::Tools(*Panel)[1]));
		FAccess::TypeArguments(*Panel, TEXT("{\"typed\":true}"));
		const FString Before = FAccess::Selection(*Panel);
		TestFalse(TEXT("the combo boxes follow a choice"), Before.IsEmpty());
		FAccess::PressRefresh(*Panel);
		TestEqual(TEXT("Refresh keeps the selected toolset and tool"), FAccess::Selection(*Panel), Before);
		TestEqual(TEXT("Refresh keeps the typed arguments"), FAccess::Arguments(*Panel), FString(TEXT("{\"typed\":true}")));
	}

	// Actual Slate prepass/arrangement at the two requested window sizes. This checks visible
	// controls and horizontal bounds; it is not a screenshot or a painter test.
	CheckPanelLayout(*this, *Panel, STurboMCPPanel::ETurboMCPView::Monitor, FVector2D(400.0f, 650.0f));
	CheckPanelLayout(*this, *Panel, STurboMCPPanel::ETurboMCPView::Tools, FVector2D(400.0f, 650.0f));
	CheckPanelLayout(*this, *Panel, STurboMCPPanel::ETurboMCPView::Monitor, FVector2D(1000.0f, 700.0f));
	CheckPanelLayout(*this, *Panel, STurboMCPPanel::ETurboMCPView::Tools, FVector2D(1000.0f, 700.0f));
	FTurboMCPPanelHistoryTestAccess::SetView(*Panel, STurboMCPPanel::ETurboMCPView::Monitor);
	TestTrue(TEXT("layout checks restore the Monitor view"),
		FTurboMCPPanelHistoryTestAccess::View(*Panel) == STurboMCPPanel::ETurboMCPView::Monitor);

	// At the cap a new write changes the revision but not the entry count.
	AddCall(*Log, TEXT("tool-newest"), TEXT("end"), TEXT("plugin"), 4, 1);
	TestEqual(TEXT("the log stays capped"), Log->NumEntries(), 1000);
	TestTrue(TEXT("the revision moves at the cap"), Log->GetRevision() > SeededRevision);
	TestTrue(TEXT("the panel refreshes at the cap"), FTurboMCPPanelHistoryTestAccess::Refresh(*Panel));
	TestEqual(TEXT("the panel rendered the new revision"), FTurboMCPPanelHistoryTestAccess::RenderedRevision(*Panel), Log->GetRevision());
	TestEqual(TEXT("the capped list still holds one call per record"), CallRows(*Panel), 1000);
	if (const FTurboMCPCallTimeline::FListEntry* Newest = LastCallRow(*this, *Panel, TEXT("capped history")))
	{
		TestEqual(TEXT("the newest capped row is visible"), Newest->Call.Tool, FString(TEXT("tool-newest")));
	}

	// An unchanged revision must not rebuild.
	const uint64 CapRebuilds = FTurboMCPPanelHistoryTestAccess::Rebuilds(*Panel);
	TestFalse(TEXT("an unchanged revision does not refresh"), FTurboMCPPanelHistoryTestAccess::Refresh(*Panel));
	TestEqual(TEXT("an unchanged revision does not rebuild"), FTurboMCPPanelHistoryTestAccess::Rebuilds(*Panel), CapRebuilds);

	// Clear and refill to the same count; a count-only signal would miss this.
	const uint64 BeforeClear = Log->GetRevision();
	Log->Clear();
	TestTrue(TEXT("Clear advances the revision"), Log->GetRevision() > BeforeClear);
	for (int32 Index = 0; Index < 1000; ++Index)
	{
		AddCall(*Log, *FString::Printf(TEXT("refill-%d"), Index), TEXT("end"), TEXT("plugin"), 0, 0);
	}
	TestEqual(TEXT("the refill returns to the same entry count"), Log->NumEntries(), 1000);
	TestTrue(TEXT("a clear/refill revision change refreshes"), FTurboMCPPanelHistoryTestAccess::Refresh(*Panel));
	if (const FTurboMCPCallTimeline::FListEntry* Refilled = LastCallRow(*this, *Panel, TEXT("refilled history")))
	{
		TestEqual(TEXT("the refill rows are the new calls"), Refilled->Call.Tool, FString(TEXT("refill-999")));
	}

	// Missing engine payloads are not empty responses or numeric estimates.
	FTurboMCPCallLog::FEntry EngineRow;
	EngineRow.Source = TEXT("engine"); EngineRow.Phase = TEXT("end");
	const FString MissingRow = FTurboMCPCallTimeline::RenderRow(EngineRow);
	TestTrue(TEXT("Engine row explains unavailable size"), MissingRow.Contains(TEXT("response size: not provided by engine")));
	TestTrue(TEXT("Engine arguments are not falsely called empty"), MissingRow.Contains(TEXT("arguments not recorded")));
	TestTrue(TEXT("Unknown tokens are not presented as an estimate"), MissingRow.Contains(TEXT("tokens: not estimated")) && !MissingRow.Contains(TEXT("~unknown")));
	EngineRow.Source = TEXT("plugin"); EngineRow.ResultChars = 0; EngineRow.TokenEstimate = 0;
	const FString ZeroRow = FTurboMCPCallTimeline::RenderRow(EngineRow);
	TestTrue(TEXT("Measured zero stays numeric"), ZeroRow.Contains(TEXT("0 chars")) && ZeroRow.Contains(TEXT("~0 tokens")));

	// Measured zero, unknown sizes and completion-not-observed are distinct.
	Log->Clear();
	AddCall(*Log, TEXT("measured-zero"), TEXT("end"), TEXT("plugin"), 0, 0);
	AddCall(*Log, TEXT("unknown"), TEXT("end"), TEXT("plugin"), FTurboMCPCallLog::FEntry::NotMeasured,
		FTurboMCPCallLog::FEntry::NotMeasured);
	AddCall(*Log, TEXT("engine-only"), TEXT("end"), TEXT("engine"), FTurboMCPCallLog::FEntry::NotMeasured,
		FTurboMCPCallLog::FEntry::NotMeasured);
	AddCall(*Log, TEXT("unfinished"), TEXT("start"), TEXT("plugin"), FTurboMCPCallLog::FEntry::NotMeasured,
		FTurboMCPCallLog::FEntry::NotMeasured);
	TestTrue(TEXT("the summary refreshes for the state fixture"), FTurboMCPPanelHistoryTestAccess::Refresh(*Panel));
	const FText Summary = FTurboMCPPanelHistoryTestAccess::Summary(*Panel);
	TestTrue(TEXT("measured zero has its own count"), Summary.ToString().Contains(TEXT("1 measured zero")));
	TestTrue(TEXT("measured zero is not counted as known characters"), Summary.ToString().Contains(TEXT("0 chars known")));
	TestTrue(TEXT("unknown character counts are stated"), Summary.ToString().Contains(TEXT("2 chars unknown")));
	TestTrue(TEXT("token estimates are labelled"), Summary.ToString().Contains(TEXT("~0 tokens estimated")));
	TestTrue(TEXT("unknown tokens are stated"), Summary.ToString().Contains(TEXT("2 tokens unknown")));
	TestTrue(TEXT("an unmatched start is completion not observed"),
		Summary.ToString().Contains(TEXT("1 completion not observed")));
	TestFalse(TEXT("an unmatched start is not reported as running"),
		Summary.ToString().Contains(TEXT("running")));
	if (const FTurboMCPCallTimeline::FListEntry* Unfinished = LastCallRow(*this, *Panel, TEXT("unfinished history")))
	{
		TestTrue(TEXT("the unfinished row is rendered honestly"),
			FTurboMCPCallTimeline::RenderRow(Unfinished->Call).Contains(TEXT("completion not observed")));
	}

	// The selected-call inspector reads actual fields and never executes. Selecting twice must leave
	// the runner and recording setting untouched.
	AddDetailedCall(*Log, TEXT("detailed"));
	TestTrue(TEXT("the detail fixture refreshes"), FTurboMCPPanelHistoryTestAccess::Refresh(*Panel));
	const bool bLogBeforeSelection = Log->IsEnabled();
	const bool bPendingBeforeSelection = Panel->GetToolRunner().IsCallPending();
	const bool bCompleteBeforeSelection = Panel->GetToolRunner().GetResult().bIsComplete;
	if (LastCallRow(*this, *Panel, TEXT("detailed history")) != nullptr)
	{
		const TSharedPtr<FTurboMCPCallTimeline::FListEntry> Selected =
			FTurboMCPPanelHistoryTestAccess::Rows(*Panel).Last();
		Panel->ToggleTimelineRow(Selected);
		TestTrue(TEXT("the detailed inspector shows ok"),
			FTurboMCPPanelHistoryTestAccess::InspectorHeader(*Panel).ToString().Contains(TEXT("ok")));
		const FString Detail = FTurboMCPPanelHistoryTestAccess::InspectorDetail(*Panel).ToString();
		TestTrue(TEXT("the inspector shows the actual request"), Detail.Contains(TEXT("{\"asset\":\"BP_NodeTest\"}")));
		TestTrue(TEXT("the inspector shows the actual result"), Detail.Contains(TEXT("known result")));
		TestTrue(TEXT("the inspector shows known characters"), Detail.Contains(TEXT("characters: 12")));
		TestTrue(TEXT("the inspector labels the token estimate"), Detail.Contains(TEXT("tokens (estimate): 3")));
	}
	bool bFoundUnfinished = false;
	for (const TSharedPtr<FTurboMCPCallTimeline::FListEntry>& Row : FTurboMCPPanelHistoryTestAccess::Rows(*Panel))
	{
		if (Row.IsValid() && !Row->bHeading && Row->Call.Tool == TEXT("unfinished"))
		{
			bFoundUnfinished = true;
			Panel->ToggleTimelineRow(Row);
			TestTrue(TEXT("an unfinished inspector header says completion not observed"),
				FTurboMCPPanelHistoryTestAccess::InspectorHeader(*Panel).ToString().Contains(TEXT("completion not observed")));
			TestTrue(TEXT("an unfinished inspector says the result is unavailable"),
				FTurboMCPPanelHistoryTestAccess::InspectorDetail(*Panel).ToString().Contains(
					TEXT("unavailable (completion not observed)")));
			break;
		}
	}
	TestTrue(TEXT("the unfinished history prerequisite is present"), bFoundUnfinished);

	bool bFoundEngineOnly = false;
	for (const TSharedPtr<FTurboMCPCallTimeline::FListEntry>& Row : FTurboMCPPanelHistoryTestAccess::Rows(*Panel))
	{
		if (Row.IsValid() && !Row->bHeading && Row->Call.Tool == TEXT("engine-only"))
		{
			bFoundEngineOnly = true;
			Panel->ToggleTimelineRow(Row);
			TestTrue(TEXT("an engine-only inspector says the request is unavailable"),
				FTurboMCPPanelHistoryTestAccess::InspectorDetail(*Panel).ToString().Contains(
					TEXT("request: unavailable (not recorded)")));
			TestTrue(TEXT("an engine-only inspector says the result is unavailable"),
				FTurboMCPPanelHistoryTestAccess::InspectorDetail(*Panel).ToString().Contains(
					TEXT("result: unavailable (not recorded)")));
			break;
		}
	}
	TestTrue(TEXT("the engine-only history prerequisite is present"), bFoundEngineOnly);
	TestFalse(TEXT("selecting history starts no call"), Panel->GetToolRunner().IsCallPending());
	TestTrue(TEXT("selecting history leaves the call result unset"),
		Panel->GetToolRunner().GetResult().bIsComplete == bCompleteBeforeSelection);
	TestFalse(TEXT("selecting history leaves no call pending"), bPendingBeforeSelection);
	TestTrue(TEXT("selecting history does not change the recording setting"), Log->IsEnabled() == bLogBeforeSelection);

	// The selected call is pinned. An unrelated append must not silently switch the inspector, and a
	// filter, eviction or Clear must say that the pinned call is no longer in the current list.
	if (LastCallRow(*this, *Panel, TEXT("pinned history")) != nullptr)
	{
		Panel->ToggleTimelineRow(FTurboMCPPanelHistoryTestAccess::Rows(*Panel).Last());
		AddCall(*Log, TEXT("unrelated"), TEXT("end"), TEXT("plugin"), 0, 0);
		TestTrue(TEXT("the pinned inspector survives an unrelated append"),
			FTurboMCPPanelHistoryTestAccess::Refresh(*Panel));
		TestTrue(TEXT("the pinned inspector still shows the selected call"),
			FTurboMCPPanelHistoryTestAccess::InspectorDetail(*Panel).ToString().Contains(TEXT("known result")));
		TestFalse(TEXT("an exact match is not reported as missing"),
			FTurboMCPPanelHistoryTestAccess::InspectorHeader(*Panel).ToString().Contains(TEXT("not in the current")));

		FTurboMCPPanelHistoryTestAccess::SetToolFilter(*Panel, TEXT("unfinished"));
		TestTrue(TEXT("a filter that excludes the selected call says so"),
			FTurboMCPPanelHistoryTestAccess::InspectorHeader(*Panel).ToString().Contains(TEXT("not in the current")));
		TestTrue(TEXT("a filter does not replace the pinned detail"),
			FTurboMCPPanelHistoryTestAccess::InspectorDetail(*Panel).ToString().Contains(TEXT("known result")));
		FTurboMCPPanelHistoryTestAccess::SetToolFilter(*Panel, TEXT(""));
		TestFalse(TEXT("clearing the filter reattaches the exact selected call"),
			FTurboMCPPanelHistoryTestAccess::InspectorHeader(*Panel).ToString().Contains(TEXT("not in the current")));

		for (int32 Index = 0; Index < 1001; ++Index)
		{
			AddCall(*Log, *FString::Printf(TEXT("evict-%d"), Index), TEXT("end"), TEXT("plugin"), 0, 0);
		}
		TestTrue(TEXT("eviction of the selected call refreshes the panel"),
			FTurboMCPPanelHistoryTestAccess::Refresh(*Panel));
		TestTrue(TEXT("eviction says the pinned call is no longer in the list"),
			FTurboMCPPanelHistoryTestAccess::InspectorHeader(*Panel).ToString().Contains(TEXT("not in the current")));
		TestTrue(TEXT("eviction leaves the pinned detail intact"),
			FTurboMCPPanelHistoryTestAccess::InspectorDetail(*Panel).ToString().Contains(TEXT("known result")));

		Log->Clear();
		TestTrue(TEXT("Clear refreshes the panel"), FTurboMCPPanelHistoryTestAccess::Refresh(*Panel));
		TestTrue(TEXT("Clear says the pinned call is no longer in the list"),
			FTurboMCPPanelHistoryTestAccess::InspectorHeader(*Panel).ToString().Contains(TEXT("not in the current")));
		TestTrue(TEXT("Clear leaves the pinned detail intact"),
			FTurboMCPPanelHistoryTestAccess::InspectorDetail(*Panel).ToString().Contains(TEXT("known result")));
	}

	// A disabled write changes neither entries nor revision.
	Log->SetEnabled(false);
	TestTrue(TEXT("a recording switch refreshes the summary"), FTurboMCPPanelHistoryTestAccess::Refresh(*Panel));
	TestTrue(TEXT("the summary shows that recording is off"),
		FTurboMCPPanelHistoryTestAccess::Summary(*Panel).ToString().StartsWith(TEXT("off")));
	const uint64 DisabledRevision = Log->GetRevision();
	const int32 DisabledEntries = Log->NumEntries();
	AddCall(*Log, TEXT("disabled"), TEXT("end"), TEXT("plugin"), 1, 1);
	TestEqual(TEXT("a disabled write does not change the revision"), Log->GetRevision(), DisabledRevision);
	TestEqual(TEXT("a disabled write does not change the entries"), Log->NumEntries(), DisabledEntries);

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
