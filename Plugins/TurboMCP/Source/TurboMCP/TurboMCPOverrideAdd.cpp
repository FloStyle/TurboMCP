// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPOverrideAdd.h"

#include "BlueprintEditorLibrary.h"
#include "Containers/UnrealString.h"
#include "EdGraph/EdGraph.h"
#include "Engine/Blueprint.h"
#include "K2Node_Event.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "UObject/Class.h"
#include "UObject/Object.h"
#include "UObject/UObjectGlobals.h"

#include "TurboMCPAssetResolver.h"
#include "TurboMCPChildNames.h"
#include "TurboMCPResult.h"
#include "TurboMCPDescribe.h"
#include "TurboMCPNodeId.h"
#include "TurboMCPTransactionGuard.h"
#include "TurboMCPRollback.h"
#include "TurboMCPSourceSnapshot.h"
#include "ScopedTransaction.h"
#include "Editor.h"

namespace
{
	/** Compare the reflected name with user input, ignoring case. */
	bool NameMatches(const FName& InA, const FString& InB)
	{
		return InA.ToString().Equals(InB, ESearchCase::IgnoreCase);
	}

	/** The graph that already holds an override of this name, or null. */
	UEdGraph* FindExistingGraph(UBlueprint* InBlueprint, const FName InName)
	{
		for (UEdGraph* Graph : InBlueprint->FunctionGraphs)
		{
			if (Graph != nullptr && NameMatches(Graph->GetFName(), InName.ToString()))
			{
				return Graph;
			}
		}
		for (UEdGraph* Graph : InBlueprint->UbergraphPages)
		{
			if (Graph == nullptr)
			{
				continue;
			}
			// An event override lives as a node in the ubergraph rather than a graph of its
			// own, so the node is what is looked for.
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				if (UK2Node_Event* Event = Cast<UK2Node_Event>(Node))
				{
					if (NameMatches(Event->GetFunctionName(), InName.ToString()))
					{
						return Graph;
					}
				}
			}
		}
		return nullptr;
	}
}

bool FTurboMCPOverrideAdd::Plan(const FString& InAsset, const FString& InFunction,
	FPlan& OutPlan, FString& OutError)
{
	OutError.Empty();

	OutPlan.Asset = InAsset.TrimStartAndEnd();
	OutPlan.Wanted = InFunction.TrimStartAndEnd();

	if (OutPlan.Asset.IsEmpty())
	{
		OutError = TEXT("no asset given. Pass a Blueprint in any path form, for example ")
			TEXT("BP_NodeTest.");
		return false;
	}
	if (OutPlan.Wanted.IsEmpty())
	{
		OutError = TEXT("no function or event given. Pass a name from ReadTurboMCPOverrides, which ")
			TEXT("lists what this Blueprint can override.");
		return false;
	}

	FTurboMCPAssetResolver::FResolved Resolved;
	const FString ResolveError = FTurboMCPAssetResolver::Resolve(OutPlan.Asset, Resolved);
	if (!ResolveError.IsEmpty())
	{
		OutError = ResolveError;
		return false;
	}

	UBlueprint* Blueprint = Cast<UBlueprint>(LoadObject<UObject>(nullptr, *Resolved.ObjectPath));
	if (Blueprint == nullptr)
	{
		OutError = FString::Printf(
			TEXT("%s is not a Blueprint, so it cannot override anything."),
			*Resolved.ObjectPath);
		return false;
	}
	// The engine lists the parent functions of a macro library too, and stops the editor when one gets a graph.
	if (!FBlueprintEditorUtils::DoesSupportOverridingFunctions(Blueprint))
	{
		OutError = FString::Printf(
			TEXT("%s is a macro library, a function library or an interface, which does not support overrides. Add the override to a Blueprint class."),
			*Resolved.ObjectPath);
		return false;
	}

	// THE OVERRIDABLE LIST IS THE EDITOR'S OWN, from ListEvents and ListFunctions, so a name
	// accepted here is a name the editor accepts. A hand-rolled filter missed interfaces
	// implemented natively in C++ the first time this project tried it.
	bool bFound = false;
	for (const FBlueprintFunctionInfo& Info : UBlueprintEditorLibrary::ListEvents(Blueprint))
	{
		if (NameMatches(Info.Name, OutPlan.Wanted))
		{
			OutPlan.bIsEvent = true;
			OutPlan.ResolvedName = Info.Name;
			bFound = true;
			break;
		}
	}

	if (!bFound)
	{
		for (const FBlueprintFunctionInfo& Info : UBlueprintEditorLibrary::ListFunctions(Blueprint))
		{
			if (NameMatches(Info.Name, OutPlan.Wanted))
			{
				OutPlan.bIsEvent = false;
				OutPlan.ResolvedName = Info.Name;
				bFound = true;
				break;
			}
		}
	}

	if (!bFound)
	{
		// The real names are listed, so a caller corrects itself in one step (`P7`). BOTH
		// lists are printed, because a caller that guessed wrong does not know which it
		// guessed wrong about.
		TArray<FString> EventNames;
		for (const FBlueprintFunctionInfo& Info : UBlueprintEditorLibrary::ListEvents(Blueprint))
		{
			if (!Info.bIsImplemented)
			{
				EventNames.Add(Info.Name.ToString());
			}
		}
		TArray<FString> FunctionNames;
		for (const FBlueprintFunctionInfo& Info : UBlueprintEditorLibrary::ListFunctions(Blueprint))
		{
			if (!Info.bIsImplemented)
			{
				FunctionNames.Add(Info.Name.ToString());
			}
		}
		EventNames.Sort();
		FunctionNames.Sort();

		OutError = FString::Printf(
			TEXT("'%s' is not something %s can override. Events still available: %s. ")
			TEXT("Functions still available: %s."),
			*OutPlan.Wanted, *Resolved.ObjectPath,
			EventNames.Num() > 0 ? *FString::Join(EventNames, TEXT(", ")) : TEXT("(none)"),
			FunctionNames.Num() > 0 ? *FString::Join(FunctionNames, TEXT(", "))
				: TEXT("(none)"));
		return false;
	}

	// The signature, from the real reflected UFunction rather than rebuilt from pins, and
	// through the shared describer so the text matches what R-OVERRIDES and R-BP-LOAD print.
	const UClass* SignatureClass = nullptr;
	if (const UClass* Parent = Blueprint->ParentClass)
	{
		SignatureClass = Parent;
	}

	UFunction* Signature = nullptr;
	if (OutPlan.bIsEvent)
	{
		// An event's function is on the parent class, or on the Blueprint's own skeleton for
		// a custom event.
		Signature = const_cast<UFunction*>(
			SignatureClass != nullptr
				? SignatureClass->FindFunctionByName(OutPlan.ResolvedName) : nullptr);
		if (Signature == nullptr && Blueprint->SkeletonGeneratedClass != nullptr)
		{
			Signature = const_cast<UFunction*>(
				Blueprint->SkeletonGeneratedClass->FindFunctionByName(OutPlan.ResolvedName));
		}
	}
	else if (SignatureClass != nullptr)
	{
		Signature = const_cast<UFunction*>(
			SignatureClass->FindFunctionByName(OutPlan.ResolvedName));
	}

	OutPlan.Signature = Signature != nullptr
		? FString::Printf(TEXT("%s%s"), *OutPlan.ResolvedName.ToString(),
			*TurboMCPDescribe::FunctionParameters(Signature))
		: FString::Printf(TEXT("%s(?)"), *OutPlan.ResolvedName.ToString());

	// Record existing implementations so preview can explain the unchanged result.
	if (UEdGraph* Existing = FindExistingGraph(Blueprint, OutPlan.ResolvedName))
	{
		OutPlan.AlreadyImplementedIn = Existing->GetName();
	}
	// The engine renames nothing for an event, because an event is a node and not a graph.
	else if (!OutPlan.bIsEvent)
	{
		OutPlan.ChildRefusal = FTurboMCPChildNames::ChangeRefusal(*Blueprint, {OutPlan.ResolvedName}, FTurboMCPChildNames::ECause::Override);
	}

	return true;
}

FString FTurboMCPOverrideAdd::RenderPreview(const FPlan& InPlan)
{
	if (!InPlan.ChildRefusal.IsEmpty())
	{
		return InPlan.ChildRefusal;
	}
	FString Out = FString::Printf(TEXT("preview: override %s in %s"),
		*InPlan.ResolvedName.ToString(), *InPlan.Asset);
	Out += FString::Printf(TEXT("\nkind: %s"), InPlan.bIsEvent ? TEXT("event") : TEXT("function"));
	Out += FString::Printf(TEXT("\nsignature: %s"), *InPlan.Signature);

	if (!InPlan.AlreadyImplementedIn.IsEmpty())
	{
		// Match the unchanged result returned by edit for an existing override.
		Out += FString::Printf(
			TEXT("\nAlready overridden in '%s'. Edit will return unchanged; it will not create a second implementation. Inspect the existing implementation before deciding what to edit."), *InPlan.AlreadyImplementedIn);
	}
	else
	{
		Out += InPlan.bIsEvent
			? TEXT("\nThe edit will create an event node at (0, 0) in the event graph; check its placement afterwards.")
			: TEXT("\nThe edit will create a function graph using the parent signature.");
	}

	Out += TEXT("\n; Preview loads and inspects the Blueprint; it does not create the override, compile or save.");
	Out += TEXT("\n; Edit may regenerate the skeleton and run editor callbacks; it does not perform a full compile or save. One editor undo removes the override.");
	return Out;
}

FString FTurboMCPOverrideAdd::Apply(const FPlan& InPlan)
{
	if (!IsInGameThread() || !GEditor || TurboMCPTransactionGuard::IsForeignTransactionActive() || GEditor->IsPlaySessionInProgress())
		return TurboMCPRefuse(ETurboMCPRefusal::UnsafeScope, TEXT("unchanged: override creation requires an idle editor outside PIE and active transactions"));
	FTurboMCPAssetResolver::FResolved Resolved;
	const FString ResolveError = FTurboMCPAssetResolver::Resolve(InPlan.Asset, Resolved);
	if (!ResolveError.IsEmpty())
	{
		return ResolveError;
	}

	UBlueprint* Blueprint = Cast<UBlueprint>(LoadObject<UObject>(nullptr, *Resolved.ObjectPath));
	if (Blueprint == nullptr)
	{
		return FString::Printf(
			TEXT("error: %s is not a Blueprint."), *Resolved.ObjectPath);
	}

	// Recheck after planning before asking the editor to create an override.
	if (UEdGraph* Existing = FindExistingGraph(Blueprint, InPlan.ResolvedName))
	{
		return TurboMCPRefuse(ETurboMCPRefusal::InvalidArgument, FString::Printf(
			TEXT("unchanged: %s is already overridden in '%s', so nothing was created. ")
			TEXT("Inspect the existing implementation before deciding what to edit."),
			*InPlan.ResolvedName.ToString(), *Existing->GetName()));
	}
	if (!InPlan.ChildRefusal.IsEmpty())
	{
		return InPlan.ChildRefusal;
	}

	const FTurboMCPSourceSnapshot Snapshot(Blueprint);
	// The engine opens its own transaction, which has no TurboMCP context. The outer one makes one step that AssetUndo accepts.
	const FScopedTransaction Transaction(TurboMCPTransactionGuard::TransactionContext, NSLOCTEXT("TurboMCP", "AddOverride", "TurboMCP add override"), nullptr);
	Blueprint->Modify();
	FString Created;
	FString Kind;

	if (InPlan.bIsEvent)
	{
		// Creation uses the fixed origin; placement is not collision-aware.
		UK2Node_Event* Node = UBlueprintEditorLibrary::AddEventOverride(
			Blueprint, InPlan.ResolvedName, FIntPoint(0, 0));

		if (Node == nullptr)
		{
			return Snapshot.FailureAnswer(ETurboMCPRefusal::EngineError, FString::Printf(TEXT("the editor returned no event node for '%s'."),
				*InPlan.ResolvedName.ToString()), FTurboMCPRollback::EndAndUndo());
		}

		Kind = TEXT("event");
		Created = FString::Printf(TEXT("%s; graph=%s; position=(%d,%d)"),
			*TurboMCPNodeId::MakeForNode(Node,true), *Node->GetGraph()->GetName(), Node->NodePosX, Node->NodePosY);
	}
	else
	{
		UEdGraph* Graph = UBlueprintEditorLibrary::AddFunctionOverride(
			Blueprint, InPlan.ResolvedName);

		if (Graph == nullptr)
		{
			return Snapshot.FailureAnswer(ETurboMCPRefusal::EngineError, FString::Printf(TEXT("the editor returned no function graph for '%s'."),
				*InPlan.ResolvedName.ToString()), FTurboMCPRollback::EndAndUndo());
		}

		Kind = TEXT("function");
		Created = FString::Printf(TEXT("graph '%s'"), *Graph->GetName());
	}

	FString Failure;
	if (FTurboMCPSourceSnapshot::TakeTestFailure(Failure))
		return Snapshot.FailureAnswer(ETurboMCPRefusal::VerifyFailed, Failure, FTurboMCPRollback::EndAndUndo());

	// Verify registration through the editor list independently of the creation return value.
	bool bNowImplemented = false;
	const TArray<FBlueprintFunctionInfo>& List = InPlan.bIsEvent
		? UBlueprintEditorLibrary::ListEvents(Blueprint)
		: UBlueprintEditorLibrary::ListFunctions(Blueprint);
	for (const FBlueprintFunctionInfo& Info : List)
	{
		if (Info.Name == InPlan.ResolvedName)
		{
			bNowImplemented = Info.bIsImplemented;
			break;
		}
	}

	FString Out = FString::Printf(TEXT("changed: overrode %s '%s' in %s"),
		*Kind, *InPlan.ResolvedName.ToString(), *Resolved.ObjectPath);
	Out += FString::Printf(TEXT("\ncreated: %s"), *Created);
	Out += FString::Printf(TEXT("\nsignature: %s"), *InPlan.Signature);
	Out += FString::Printf(TEXT("\nthe editor now reports it as implemented: %s"),
		bNowImplemented ? TEXT("yes") : TEXT("NO"));

	if (!bNowImplemented)
	{
		// The engine's call returned a graph but the Blueprint does not report the function as
		// implemented. Saying so is the difference between a result a caller can trust and one
		// that only looks like success.
		Out += TEXT("\n; the override was created but the editor does not list it as ")
			TEXT("implemented yet. It may need a compile, using EditTurboMCPCompile; creation alone does not prove compilation succeeds.");
	}

	Out += TEXT("\nThe override has no user-authored body. Connect the intended behavior, inspect parent-call requirements, and tidy the affected nodes before compiling. Creation does not prove runtime behavior.");
	Out += TEXT("\n; The change is in memory and is not saved. One editor undo removes the override. Review it, then use EditTurboMCPCompile and EditTurboMCPSave as needed.");
	if (!InPlan.bIsEvent)
	{
		Out += FTurboMCPChildNames::Limit();
	}

	return Out;
}
