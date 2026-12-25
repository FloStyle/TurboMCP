// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPGraphDead.h"
#include "TurboMCPTransactionGuard.h"
#include "TurboMCPResult.h"

#include "Containers/Set.h"
#include "Containers/UnrealString.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphNode_Comment.h"
#include "Engine/Blueprint.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_Event.h"
#include "K2Node_FunctionResult.h"
#include "K2Node_Knot.h"
#include "K2Node_Timeline.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "UObject/Class.h"
#include "UObject/Object.h"
#include "UObject/UObjectGlobals.h"

#include "TurboMCPAssetResolver.h"
#include "TurboMCPBlueprintRead.h"
#include "TurboMCPGraphReachability.h"
#include "TurboMCPNodeId.h"
#include "TurboMCPRollback.h"

namespace
{
	FString KeyOf(const UEdGraphNode* InNode)
	{
		return InNode != nullptr ? TurboMCPNodeId::MakeKey(InNode->NodeGuid) : FString();
	}

	/**
	 * The reason why this node keeps its group, or an empty string.
	 *
	 * An entry node is never here, because the reachability walk starts from it.
	 */
	FString ProtectionOf(const UEdGraphNode* InNode)
	{
		if (const UK2Node_FunctionResult* Result = Cast<UK2Node_FunctionResult>(InNode))
		{
			for (const UEdGraphPin* Pin : Result->Pins)
			{
				// The node stores the outputs of the function, so its removal changes the signature.
				if (Pin != nullptr && Pin->Direction == EGPD_Input && Pin->PinType.PinCategory != UEdGraphSchema_K2::PC_Exec)
				{
					return FString::Printf(TEXT("%s is a Return node of a function with outputs"), *KeyOf(InNode));
				}
			}
		}
		if (!InNode->CanUserDeleteNode())
		{
			return FString::Printf(TEXT("the editor does not allow the deletion of %s (%s)"),
				*KeyOf(InNode), *InNode->GetClass()->GetName());
		}
		for (const UEdGraphPin* Pin : InNode->Pins)
		{
			if (Pin == nullptr) { continue; }
			for (const UEdGraphPin* Linked : Pin->LinkedTo)
			{
				const UEdGraphNode* Other = Linked != nullptr ? Linked->GetOwningNode() : nullptr;
				if (Other != nullptr && Other->IsA<UK2Node_Timeline>())
				{
					return FString::Printf(TEXT("%s is linked to the Timeline %s"), *KeyOf(InNode), *KeyOf(Other));
				}
			}
		}
		return FString();
	}

	/** Adds each live data input that reads InNode. A reroute is a wire, so the walk continues to its consumers. */
	void AddLiveInputs(const UEdGraphNode* InNode, const TSet<const UEdGraphNode*>& InReachable, TArray<FString>& OutInputs)
	{
		TArray<const UEdGraphNode*> Pending{ InNode };
		TSet<const UEdGraphNode*> Seen{ InNode };
		while (!Pending.IsEmpty())
		{
			for (const UEdGraphPin* Pin : Pending.Pop()->Pins)
			{
				if (Pin == nullptr || Pin->Direction != EGPD_Output || Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec)
				{
					continue;
				}
				for (const UEdGraphPin* Linked : Pin->LinkedTo)
				{
					const UEdGraphNode* Consumer = Linked != nullptr ? Linked->GetOwningNode() : nullptr;
					if (Consumer == nullptr || !InReachable.Contains(Consumer)) { continue; }
					if (!Consumer->IsA<UK2Node_Knot>())
					{
						OutInputs.AddUnique(FString::Printf(TEXT("%s (%s) pin %s"), *KeyOf(Consumer),
							*TurboMCPNodeId::GetNodeTitle(Consumer), *Linked->PinName.ToString()));
					}
					else if (!Seen.Contains(Consumer))
					{
						Seen.Add(Consumer);
						Pending.Add(Consumer);
					}
				}
			}
		}
	}

	/** The variable a node writes, or an empty name. */
	FName WriteOf(const UEdGraphNode* InNode)
	{
		if (const UK2Node_VariableSet* Set = Cast<UK2Node_VariableSet>(InNode))
		{
			return Set->GetVarName();
		}
		return NAME_None;
	}

	/** The variable a node reads, or an empty name. */
	FName ReadOf(const UEdGraphNode* InNode)
	{
		if (const UK2Node_VariableGet* Get = Cast<UK2Node_VariableGet>(InNode))
		{
			return Get->GetVarName();
		}
		return NAME_None;
	}

	/** The function a node calls, or an empty name. */
	FName CallOf(const UEdGraphNode* InNode)
	{
		if (const UK2Node_CallFunction* Call = Cast<UK2Node_CallFunction>(InNode))
		{
			return Call->GetFunctionName();
		}
		return NAME_None;
	}

    // Group disconnected nodes by wires. Comments are documentation, not dead
    // code: exclude them here rather than pretending they are reachable.
	void CollectUnreachableGroups(UEdGraph* InGraph, const TSet<const UEdGraphNode*>& InReachable,
		TArray<TArray<UEdGraphNode*>>& OutGroups)
	{
		TSet<const UEdGraphNode*> Seen;
		for (UEdGraphNode* Seed : InGraph->Nodes)
		{
			if (Seed == nullptr || InReachable.Contains(Seed) || Seen.Contains(Seed))
			{
				continue;
			}

			// A comment is not dead code, so it neither forms a group nor seeds one.
			if (Seed->IsA<UEdGraphNode_Comment>())
			{
				Seen.Add(Seed);
				continue;
			}

			TArray<UEdGraphNode*> Group;
			TArray<UEdGraphNode*> Stack;
			Stack.Add(Seed);
			Seen.Add(Seed);

			while (Stack.Num() > 0)
			{
				UEdGraphNode* Node = Stack.Pop();
				Group.Add(Node);
				for (UEdGraphPin* Pin : Node->Pins)
				{
					if (Pin == nullptr)
					{
						continue;
					}
					for (UEdGraphPin* Linked : Pin->LinkedTo)
					{
						if (Linked == nullptr)
						{
							continue;
						}
						UEdGraphNode* Next = Linked->GetOwningNode();
						if (Next != nullptr && !InReachable.Contains(Next)
							&& !Seen.Contains(Next))
						{
							Seen.Add(Next);
							Stack.Add(Next);
						}
					}
				}
			}

			OutGroups.Add(MoveTemp(Group));
		}
	}

	/** Every variable and every called function that live code uses, in all graphs of the Blueprint. */
	void CollectLiveUse(const UBlueprint& InBlueprint, const UEdGraph& InThisGraph,
		const TSet<const UEdGraphNode*>& InReachableThisGraph, TSet<FName>& OutVariables, TSet<FName>& OutCalls)
	{
		TArray<UEdGraph*> Graphs;
		FTurboMCPBlueprintRead::CollectGraphs(&InBlueprint, Graphs);
		TSet<const UEdGraphNode*> Reachable;
		for (const UEdGraph* Graph : Graphs)
		{
			if (Graph != &InThisGraph)
			{
				// A graph that the walk cannot examine counts as live in full.
				TurboMCPGraphReachability::MarkReachable(Graph, Reachable);
			}
			for (const UEdGraphNode* Node : Graph == &InThisGraph ? InReachableThisGraph : Reachable)
			{
				// Conservatively retain writes to any variable used by reachable code,
				// including another writer; this does not prove execution order.
				const FName Read = ReadOf(Node);
				if (!Read.IsNone()) { OutVariables.Add(Read); }
				const FName Write = WriteOf(Node);
				if (!Write.IsNone()) { OutVariables.Add(Write); }
				const FName Call = CallOf(Node);
				if (!Call.IsNone()) { OutCalls.Add(Call); }
			}
		}
	}
}

bool FTurboMCPGraphDead::Plan(const FString& InAsset, const FString& InGraphName,
	FPlan& OutPlan, FString& OutError)
{
	OutError.Empty();
	OutPlan = FPlan();
	const FString Asset = InAsset.TrimStartAndEnd();
	const FString GraphName = InGraphName.TrimStartAndEnd();

	if (Asset.IsEmpty())
	{
		OutError = TEXT("no asset given. Pass a Blueprint in any path form, for example ")
			TEXT("BP_NodeTest.");
		return false;
	}

	FTurboMCPAssetResolver::FResolved Resolved;
	const FString ResolveError = FTurboMCPAssetResolver::Resolve(Asset, Resolved);
	if (!ResolveError.IsEmpty())
	{
		OutError = ResolveError;
		return false;
	}

	UBlueprint* Blueprint = Cast<UBlueprint>(LoadObject<UObject>(nullptr, *Resolved.ObjectPath));
	if (Blueprint == nullptr)
	{
		OutError = FString::Printf(
			TEXT("%s is not a Blueprint; no node analysis was performed."), *Resolved.ObjectPath);
		return false;
	}

	int32 MatchCount = 0;
	UEdGraph* Graph = TurboMCPNodeId::FindGraphByName(Blueprint,
		GraphName.IsEmpty() ? FString(TEXT("EventGraph")) : GraphName, MatchCount);
	if (MatchCount > 1)
	{
		OutError = FString::Printf(TEXT("%d graphs of this Blueprint have the name '%s', so the name does not select one graph."),
			MatchCount, *Graph->GetName());
		return false;
	}
	if (Graph == nullptr)
	{
		TArray<UEdGraph*> Graphs;
		FTurboMCPBlueprintRead::CollectGraphs(Blueprint, Graphs);
		if (Graphs.IsEmpty())
		{
			OutError = TEXT("the Blueprint has no graphs.");
			return false;
		}
		if (!GraphName.IsEmpty())
		{
			TArray<FString> Names;
			for (const UEdGraph* Candidate : Graphs) { Names.Add(Candidate->GetName()); }
			OutError = FString::Printf(
				TEXT("'%s' is not a graph of this Blueprint. Its graphs are: %s"),
				*GraphName, *FString::Join(Names, TEXT(", ")));
			return false;
		}
		Graph = !Blueprint->UbergraphPages.IsEmpty() && Blueprint->UbergraphPages[0] ? Blueprint->UbergraphPages[0].Get()
			: !Blueprint->FunctionGraphs.IsEmpty() && Blueprint->FunctionGraphs[0] ? Blueprint->FunctionGraphs[0].Get()
			: Graphs[0];
	}
	return Plan(*Blueprint, *Graph, OutPlan, OutError);
}

bool FTurboMCPGraphDead::Plan(const UBlueprint& InBlueprint, UEdGraph& InGraph, FPlan& OutPlan, FString& OutError)
{
	OutError.Empty();
	OutPlan = FPlan();
	OutPlan.Asset = InBlueprint.GetPathName();
	OutPlan.GraphName = InGraph.GetName();
	OutPlan.NodeCountBefore = InGraph.Nodes.Num();

	TSet<const UEdGraphNode*> Reachable;
	if (!TurboMCPGraphReachability::MarkReachable(&InGraph, Reachable))
	{
		OutError = FString::Printf(
			TEXT("graph '%s' uses the schema %s. Dead-node analysis supports only event, function and macro graphs, so no node was examined."),
			*OutPlan.GraphName, *GetNameSafe(InGraph.Schema));
		return false;
	}

	TSet<FName> LiveReads;
	TSet<FName> LiveCalls;
	CollectLiveUse(InBlueprint, InGraph, Reachable, LiveReads, LiveCalls);

	TArray<TArray<UEdGraphNode*>> Groups;
	CollectUnreachableGroups(&InGraph, Reachable, Groups);

	for (const TArray<UEdGraphNode*>& GroupNodes : Groups)
	{
		FGroup Group;

		TSet<FName> GroupWrites;
		TSet<FName> GroupCalls;
		TSet<FString> ClassNames;

		for (UEdGraphNode* Node : GroupNodes)
		{
			Group.Keys.Add(KeyOf(Node));
			ClassNames.Add(Node->GetClass()->GetName());

			if (Group.Protection.IsEmpty())
			{
				Group.Protection = ProtectionOf(Node);
			}
			AddLiveInputs(Node, Reachable, Group.LiveInputs);

			const FName Write = WriteOf(Node);
			if (!Write.IsNone())
			{
				GroupWrites.Add(Write);
				Group.Writes.Add(Write.ToString());
			}
			const FName Call = CallOf(Node);
			if (!Call.IsNone())
			{
				GroupCalls.Add(Call);
				Group.Calls.Add(Call.ToString());
			}
		}

		Group.Keys.Sort();
		Group.Classes = ClassNames.Array();
		Group.Classes.Sort();
		Group.Writes.Sort();
		Group.Calls.Sort();

		// `bUnreachable` is true by construction: these groups were collected BECAUSE nothing
		// reached them. It is stored rather than assumed so the report can say it.
		Group.bUnreachable = true;

		// Whose writes are never read, checked against the WHOLE Blueprint's live reads.
		Group.bWritesAreUnread = true;
		for (const FName& Write : GroupWrites)
		{
			if (LiveReads.Contains(Write))
			{
				Group.bWritesAreUnread = false;
				break;
			}
		}

		// Does it repeat live logic? A group that calls something live code also calls, or touches
		// a variable live code touches, is very likely a copy of it — which is what a reader needs
		// to know before agreeing to delete it.
		for (const FName& Call : GroupCalls)
		{
			if (LiveCalls.Contains(Call))
			{
				Group.bRepeatsLiveLogic = true;
				Group.RepeatedItems.Add(FString::Printf(TEXT("calls %s"), *Call.ToString()));
			}
		}
		for (const FName& Write : GroupWrites)
		{
			if (LiveReads.Contains(Write))
			{
				Group.bRepeatsLiveLogic = true;
				Group.RepeatedItems.Add(
					FString::Printf(TEXT("touches %s, which live code uses"), *Write.ToString()));
			}
		}

		Group.Summary = FString::Printf(TEXT("%d node(s): %s"),
			Group.Keys.Num(), *FString::Join(Group.Classes, TEXT(", ")));

		const int32 Index = OutPlan.Groups.Add(MoveTemp(Group));
		const FGroup& Added = OutPlan.Groups[Index];

		// Require recognized behavior as well as disconnection and unused writes.
        // Unknown groups are kept, matching the reason printed by preview.
		if (Added.Protection.IsEmpty() && Added.bWritesAreUnread && Added.bUnreachable
            && (Added.Writes.Num() > 0 || Added.Calls.Num() > 0))
		{
			OutPlan.CandidateIndices.Add(Index);
		}
	}

	return true;
}

FString FTurboMCPGraphDead::RenderPreview(const FPlan& InPlan)
{
	FString Out = FString::Printf(TEXT("preview: dead nodes in %s : %s"),
		*InPlan.Asset, *InPlan.GraphName);
	Out += FString::Printf(TEXT("\n%d node(s) in the graph, %d unreachable group(s)"),
		InPlan.NodeCountBefore, InPlan.Groups.Num());

	if (InPlan.Groups.Num() == 0)
	{
		// `P1`: never return nothing. "Nothing found" with the reason is the answer.
		Out += TEXT("\nNo removal candidates were found by these static checks. This does not prove runtime reachability.");
		return Out;
	}

	for (int32 Index = 0; Index < InPlan.Groups.Num(); ++Index)
	{
		const FGroup& Group = InPlan.Groups[Index];
		const bool bCandidate = InPlan.CandidateIndices.Contains(Index);

		Out += FString::Printf(TEXT("\n\n%s  %s"),
			bCandidate ? TEXT("WOULD REMOVE") : TEXT("would KEEP  "), *Group.Summary);
		Out += FString::Printf(TEXT("\n    nodes: %s"), *FString::Join(Group.Keys, TEXT(", ")));

		if (!Group.Protection.IsEmpty())
		{
			Out += FString::Printf(TEXT("\n    KEPT: %s."), *Group.Protection);
		}
		if (!Group.bWritesAreUnread)
		{
			Out += FString::Printf(
				TEXT("\n    KEPT: it writes %s, which live code reads."),
				*FString::Join(Group.Writes, TEXT(", ")));
		}
		if (Group.Writes.Num() == 0 && Group.Calls.Num() == 0 && Group.Protection.IsEmpty())
		{
			Out += TEXT("\n    Kept: this group has no recognized variable write or function call, so it does not meet the removal heuristic. External dependencies were not ruled out.");
		}
		if (bCandidate && Group.LiveInputs.Num() > 0)
		{
			Out += FString::Printf(TEXT("\n    LIVE INPUTS THAT LOSE THEIR LINK: %s. Each one then uses its pin default."),
				*FString::Join(Group.LiveInputs, TEXT("; ")));
		}

		if (Group.bRepeatsLiveLogic)
		{
			Out += FString::Printf(
				TEXT("\n    REPEATS LIVE LOGIC: %s"),
				*FString::Join(Group.RepeatedItems, TEXT("; ")));
		}
		else
		{
			Out += TEXT("\n    does not repeat live logic.");
		}
	}

	Out += FString::Printf(
		TEXT("\n\nthe edit would remove %d group(s) and leave %d, and would then report the node ")
		TEXT("counts before and after so the change can be checked."),
		InPlan.CandidateIndices.Num(), InPlan.Groups.Num() - InPlan.CandidateIndices.Num());

	if (InPlan.CandidateIndices.Num() == 0)
	{
		Out += TEXT("\nNOTHING WOULD BE REMOVED: every unreachable group is kept for one of the ")
			TEXT("reasons above.");
	}

	return Out;
}

FString FTurboMCPGraphDead::Apply(const FPlan& InPlan)
{
	if (!IsInGameThread() || !GEditor || !GEditor->CanTransact()
		|| TurboMCPTransactionGuard::IsForeignTransactionActive() || GEditor->IsPlaySessionInProgress())
		return TurboMCPRefuse(ETurboMCPRefusal::UnsafeScope, TEXT("unchanged: dead-node removal requires an idle editor outside PIE and active transactions."));

	FTurboMCPAssetResolver::FResolved Resolved;
	const FString ResolveError = FTurboMCPAssetResolver::Resolve(InPlan.Asset, Resolved);
	if (!ResolveError.IsEmpty())
	{
		return ResolveError;
	}

	UBlueprint* Blueprint = Cast<UBlueprint>(LoadObject<UObject>(nullptr, *Resolved.ObjectPath));
	if (Blueprint == nullptr)
	{
		return FString::Printf(TEXT("error: %s is not a Blueprint."), *Resolved.ObjectPath);
	}

	// Keep apply's graph resolution identical to the reader and planning phase:
	// all graph arrays are eligible and names are case-insensitive.
	UEdGraph* Graph = TurboMCPNodeId::FindGraphByName(Blueprint, InPlan.GraphName);
	if (Graph == nullptr)
	{
		return FString::Printf(TEXT("error: graph '%s' is no longer in %s."),
			*InPlan.GraphName, *Resolved.ObjectPath);
	}

	if (InPlan.CandidateIndices.Num() == 0)
	{
		return FString::Printf(
			TEXT("unchanged: %s has %d unreachable group(s) and none meets the removal heuristic, so ")
			TEXT("nothing was deleted. PreviewTurboMCPGraphDead says which reason applies to each."),
			*InPlan.GraphName, InPlan.Groups.Num());
	}

    // Recompute liveness before touching any node. A stale internal plan must not
    // delete nodes that became connected after it was prepared.
    FPlan Current;
    FString Error;
    if (!Plan(InPlan.Asset, InPlan.GraphName, Current, Error))
        return TurboMCPRefuse(ETurboMCPRefusal::StaleState, TEXT("unchanged: could not revalidate removal candidates. ") + Error);
    auto CandidateKeys = [](const FPlan& PlanToRead)
    {
        TArray<FString> Keys;
        for (int32 Index : PlanToRead.CandidateIndices)
            if (PlanToRead.Groups.IsValidIndex(Index)) Keys.Append(PlanToRead.Groups[Index].Keys);
        Keys.Sort();
        return Keys;
    };
    const TArray<FString> Keys = CandidateKeys(InPlan);
    if (Keys != CandidateKeys(Current) || Keys.IsEmpty())
        return TurboMCPRefuse(ETurboMCPRefusal::StaleState, TEXT("unchanged: removal candidates changed. Read and preview the graph again."));
    TArray<UEdGraphNode*> NodesToRemove;
    for (const FString& Key : Keys)
    {
        UEdGraphNode* Match = nullptr;
        for (UEdGraphNode* Node : Graph->Nodes)
        {
            if (!Node || !KeyOf(Node).Equals(Key, ESearchCase::IgnoreCase)) continue;
            if (Match) return TurboMCPRefuse(ETurboMCPRefusal::AmbiguousId, TEXT("unchanged: a node identity is ambiguous. No nodes were removed."));
            Match = Node;
        }
        if (!Match || TurboMCPGraphReachability::IsEntryNode(Match) || !ProtectionOf(Match).IsEmpty() || Cast<UEdGraphNode_Comment>(Match))
            return TurboMCPRefuse(Match ? ETurboMCPRefusal::UnsafeScope : ETurboMCPRefusal::NotFound, TEXT("unchanged: a candidate is missing or protected. No nodes were removed."));
        NodesToRemove.Add(Match);
    }
	const int32 Before = Graph->Nodes.Num();
	TSet<FGuid> Expected;
	Expected.Reserve(Before);
	for (const UEdGraphNode* Node : Graph->Nodes)
	{
		if (Node != nullptr) { Expected.Add(Node->NodeGuid); }
	}
	for (const UEdGraphNode* Node : NodesToRemove) { Expected.Remove(Node->NodeGuid); }

	const FScopedTransaction Transaction(TurboMCPTransactionGuard::TransactionContext, NSLOCTEXT("TurboMCP", "RemoveDeadNodes", "Remove disconnected Blueprint nodes"), nullptr);
	Blueprint->Modify();
	Graph->Modify();
	for (UEdGraphNode* Node : NodesToRemove)
	{
		Node->Modify();
		FBlueprintEditorUtils::RemoveNode(Blueprint, Node, /*bDontRecompile=*/true);
	}
	Graph->MarkPackageDirty();

	// A node callback can add or delete other nodes, so the graph is the evidence, not the loop count.
	TSet<FGuid> Remaining;
	Remaining.Reserve(Graph->Nodes.Num());
	for (const UEdGraphNode* Node : Graph->Nodes)
	{
		if (Node != nullptr) { Remaining.Add(Node->NodeGuid); }
	}
	if (Remaining.Num() != Expected.Num() || !Remaining.Includes(Expected))
	{
		const bool bUndone = FTurboMCPRollback::EndAndUndoActiveTransaction();
		return TurboMCPFail(ETurboMCPRefusal::VerifyFailed, FString::Printf(
			TEXT("partial: the nodes that stay in %s : %s after the removal are not the planned nodes; rollback=%s; restoration=unverified. ")
			TEXT("Inspect the graph before you retry or save; compile=not_run; save=not_requested."),
			*Resolved.ObjectPath, *Graph->GetName(), bUndone ? TEXT("applied") : TEXT("not_confirmed")),
			ETurboMCPResultRollback::Failed);
	}

	FString Out = FString::Printf(TEXT("changed: removed %d node(s) from %s : %s"),
		NodesToRemove.Num(), *Resolved.ObjectPath, *Graph->GetName());
	Out += FString::Printf(TEXT("\nnodes: %d -> %d"), Before, Graph->Nodes.Num());
	TArray<FString> LostInputs;
	for (const int32 Index : Current.CandidateIndices)
	{
		for (const FString& Input : Current.Groups[Index].LiveInputs) { LostInputs.AddUnique(Input); }
	}
	if (LostInputs.Num() > 0)
	{
		Out += FString::Printf(TEXT("\nlive inputs that lost their link and now use their pin default: %s"),
			*FString::Join(LostInputs, TEXT("; ")));
	}

	Out += TEXT("\nChanges are in memory in one undo transaction. No compilation or save was performed. Inspect the graph, compile explicitly, then save if correct. Static reachability does not prove runtime behavior.");
	return Out;
}

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "Kismet/KismetSystemLibrary.h"
#include "EdGraphSchema_K2.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "UObject/Package.h"
#include "Editor/Transactor.h"
#include "Tools/TurboMCPToolsets.h"
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPDeadCleanupTest, "TurboMCP.Graph.DeadCleanup",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPDeadCleanupTest::RunTest(const FString& Parameters)
{
    UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/DeadCleanup_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    UBlueprint* BP = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, TEXT("DeadFixture"),
        BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("TurboMCPDeadTest"));
    if (!TestNotNull(TEXT("Fixture created"), BP)) return false;
    FAssetRegistryModule::AssetCreated(BP);
    ON_SCOPE_EXIT { FAssetRegistryModule::AssetDeleted(BP); BP->ClearFlags(RF_Public | RF_Standalone); BP->MarkAsGarbage(); Package->SetDirtyFlag(false); Package->MarkAsGarbage(); };
    UEdGraph* Graph = NewObject<UEdGraph>(BP, TEXT("CleanupGraph"), RF_Transactional);
    Graph->Schema = UEdGraphSchema_K2::StaticClass(); BP->UbergraphPages.Add(Graph);
    auto Add = [&](UEdGraphNode* N) { Graph->AddNode(N, false, false); N->CreateNewGuid(); N->PostPlacedNewNode(); N->AllocateDefaultPins(); };
    auto* Entry = NewObject<UK2Node_CustomEvent>(Graph, NAME_None, RF_Transactional);
    Entry->CustomFunctionName = TEXT("KeepEvent"); Add(Entry);
    auto Call = [&]() { auto* N = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional); N->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(TEXT("PrintString"))); Add(N); return N; };
    auto* Live = Call(); auto* Dead = Call();
    Entry->FindPinChecked(TEXT("then"))->MakeLinkTo(Live->FindPinChecked(TEXT("execute")));
    Live->FindPinChecked(TEXT("InString"))->DefaultValue = TEXT("preserve me");
    auto* Unknown = NewObject<UEdGraphNode>(Graph, NAME_None, RF_Transactional); Add(Unknown);
    auto* Comment = NewObject<UEdGraphNode_Comment>(Graph, NAME_None, RF_Transactional); Add(Comment);
    FEdGraphPinType StringType; StringType.PinCategory = UEdGraphSchema_K2::PC_String;
    if (!TestTrue(TEXT("Member added"), FBlueprintEditorUtils::AddMemberVariable(BP, TEXT("SharedText"), StringType))) return false;
    auto* Write = NewObject<UK2Node_VariableSet>(Graph, NAME_None, RF_Transactional);
    Write->VariableReference.SetSelfMember(TEXT("SharedText")); Add(Write);
    UEdGraph* Other = NewObject<UEdGraph>(BP, TEXT("OtherGraph"), RF_Transactional);
    Other->Schema = UEdGraphSchema_K2::StaticClass(); BP->UbergraphPages.Add(Other);
    auto AddOther = [&](UEdGraphNode* N) { Other->AddNode(N, false, false); N->CreateNewGuid(); N->PostPlacedNewNode(); N->AllocateDefaultPins(); };
    auto* OtherEntry = NewObject<UK2Node_CustomEvent>(Other, NAME_None, RF_Transactional);
    OtherEntry->CustomFunctionName = TEXT("ReadSharedText"); AddOther(OtherEntry);
    auto* OtherCall = NewObject<UK2Node_CallFunction>(Other, NAME_None, RF_Transactional);
    OtherCall->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(TEXT("PrintString"))); AddOther(OtherCall);
    auto* Read = NewObject<UK2Node_VariableGet>(Other, NAME_None, RF_Transactional);
    Read->VariableReference.SetSelfMember(TEXT("SharedText")); AddOther(Read);
    OtherEntry->FindPinChecked(TEXT("then"))->MakeLinkTo(OtherCall->FindPinChecked(TEXT("execute")));
    Read->FindPinChecked(TEXT("SharedText"))->MakeLinkTo(OtherCall->FindPinChecked(TEXT("InString")));
    Package->SetDirtyFlag(false); // Disposable unsaved fixture only.
    const int32 Before = Graph->Nodes.Num(), UndoBefore = GEditor->Trans->GetQueueLength();
    FTurboMCPGraphDead::FPlan Plan; FString Error;
    if (!TestTrue(TEXT("Plan succeeds"), FTurboMCPGraphDead::Plan(BP->GetPathName(), Graph->GetName(), Plan, Error))) return false;
    TestEqual(TEXT("Only disconnected call selected"), Plan.CandidateIndices.Num(), 1);
    TestTrue(TEXT("Reusing plan succeeds"), FTurboMCPGraphDead::Plan(BP->GetPathName(), Graph->GetName(), Plan, Error));
    TestEqual(TEXT("Reusing plan does not accumulate candidates"), Plan.CandidateIndices.Num(), 1);
    TestTrue(TEXT("Cross-graph variable protection explained"), FTurboMCPGraphDead::RenderPreview(Plan).Contains(TEXT("which live code reads")));
    FTurboMCPGraphDead::FPlan Invalid;
    TestFalse(TEXT("Missing graph refused"), FTurboMCPGraphDead::Plan(BP->GetPathName(), TEXT("MissingGraph"), Invalid, Error));
    TestFalse(TEXT("Empty asset refused"), FTurboMCPGraphDead::Plan(TEXT(""), Graph->GetName(), Invalid, Error));

    TestTrue(TEXT("Unknown group kept"), FTurboMCPGraphDead::RenderPreview(Plan).Contains(TEXT("Kept: this group")));
    TestFalse(TEXT("Preview leaves package clean"), Package->IsDirty());
    TestEqual(TEXT("Preview leaves undo history"), GEditor->Trans->GetQueueLength(), UndoBefore);
    Live->FindPinChecked(TEXT("then"))->MakeLinkTo(Dead->FindPinChecked(TEXT("execute")));
    TestTrue(TEXT("Stale plan refuses"), FTurboMCPGraphDead::Apply(Plan).StartsWith(TEXT("unchanged:")));
    TestEqual(TEXT("Stale refusal preserves count"), Graph->Nodes.Num(), Before);
    Live->FindPinChecked(TEXT("then"))->BreakLinkTo(Dead->FindPinChecked(TEXT("execute")));
    const FString Result = FTurboMCPGraphDead::Apply(Plan);
    TestTrue(TEXT("One node removed"), Result.StartsWith(TEXT("changed: removed 1")));
    TestEqual(TEXT("Exact count delta"), Graph->Nodes.Num(), Before - 1);
    TestTrue(TEXT("Unknown, comment and shared variable write preserved"), Graph->Nodes.Contains(Unknown) && Graph->Nodes.Contains(Comment) && Graph->Nodes.Contains(Write));
    TestTrue(TEXT("Live link preserved"), Entry->FindPinChecked(TEXT("then"))->LinkedTo.Contains(Live->FindPinChecked(TEXT("execute"))));
    TestEqual(TEXT("One undo record"), GEditor->Trans->GetQueueLength(), UndoBefore + 1);
    FTurboMCPGraphDead::FPlan Empty;
    TestTrue(TEXT("Post-cleanup planning succeeds"), FTurboMCPGraphDead::Plan(BP->GetPathName(), Graph->GetName(), Empty, Error));
    TestEqual(TEXT("No remaining candidates"), Empty.CandidateIndices.Num(), 0);
    const int32 UndoAfterEdit = GEditor->Trans->GetQueueLength();
    TestTrue(TEXT("No-candidate edit unchanged"), FTurboMCPGraphDead::Apply(Empty).StartsWith(TEXT("unchanged:")));
    TestEqual(TEXT("No-candidate edit adds no undo"), GEditor->Trans->GetQueueLength(), UndoAfterEdit);
    // X-145: the agent undo tool accepts the marked GraphDead transaction despite its title.
    const FString UndoPreview = UTurboMCPPreviewToolset::PreviewTurboMCPAssetUndo(BP->GetPathName());
    AddInfo(UndoPreview);
    FString UndoPrefix, UndoConfirm;
    if (!TestTrue(TEXT("Agent undo previews the dead-node removal"), UndoPreview.Split(TEXT("Confirm="), &UndoPrefix, &UndoConfirm))) return false;
    const FString Undone = UTurboMCPEditToolset::EditTurboMCPAssetUndo(BP->GetPathName(), UndoConfirm);
    AddInfo(Undone);
    TestTrue(TEXT("Agent undo runs"), Undone.StartsWith(TEXT("changed:")));
    TestEqual(TEXT("Undo restores count"), Graph->Nodes.Num(), Before);
    TestTrue(TEXT("Undo restores identity"), Graph->Nodes.Contains(Dead));
    TestEqual(TEXT("Default preserved"), Live->FindPinChecked(TEXT("InString"))->DefaultValue, FString(TEXT("preserve me")));
    return !HasAnyErrors();
}
#endif
