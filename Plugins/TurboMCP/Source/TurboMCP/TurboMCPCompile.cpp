// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPTransactionGuard.h"
#include "TurboMCPResult.h"
#include "TurboMCPCallRecorder.h"
#include "TurboMCPCompileBaseline.h"

#include "Algo/StableSort.h"
#include "Containers/UnrealString.h"
#include "CoreGlobals.h"
#include "Editor.h"
#include "Editor/EditorEngine.h"
#include "EditorAssetLibrary.h"
#include "EditorFramework/AssetImportData.h"
#include "Engine/Blueprint.h"
#include "Engine/World.h"
#include "FileHelpers.h"
#include "Kismet2/CompilerResultsLog.h"
#include "HAL/FileManager.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Misc/StringOutputDevice.h"
#include "Templates/UnrealTemplate.h"
#include "UObject/Object.h"
#include "UObject/ObjectSaveContext.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/UObjectGlobals.h"
#include "WidgetBlueprint.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "TurboMCPGraphReachability.h"
#include "TurboMCPNodeId.h"

#include "Logging.h"
#include "TurboMCPAssetResolver.h"
#include "TurboMCPLogCapture.h"
#include "TurboMCPSourceControlWrite.h"

/** Compile and save inspect actual per-asset results. Neither operation promises
 * transaction rollback. Compilation can reinstance classes; save writes packages.
 * Save warnings are summarized while compiler diagnostics retain actionable text.
 */
namespace
{
	/** How many assets one compile or save call may handle. */
	constexpr int32 MaxAssetsPerCall = 25;

	/** Why a write was refused, or empty when it can proceed. */
	FString WriteRefusalReason()
	{
		if (!GIsEditor)
		{
			return TEXT("not in the editor, so nothing can be compiled or saved");
		}
		if (GEditor == nullptr)
		{
			return TEXT("the editor is not available yet, try again once it has loaded");
		}

		// D-34: saving during play or simulate failed or half worked, so both are
		// refused with the reason rather than attempted.
		if (GEditor->IsPlaySessionInProgress())
		{
			return TEXT("a play in editor session is running or queued, and saving during ")
				TEXT("play is refused (D-34). Nothing saved or queued. Earlier edits may still be unsaved; this refusal does not undo them. Stop the session, call ReadTurboMCPDirtyList, inspect and compile changed assets, then explicitly save the assets you want to keep.");
		}
		if (GEditor->IsSimulateInEditorInProgress())
		{
			return TEXT("a simulate in editor session is running or queued, and saving during ")
				TEXT("simulate is refused (D-34). Nothing saved or queued. Earlier edits may still be unsaved; this refusal does not undo them. Stop simulation, call ReadTurboMCPDirtyList, inspect and compile changed assets, then explicitly save the assets you want to keep.");
		}
		return FString();
	}

	/** True when the asset kind can be compiled at all. */
	bool CanCompile(const UObject* InAsset, UBlueprint*& OutBlueprint)
	{
		OutBlueprint = const_cast<UBlueprint*>(Cast<UBlueprint>(InAsset));
		return OutBlueprint != nullptr;
	}

	/**
	 * One line per compiler message, with the reader ID of the node that caused it where the engine
	 * gives one. New diagnostics come first, so the message limit cannot hide them behind existing ones.
	 */
	FString DescribeCompileMessages(const FCompilerResultsLog& InLog,
		const TurboMCPCompileBaseline::FComparison& InComparison, int32 InMaxMessages)
	{
		TArray<int32> Order;
		Order.Reserve(InLog.Messages.Num());
		for (int32 Index = 0; Index < InLog.Messages.Num(); ++Index)
		{
			Order.Add(Index);
		}
		Algo::StableSortBy(Order, [&InLog, &InComparison](const int32 Index)
		{
			return InComparison.bIsNew[Index] ? 0
				: InLog.Messages[Index]->GetSeverity() != EMessageSeverity::Info ? 1 : 2;
		});

		FString Lines;
		const int32 Shown = FMath::Min(Order.Num(), InMaxMessages);
		for (int32 Position = 0; Position < Shown; ++Position)
		{
			const int32 Index = Order[Position];
			const FTokenizedMessage& Message = *InLog.Messages[Index];
			const EMessageSeverity::Type Severity = Message.GetSeverity();
			const TCHAR* SeverityText =
				Severity == EMessageSeverity::Error ? TEXT("error")
				: Severity == EMessageSeverity::PerformanceWarning ? TEXT("warning")
				: Severity == EMessageSeverity::Warning ? TEXT("warning")
				: TEXT("note");
			// Only a new diagnostic has a mark, so the line of an existing one stays equal between two compiles.
			const TCHAR* AgeText = InComparison.bIsNew[Index] ? TEXT("new ") : TEXT("");

			FString Text = Message.ToText().ToString();
			Text.TrimStartAndEndInline();
			int32 Newline = INDEX_NONE;
			if (Text.FindChar(TEXT('\n'), Newline))
			{
				Text = Text.Left(Newline).TrimEnd();
			}

			Lines += FString::Printf(TEXT("\n    %s%s: %s"), AgeText, SeverityText, *Text);

			// The compiler expands nodes into transient graphs. The ID of such a node does not resolve later.
			const UEdGraphNode* Node = TurboMCPCompileBaseline::FindNode(Message);
			if (Node != nullptr && Node->GetGraph() != nullptr && !Node->GetGraph()->HasAnyFlags(RF_Transient))
			{
				Lines += FString::Printf(TEXT("  [%s]"), *TurboMCPNodeId::MakeForNode(Node));
			}
		}

		if (InLog.Messages.Num() > Shown)
		{
			Lines += FString::Printf(TEXT("\n    (%d more message(s) not shown)"),
				InLog.Messages.Num() - Shown);
		}

		return Lines;
	}

	/** One line that separates the diagnostics of this compile from the earlier ones, or empty when there are none. */
	FString DescribeBaseline(const TurboMCPCompileBaseline::FComparison& InComparison, bool bHasDiagnostics, bool bHasErrors)
	{
		if (!InComparison.bHasBaseline)
		{
			return bHasDiagnostics
				? TEXT("\n    diagnostics: no earlier compile to compare with, so new and existing ones cannot be separated; the next compile compares with this one")
				: FString();
		}
		if (!bHasDiagnostics && InComparison.NotReported == 0)
		{
			return FString();
		}
		return FString::Printf(TEXT("\n    diagnostics since the earlier compile: %d new, %d existing, %d no longer reported%s"),
			InComparison.New, InComparison.Existing, InComparison.NotReported,
			bHasErrors && InComparison.NotReported > 0
				? TEXT("; an error can stop the compiler before it reports them, so they stay in the baseline") : TEXT(""));
	}

	/** True when the package holding this object still has unsaved changes. */
	bool HasUnsavedChanges(const FString& InPackagePath)
	{
		const UPackage* Package = FindPackage(nullptr, *InPackagePath);
		return Package != nullptr && Package->IsDirty();
	}

	/**
	 * Why a save refuses this object before its checkout and its write, or empty. `OutCode` is set only with a reason.
	 * A null object gives no reason, because only a loaded object can show that it is not an asset.
	 */
	FString SaveTargetRefusal(const FTurboMCPAssetResolver::FResolved& Target, UObject* Asset, bool bWithoutThumbnail,
		ETurboMCPRefusal& OutCode)
	{
		UPackage* const Package = Asset != nullptr ? Asset->GetPackage() : nullptr;
		// A direct package save writes a level to a `.uasset` file beside its `.umap` file and clears the dirty flag.
		// The level changes are then lost without a message. The editor save selects the correct file.
		if (bWithoutThumbnail
			&& (Target.AssetClass == UWorld::StaticClass()->GetPathName()
				|| (Package != nullptr && (Package->ContainsMap() || UWorld::FindWorldInPackage(Package) != nullptr
					|| UWorld::FollowWorldRedirectorInPackage(Package) != nullptr))))
		{
			OutCode = ETurboMCPRefusal::UnsupportedKind;
			return TEXT("its package holds a level, and this tool cannot write a level. Save it with EditTurboMCPSave.");
		}
		// The save sets the public and standalone flags on its object. An inner object must not get these flags.
		if (Asset != nullptr && (Asset->HasAnyFlags(RF_ClassDefaultObject)
			|| (Asset->GetOuter() != Package && Asset->GetExternalPackage() == nullptr)))
		{
			OutCode = ETurboMCPRefusal::InvalidArgument;
			return FString::Printf(TEXT("it is an object inside an asset, not an asset. Save its asset %s."), *Package->GetName());
		}
		return FString();
	}
}

FString UTurboMCPEditToolset::EditTurboMCPCompile(const FString& Assets)
{
	const TArray<FString> Parts = FTurboMCPAssetResolver::SplitList(Assets);
	if (Parts.Num() == 0)
	{
		return TEXT("error: no asset given. Pass one or more assets separated by commas or pipes.");
	}
	if (Parts.Num() > MaxAssetsPerCall)
	{
		return FString::Printf(
			TEXT("error: %d assets given, and one call handles at most %d. Split the list."),
			Parts.Num(), MaxAssetsPerCall);
	}

	// Public tool dispatch refuses asset edits during PIE. Internal callers still
	// require an available editor before entering the compiler.
	if (!GIsEditor || GEditor == nullptr)
	{
		return FString::Printf(TEXT("error: %s."), *WriteRefusalReason());
	}

	// Compilation can reinstance dependent Widget classes. An enclosing script's
	// undo cannot reliably restore that object graph, so refuse before loading assets.
	if (TurboMCPTransactionGuard::IsForeignTransactionActive())
	{
		return TEXT("error: compile refused while an editor transaction is active. ")
			TEXT("Finish the edit batch and verify its outcome, then compile in a separate call. ")
			TEXT("Nothing was compiled; the caller's transaction was not ended or undone.");
	}

	FString Result = FString::Printf(TEXT("compiling %d asset(s)"), Parts.Num());

	int32 CleanCount = 0;
	int32 WarningCount = 0;
	int32 ErrorCount = 0;
	int32 RefusedCount = 0;
	FString Lines;
	FString Errors;

	// Warnings raised by the compile pass itself are counted so a compile that
	// logs a warning says so, without any of the text reaching the result.
	FTurboMCPLogCapture Capture;

	for (const FString& Part : Parts)
	{
		FTurboMCPAssetResolver::FResolved Resolved;
		const FString ResolveError = FTurboMCPAssetResolver::Resolve(Part, Resolved);
		if (!ResolveError.IsEmpty())
		{
			Errors += TEXT("\n") + ResolveError;
			++RefusedCount;
			continue;
		}

		// The object must be loaded to compile. Loading is what an Edit may do;
		// it does not change the asset.
		UObject* Loaded = FindObject<UObject>(nullptr, *Resolved.ObjectPath);
		if (Loaded == nullptr)
		{
			Loaded = LoadObject<UObject>(nullptr, *Resolved.ObjectPath);
		}

		if (Loaded == nullptr)
		{
			// P1: name why rather than reporting a bare failure.
			Errors += FString::Printf(
				TEXT("\nerror: %s could not be loaded, so it could not be compiled."),
				*Resolved.ObjectPath);
			++RefusedCount;
			continue;
		}

		UBlueprint* Blueprint = nullptr;
		if (!CanCompile(Loaded, Blueprint) || Blueprint == nullptr)
		{
			Errors += FString::Printf(
				TEXT("\nerror: %s is a %s, which cannot be compiled. ")
				TEXT("Only Blueprints and widgets compile."),
				*Resolved.ObjectPath, *Loaded->GetClass()->GetName());
			++RefusedCount;
			continue;
		}

		// *** THE MARK IS TAKEN BEFORE THE COMPILE SO THE CAPTURE CAN ATTRIBUTE WHAT FOLLOWS TO THIS ASSET. ***
		// TWO MARKS, BECAUSE THEY INDEX TWO DIFFERENT STORES: `Mark()` counts warnings, `ErrorMark()` counts
		// errors, and reading one as the other would attribute the wrong messages to this asset.
		const int32 CompileMark = Capture.Mark();
		const int32 CompileErrorMark = Capture.ErrorMark();
		const int32 CompileEnsureMark = Capture.EnsureMark();

		FCompilerResultsLog CompileLog;
		CompileLog.bLogInfoOnly = false;
		{
			// The undo of a host capture would remove the replaced actors from their level. The engine library has the same guard.
			TGuardValue<ITransaction*> SuppressCompileUndo(GUndo, nullptr);
			// Saving is a separate tool action, regardless of the editor preference.
			FKismetEditorUtilities::CompileBlueprint(Blueprint, EBlueprintCompileOptions::SkipSave, &CompileLog);
		}
		TurboMCPTransactionGuard::KeepCompileOutOfHostUndo(*Blueprint);
		const TurboMCPCompileBaseline::FComparison Comparison = TurboMCPCompileBaseline::CompareAndRefresh(
			Blueprint->GetPathName(), Blueprint->GetBlueprintGuid(), CompileLog.Messages);
		// The compiler messages are reported from CompileLog below.
		Capture.RemoveCompilerMessages(CompileMark, CompileErrorMark, CompileLog.Messages);

		const bool bHasErrors = CompileLog.NumErrors > 0;
		// *** THE SENTENCE BELOW WAS DECIDED BY `CompileLog` ALONE, AND `FCompilerResultsLog` CARRIES ONLY WHAT THE
		// COMPILER REPORTED. AN ENSURE IS NOT A COMPILER MESSAGE: THE ENGINE LOGS IT TO THE OUTPUT LOG AT `Error` OR
		// `Warning` (`AssertionMacros.cpp:679` AND `:683`), WHICH IS WHY A COMPILE THAT RAISED ONE WAS STILL ANSWERED
		// `clean, 0 warnings`. *** *** THE CAPTURE IS ALREADY HERE AND ALREADY READ LATER FOR THE SAVE'S WARNINGS
		// (`:285`), SO THE VERDICT CONSULTS IT TOO - AND `Capture.WarningCountSince(CompileMark)` IS WHAT ATTRIBUTES
		// THE ENGINE'S MESSAGES TO THIS ASSET RATHER THAN TO ANOTHER. ***
		// BOTH SEVERITIES ARE READ, NOT JUST THE WARNINGS: `GEnsuresAreErrors` logs an ensure at `Error`, so a
		// capture read for warnings alone answers `clean` for exactly the compile this task names.
		const int32 CapturedWarnings = Capture.WarningCountSince(CompileMark);
		const int32 CapturedErrors = Capture.ErrorCountSince(CompileErrorMark);
		const int32 CapturedEnsures = Capture.EnsureCountSince(CompileEnsureMark);
		const bool bHasWarnings = CompileLog.NumWarnings > 0 || CapturedWarnings > 0;
		// AN ENGINE ERROR ALONE IS NOT A COMPILER ERROR, SO IT DOES NOT MAKE THE COMPILE FAIL - BUT IT IS NOT
		// `clean` EITHER, WHICH IS THE ONE THING `T04` FORBIDS.
		const bool bEngineLoggedSomething = CapturedWarnings > 0 || CapturedErrors > 0;

		if (bHasErrors)
		{
			++ErrorCount;
		}
		else if (bHasWarnings || bEngineLoggedSomething)
		{
			++WarningCount;
		}
		else
		{
			++CleanCount;
		}

		// THE SENTENCE NAMES THE SOURCE OF EACH NUMBER, because "3 warnings" cannot be told apart from a
		// capture that counted three lines it never read, and this task exists exactly because a verdict
		// that reads one source reported nothing about another.
		const FString EngineNote = bEngineLoggedSomething
			? FString::Printf(TEXT(", %d warning(s)/%d error(s) from the engine log"),
				CapturedWarnings, CapturedErrors)
			: FString();

		const FString Status = bHasErrors
			? FString::Printf(TEXT("error (%d errors, %d warnings)"), CompileLog.NumErrors, CompileLog.NumWarnings)
			: bHasWarnings
				? FString::Printf(TEXT("clean with %d warning(s)"), CompileLog.NumWarnings + CapturedWarnings) + EngineNote
				: bEngineLoggedSomething
					? FString::Printf(TEXT("not clean, the compiler reported nothing but the engine log did%s"), *EngineNote)
					: TEXT("clean");

		// T-STRUCT-7: an unsaved asset must say it compiled but is not saved, so
		// the caller does not believe a compile put the work on disk.
		const bool bDirty = HasUnsavedChanges(Resolved.PackagePath);

		Lines += FString::Printf(TEXT("\n%s  [%s]"), *Resolved.ObjectPath, *Status);
		Lines += bDirty ? TEXT("  unsaved changes; compile did not save")
			: TEXT("  package not marked dirty; disk content not verified; compile did not save");

		// CO-11: one ensure logs many error lines, so the error count alone does not say that an ensure
		// fired. The ensure can concern another asset that the engine queued during this compile.
		if (CapturedEnsures > 0)
		{
			FString FirstEnsure = Capture.FirstEnsureSince(CompileEnsureMark);
			if (FirstEnsure.IsEmpty())
			{
				FirstEnsure = TEXT("(text not stored)");
			}
			Lines += FString::Printf(TEXT("\n    engine ensure(s) fired during this compile: %d; first: %s"),
				CapturedEnsures, *FirstEnsure);
		}

        // X-41: compiler success is not evidence of a connected execution path.
        TArray<UEdGraph*> Graphs;
        Blueprint->GetAllGraphs(Graphs);
        TSet<const UEdGraph*> SeenGraphs;
        int32 UnreachableExecNodes = 0;
        int32 ShownExecNodes = 0;
        int32 UnexaminedGraphs = 0;
        FString ReachabilityDetails;
        for (const UEdGraph* Graph : Graphs)
        {
            if (!Graph || SeenGraphs.Contains(Graph)) continue;
            SeenGraphs.Add(Graph);
            TSet<const UEdGraphNode*> Reachable;
            if (!TurboMCPGraphReachability::MarkReachable(Graph, Reachable))
            {
                ++UnexaminedGraphs;
                continue;
            }
            for (const UEdGraphNode* Node : Graph->Nodes)
            {
                if (!Node || Reachable.Contains(Node)) continue;
                bool HasExecutionInput = false;
                for (const UEdGraphPin* Pin : Node->Pins)
                    if (Pin && !Pin->bOrphanedPin && Pin->Direction == EGPD_Input && Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec)
                        HasExecutionInput = true;
                if (!HasExecutionInput) continue;
                ++UnreachableExecNodes;
                if (ShownExecNodes++ < 20)
                    ReachabilityDetails += FString::Printf(TEXT("\n  %s: %s (%s)"), *Graph->GetName(),
                        *TurboMCPNodeId::MakeForNode(Node, true), *TurboMCPNodeId::GetNodeTitle(Node));
            }
        }
        Lines += FString::Printf(TEXT("\n  structural reachability: %d execution-input node(s) not reached from recognized entries; separate from compiler verdict; not runtime proof"), UnreachableExecNodes);
        Lines += ReachabilityDetails;
        if (UnreachableExecNodes > 20)
            Lines += FString::Printf(TEXT("\n  %d more; use ReadTurboMCPGraphLoad for graph detail"), UnreachableExecNodes - 20);
        if (UnexaminedGraphs > 0)
            Lines += FString::Printf(TEXT("\n  %d graph(s) not examined for reachability: not an event, function or macro graph"), UnexaminedGraphs);

		// THE COMPILER'S OWN MESSAGES ARE TIED TO THEIR NODE IDS; THE ENGINE'S ARE TIED TO THEIR SPAN.
		// Both are listed, because a count with no text cannot be acted on and `T04` asks for each one.
		Lines += DescribeBaseline(Comparison, CompileLog.NumErrors + CompileLog.NumWarnings > 0, bHasErrors);
		if (bHasErrors || bHasWarnings)
		{
			Lines += DescribeCompileMessages(CompileLog, Comparison, /*InMaxMessages=*/6);
		}

		if (CapturedWarnings > 0)
		{
			Lines += FString::Printf(TEXT("\n    the engine logged %d warning(s) during this compile:"),
				CapturedWarnings);
			Lines += Capture.SummariseSince(CompileMark);
		}

		if (CapturedErrors > 0)
		{
			Lines += FString::Printf(TEXT("\n    the engine logged %d error(s) during this compile:"),
				CapturedErrors);
			Lines += Capture.SummariseErrorsSince(CompileErrorMark);
		}
	}

	Result += FString::Printf(TEXT(": %d clean, %d with warnings, %d with errors"),
		CleanCount, WarningCount, ErrorCount);
	if (RefusedCount > 0)
	{
		Result += FString::Printf(TEXT(", %d refused"), RefusedCount);
	}

	// P4: a result opens with either `unchanged` and the reason, or a summary of
	// what changed. A compile that refused everything changed nothing, so it must
	// not announce a change. A compile does not alter the asset's meaning, so the
	// honest opening is the outcome rather than the bare word "changed".
	const int32 CompiledCount = CleanCount + WarningCount + ErrorCount;
	if (CompiledCount == 0)
	{
		Result = FString::Printf(
			TEXT("unchanged: nothing was compiled, %d asset(s) refused"), RefusedCount);
	}
	else
	{
		Result = FString::Printf(TEXT("changed: compiled %d of %d asset(s)"),
			CompiledCount, Parts.Num());
	}

	Result += FString::Printf(TEXT("\n%d clean, %d with warnings, %d with errors"),
		CleanCount, WarningCount, ErrorCount);
	if (RefusedCount > 0)
	{
		Result += FString::Printf(TEXT(", %d refused"), RefusedCount);
	}

	Result += Lines;

	if (Capture.WarningCount() > 0)
	{
		// Counted, not pasted, so P6 holds while the caller still learns a
		// warning was raised.
		Result += FString::Printf(TEXT("\nengine warnings raised during compile: %d"),
			Capture.WarningCount());
	}

	// THE ERRORS GET A LINE OF THEIR OWN, AND THEY HAVE TO: a compile that logged an engine error and no
	// compiler message has no other place to say so, and `T04` requires that it never reads as clean.
	if (Capture.ErrorCount() > 0)
	{
		Result += FString::Printf(TEXT("\nengine errors raised during compile: %d"),
			Capture.ErrorCount());
	}

	if (Capture.EnsureCount() > 0)
	{
		Result += FString::Printf(TEXT("\nengine ensures fired during compile: %d"), Capture.EnsureCount());
	}

	Result += Errors;

	if (CompiledCount == 0)
	{
		// The first refusal gives the code: every entry of Errors starts with `error:`.
		return TurboMCPRefuse(TurboMCPRefusal::FromToolAnswer(Errors.Mid(1), false), Result);
	}
	return Result;
}

// Both save tools share result handling and retry the same serialization path.
static FString SaveTurboMCPAssets(const FString& Assets, bool bWithoutThumbnail)
{
	const TArray<FString> Parts = FTurboMCPAssetResolver::SplitList(Assets);
	if (Parts.Num() == 0)
	{
		return TEXT("error: no asset given. Pass one or more assets separated by commas or pipes.");
	}
	if (Parts.Num() > MaxAssetsPerCall)
	{
		return FString::Printf(
			TEXT("error: %d assets given, and one call handles at most %d. Split the list."),
			Parts.Num(), MaxAssetsPerCall);
	}

	// D-34: refuse while play or simulate runs, with the reason.
	const FString Refusal = WriteRefusalReason();
	if (!Refusal.IsEmpty())
	{
		return TurboMCPRefuse(TurboMCPRefusal::FromRefusalText(Refusal), FString::Printf(TEXT("unchanged: %s."), *Refusal));
	}
	if (TurboMCPTransactionGuard::IsForeignTransactionActive())
	{
		return TEXT("error: save refused while an editor transaction is active. ")
			TEXT("Finish the batch and verify its outcome, then save separately. Nothing was saved.");
	}


    // Report checkout separately from persistence. Providers may not support
    // locking, and a checkout result alone proves neither a write nor a lock.
	// A refused target gets no checkout. An unloaded target is refused here only when the registry knows its class.
	TArray<FString> CheckoutParts = Parts;
	CheckoutParts.RemoveAll([bWithoutThumbnail](const FString& Part)
	{
		FTurboMCPAssetResolver::FResolved Target;
		ETurboMCPRefusal Code = ETurboMCPRefusal::None;
		return FTurboMCPAssetResolver::Resolve(Part, Target).IsEmpty()
			&& !SaveTargetRefusal(Target, FindObject<UObject>(nullptr, *Target.ObjectPath), bWithoutThumbnail, Code).IsEmpty();
	});
	const FTurboMCPWriteCheckoutPlan CheckoutPlan = FTurboMCPSourceControlWrite::Plan(CheckoutParts);
	const FString CheckoutReport = FTurboMCPSourceControlWrite::EnsureCheckedOut(CheckoutPlan,
		bWithoutThumbnail ? TEXT("EditTurboMCPSaveWithoutThumbnail") : TEXT("EditTurboMCPSave"));

	// Warnings raised during the saves are counted and attributed, never pasted.
	FTurboMCPLogCapture Capture;

	FString Result = FString::Printf(TEXT("saving %d asset(s)"), Parts.Num());

	int32 SavedCount = 0;
	int32 FailedCount = 0;
	// An asset refused before its write is not a failed save: its file is known to be unchanged.
	int32 RefusedCount = 0;
	ETurboMCPRefusal FirstRefusal = ETurboMCPRefusal::None;
	FString Lines;
	FString Errors;
	auto Refuse = [&RefusedCount, &FirstRefusal, &Errors](ETurboMCPRefusal Code, const FString& Line)
	{
		Errors += TEXT("\n") + Line;
		FirstRefusal = FirstRefusal == ETurboMCPRefusal::None ? Code : FirstRefusal;
		++RefusedCount;
	};

	// The default save error device is GError on Unreal 5.8. On Windows, any message to GError stops
	// the editor, so a failed save validation would lose all unsaved work (issue #60). This device
	// keeps the engine messages, and the tool returns them as its save error.
	FStringOutputDevice SaveErrors;
	SaveErrors.SetAutoEmitLineTerminator(true);

	for (const FString& Part : Parts)
	{
		FTurboMCPAssetResolver::FResolved Resolved;
		const FString ResolveError = FTurboMCPAssetResolver::Resolve(Part, Resolved);
		if (!ResolveError.IsEmpty())
		{
			Refuse(TurboMCPRefusal::FromToolAnswer(ResolveError, false), ResolveError);
			continue;
		}

		// Explicit save requests also write packages whose dirty flag is clear.
        // Native pin setters can change memory without setting that flag.

		const int32 MarkBeforeSave = Capture.Mark();

		// The asset object is needed for the save call, so it is loaded when it
		// is not already in memory. Asset loading may run engine load callbacks.
		UObject* AssetObject = FindObject<UObject>(nullptr, *Resolved.ObjectPath);
		ETurboMCPRefusal TargetRefusal = ETurboMCPRefusal::None;
		FString TargetReason = SaveTargetRefusal(Resolved, AssetObject, bWithoutThumbnail, TargetRefusal);
		if (AssetObject == nullptr && TargetReason.IsEmpty())
		{
			AssetObject = LoadObject<UObject>(nullptr, *Resolved.ObjectPath);
			if (AssetObject == nullptr)
			{
				Refuse(ETurboMCPRefusal::NotFound, FString::Printf(
					TEXT("error: %s could not be loaded for saving."), *Resolved.ObjectPath));
				continue;
			}
			TargetReason = SaveTargetRefusal(Resolved, AssetObject, bWithoutThumbnail, TargetRefusal);
		}
		if (!TargetReason.IsEmpty())
		{
			Refuse(TargetRefusal, FString::Printf(TEXT("error: %s was not saved: %s The save was not attempted, so no file changed."),
				*Resolved.ObjectPath, *TargetReason));
			continue;
		}

        // Resolve the owning package after loading the requested asset. Registry
        // resolution alone does not make an unloaded package available in memory.
        UPackage* Package = AssetObject->GetOutermost();
        if (!Package || Package->GetName() != Resolved.PackagePath)
        {
            Refuse(ETurboMCPRefusal::InvalidArgument, FString::Printf(
                TEXT("error: %s resolved to an unexpected package; save not attempted."), *Resolved.ObjectPath));
            continue;
        }

        // A read-only package file makes the engine write fail late, in its final file move, which
        // stopped the editor (issue #66). Refuse before the save starts: the file and the dirty
        // state then stay as they are. This test runs after the checkout above, so a successful
        // checkout has already made the file writable.
        FString ExistingPackageFile;
        if (FPackageName::DoesPackageExist(Package->GetName(), &ExistingPackageFile)
            && IFileManager::Get().IsReadOnly(*ExistingPackageFile))
        {
            Refuse(ETurboMCPRefusal::ReadOnlyFile, FString::Printf(
                TEXT("error: %s was not saved: its package file %s is read-only. ")
                TEXT("The save was not attempted, so the file is unchanged. ")
                TEXT("Check out the asset with EditTurboMCPVcsCheckout, then save again. ")
                TEXT("For a file outside source control, clear its read-only attribute."),
                *Resolved.ObjectPath, *FPaths::ConvertRelativePathToFull(ExistingPackageFile)));
            continue;
        }

        // Widget thumbnail rendering runs design-time Blueprint code inside the MCP
        // exception handler. Its script errors can hide a successful save result.
        // Use direct package serialization for widgets on both save entry points.
        const bool bSkipThumbnail = bWithoutThumbnail || Cast<UWidgetBlueprint>(AssetObject) != nullptr;
        FString WithoutThumbnailFileName;
        if (bSkipThumbnail)
        {
            const FString SavePackageName = Package->GetName();
            if (SavePackageName.StartsWith(TEXT("/Game/")))
            {
                WithoutThumbnailFileName = FPaths::ConvertRelativePathToFull(FPaths::Combine(
                    FPaths::ProjectContentDir(), SavePackageName.RightChop(6) + FPackageName::GetAssetPackageExtension()));
            }
            else
            {
                if (!FPackageName::TryConvertLongPackageNameToFilename(SavePackageName, WithoutThumbnailFileName,
                    FPackageName::GetAssetPackageExtension()))
                {
                    Refuse(ETurboMCPRefusal::UnsupportedKind, FString::Printf(
                        TEXT("error: cannot resolve mounted filename for %s; save not attempted"), *SavePackageName));
                    continue;
                }
                WithoutThumbnailFileName = FPaths::ConvertRelativePathToFull(WithoutThumbnailFileName);
            }
        }

		// The engine adds a new file to source control only in its editor save, which the direct save below skips.
		// The check needs the state before the write, because it accepts only a file that does not exist yet.
		const bool bMarkForAdd = bSkipThumbnail && GEditor != nullptr
			&& GEditor->IsPackageValidForAutoAdding(Package, WithoutThumbnailFileName);

		// The save of a level also writes its changed external packages.
		TArray<FString> OtherPackages;
		const FDelegateHandle PackageSaved = UPackage::PackageSavedWithContextEvent.AddLambda(
			[&OtherPackages, Package](const FString&, UPackage* Written, FObjectPostSaveContext)
			{
				if (Written != nullptr && Written != Package)
				{
					OtherPackages.AddUnique(Written->GetName());
				}
			});
		ON_SCOPE_EXIT { UPackage::PackageSavedWithContextEvent.Remove(PackageSaved); };

		bool bSaved = false;
		if (AssetObject != nullptr)
		{
			// *** THE MECHANISM IS CHOSEN ONCE AND USED BY BOTH ATTEMPTS, INCLUDING THE RETRY BELOW. ***
			auto SaveOnce = [&]() -> bool
			{
				if (!bSkipThumbnail)
				{
					// Save each explicit target even when its dirty flag is clear.
					return UEditorAssetLibrary::SaveLoadedAsset(AssetObject, /*bOnlyIfIsDirty=*/false);
				}

				// The serialized top-level asset must carry the requested flags.
				AssetObject->SetFlags(RF_Public | RF_Standalone);
				FSavePackageArgs SaveArgs;
				SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
				// Keep save diagnostics enabled and avoid a progress dialog.
				SaveArgs.bSlowTask = false;
				// Only the messages of the last attempt are reported, so a retry does not repeat them.
				SaveErrors.Reset();
				SaveArgs.Error = &SaveErrors;
				return UPackage::SavePackage(Package, AssetObject, *WithoutThumbnailFileName, SaveArgs);
			};
			bSaved = SaveOnce();

			// A failed return is not proof of a write, even if the dirty flag cleared.
			if (!bSaved || Package->IsDirty())
			{
				// Retry once, which the spec asks for, in case the first attempt lost a race with a
				// background writer. THE SAME MECHANISM: a retry that quietly went back to the thumbnail
				// path would defeat the tool the caller chose.
				bSaved = SaveOnce();
			}
		}

		const bool bStillDirty = Package->IsDirty();

		const int32 WarningsHere = Capture.WarningCountSince(MarkBeforeSave);

		if (bSaved && !bStillDirty)
		{
			// Report the save API outcome plus dirty state; this is not reload verification.
			Lines += FString::Printf(TEXT("\n%s  package write: saved"), *Resolved.ObjectPath);
			++SavedCount;
			Lines += bSkipThumbnail
				? TEXT("\n    thumbnail drawing: skipped; package save callbacks still run")
				: TEXT("\n    save path: editor asset save; thumbnail and save callbacks may run");
			if (bMarkForAdd)
			{
				GEditor->AddDeferredMarkForAddFiles(MakeArrayView(&WithoutThumbnailFileName, 1));
				GEditor->RunDeferredMarkForAddFiles();
				Lines += TEXT("\n    source control: an add of the new file was requested");
			}
		}
		else
		{
			// Name the engine's own outcome when it was a refusal rather than a
			// failure, because "you declined" and "it failed" need different
			// fixes. This is a statement about the call, not log text.
			const TCHAR* CallOutcome = bSaved
				? TEXT("the save reported success but the asset is still marked unsaved")
				: TEXT("the save reported failure");

			Errors += FString::Printf(
				TEXT("\nerror: %s has no confirmed successful save. %s. ")
				TEXT("Disk outcome is unconfirmed; do not assume nothing was written.%s"),
				*Resolved.ObjectPath,
				CallOutcome,
				*Capture.SummariseSince(MarkBeforeSave, /*InMax=*/1));
			// The direct save sends its reasons to SaveErrors, not to the log, so the capture above
			// cannot see them. The editor asset save keeps its own device, so the buffer is not read.
			if (bSkipThumbnail && !SaveErrors.IsEmpty())
			{
				// A bound keeps a long reference chain from filling the result.
				constexpr int32 MaxSaveErrorChars = 600;
				FString Reason = SaveErrors.TrimEnd().Replace(LINE_TERMINATOR, TEXT("; "));
				if (Reason.Len() > MaxSaveErrorChars)
				{
					Reason.LeftInline(MaxSaveErrorChars);
					Reason += TEXT("...");
				}
				Errors += TEXT("\n    engine save message: ") + Reason;
			}
            ++FailedCount;
        }

		if (!OtherPackages.IsEmpty())
		{
			constexpr int32 MaxOtherPackages = 20;
			OtherPackages.Sort();
			const int32 Shown = FMath::Min(OtherPackages.Num(), MaxOtherPackages);
			Lines += FString::Printf(TEXT("\n    the save of %s also wrote %d other package(s): %s"), *Resolved.ObjectPath,
				OtherPackages.Num(), *FString::Join(MakeArrayView(OtherPackages.GetData(), Shown), TEXT(", ")));
			if (OtherPackages.Num() > Shown)
			{
				Lines += FString::Printf(TEXT(" and %d more"), OtherPackages.Num() - Shown);
			}
		}

		if (WarningsHere > 0)
		{
			// P6: the count and the owning asset, never the log text.
			Lines += FString::Printf(TEXT("\n    %d engine warning(s) raised by this save"),
				WarningsHere);
			Lines += Capture.SummariseSince(MarkBeforeSave);
		}
	}

	// Summarize confirmed writes separately from failed or unknown outcomes.
	// A failed save can still have changed the file; never imply rollback.
	if (SavedCount == 0 && FailedCount == 0)
	{
		// Every asset was refused before its write, so no file changed.
		Result = FString::Printf(TEXT("unchanged: nothing was saved, %d asset(s) refused before the write"),
			RefusedCount);
	}
	else if (SavedCount == 0)
	{
		Result = FString::Printf(TEXT("unconfirmed: no successful saves confirmed, %d failed; disk may have changed"), FailedCount);
	}
	else
	{
		Result = FString::Printf(TEXT("changed: saved %d of %d asset(s)"),
			SavedCount, Parts.Num());
	}

	// Before the details: a binary asset cannot be merged, so the user must see this before more work.
	Result += FTurboMCPSourceControlWrite::OutOfDateWarning(CheckoutPlan);
	Result += FString::Printf(TEXT("\n%d saved, %d failed"),
		SavedCount, FailedCount);
	if (RefusedCount > 0)
	{
		Result += FString::Printf(TEXT(", %d refused"), RefusedCount);
	}
	Result += Lines;
	Result += Errors;

	if (Capture.ErrorCount() > 0)
	{
		Result += FString::Printf(TEXT("\nengine errors raised during save: %d"),
			Capture.ErrorCount());
	}

	// Keep source-control details separate from the persistence result.
	Result += TEXT("\n\n");
	Result += CheckoutReport;

	if (SavedCount == 0 && FailedCount == 0)
	{
		return TurboMCPRefuse(FirstRefusal, Result);
	}
	if (SavedCount == 0)
	{
		// No write is confirmed, but a failed save can still have changed the file.
		return TurboMCPFail(ETurboMCPRefusal::VerifyFailed, Result, ETurboMCPResultRollback::NotSupported);
	}
	return Result;
}

FString UTurboMCPEditToolset::EditTurboMCPSave(const FString& Assets)
{
	const FString Report = SaveTurboMCPAssets(Assets, /*bWithoutThumbnail=*/false);
    CaptureTurboMCPSaveOutcome(Report);
    return Report;
}

FString UTurboMCPEditToolset::EditTurboMCPSaveWithoutThumbnail(const FString& Assets)
{
	const FString Report = SaveTurboMCPAssets(Assets, /*bWithoutThumbnail=*/true);
    CaptureTurboMCPSaveOutcome(Report);
    return Report;
}
