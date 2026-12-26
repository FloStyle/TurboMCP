// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPGraphStructure.h"
#include "TurboMCPTransactionGuard.h"
#include "TurboMCPResult.h"

#include "TurboMCPSourceSnapshot.h"
#include "TurboMCPAssetResolver.h"
#include "TurboMCPChildNames.h"
#include "TurboMCPNodeId.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraph/EdGraphSchema.h"
#include "EdGraphSchema_K2_Actions.h"
#include "Engine/Blueprint.h"
#include "K2Node.h"
#include "K2Node_AddComponent.h"
#include "K2Node_BaseMCDelegate.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_Event.h"
#include "K2Node_FormatText.h"
#include "K2Node_Variable.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/Kismet2NameValidators.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "EdGraphSchema_K2.h"
#include "K2Node_Knot.h"
#include "K2Node_MacroInstance.h"
#include "K2Node_BaseAsyncTask.h"
#include "K2Node_Timeline.h"
#include "K2Node_DoOnceMultiInput.h"
#include "K2Node_ExecutionSequence.h"
#include "K2Node_ForEachElementInEnum.h"
#include "K2Node_MathExpression.h"
#include "K2Node_MultiGate.h"
#include "K2Node_Self.h"
#include "K2Node_Switch.h"
#include "K2Node_SwitchEnum.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "EdGraphNode_Comment.h"
#include "TurboMCPGraphReachability.h"
#include "TurboMCPGraphText.h"
#include "TurboMCPGraphTidy.h"
#include "ScopedTransaction.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"

namespace
{
    bool CanDuplicateGetterWithoutCompile(const UEdGraphNode* Node,const UBlueprint* Source,const UBlueprint* Target,const UEdGraph* Destination)
    {
        const UK2Node_VariableGet* Getter=Cast<UK2Node_VariableGet>(Node);
        return Getter && Node->GetClass()==UK2Node_VariableGet::StaticClass() && Source==Target
            && (!Getter->VariableReference.IsLocalScope() || Node->GetGraph()==Destination);
    }

	/**
	 * One graph, looked up the same way the append writer looks it up.
	 *
	 * THIS IS A SECOND COPY OF A HELPER THAT LIVES IN AN ANONYMOUS NAMESPACE IN `TurboMCPGraphAppend.cpp`,
	 * WHICH IS DELIBERATE AND IS THIS PROJECT'S RECORDED PATTERN FOR A HELPER IT CANNOT SHARE: the
	 * alternative is editing another capability's file, and the risk of a drift is paid down by the SUITE
	 * ASSERTING THE BEHAVIOUR rather than by trusting the two to stay identical. The same call was made for
	 * `AssociationName` in the material-instance work, where the duplicate's OUTPUT is asserted so a drift
	 * would be a check failure rather than a silent divergence.
	 */
	UEdGraph* FindGraph(UBlueprint* InBlueprint, const FString& InGraphName)
	{
		// *** ONE RESOLUTION POLICY WITH EVERY OTHER TOOL AND THE READER. ***
		// This was one of EIGHT graph resolvers. It searched UbergraphPages, FunctionGraphs and MacroGraphs;
		// the reader's TurboMCPNodeId::FindGraphByName searches those THREE PLUS EventGraphs, and nothing
		// compared them. A node id is `...:GraphName:<hash>` - the graph NAME ONLY - so a name matching
		// two graphs in different arrays would make this tool EDIT ONE AND REPORT ON ANOTHER, and no
		// caller could tell. That is the ARC06 family: identity that cannot be verified across calls.
		// It now delegates, so this tool and the reader resolve a name identically.
				return TurboMCPNodeId::FindGraphByName(InBlueprint, InGraphName);
	}

	/** Finds a pin by name with the CASE THE ENGINE USES, rather than a case-insensitive guess. */
	UEdGraphPin* FindPinByName(UEdGraphNode* InNode, const FString& InPinName, bool bInput)
	{
        if (!InNode) return nullptr;
        UEdGraphPin* Match = nullptr;
        for (UEdGraphPin* Pin : InNode->Pins)
        {
            if (Pin && (Pin->Direction == EGPD_Input) == bInput
                && Pin->PinName.ToString().Equals(InPinName, ESearchCase::CaseSensitive))
            {
                // Duplicate names in the same direction remain ambiguous; refuse
                // rather than wiring an arbitrary endpoint.
                if (Match) return nullptr;
                Match = Pin;
            }
        }
        return Match;
	}

	// Allocation can recreate defaults. Match complete pin identity before copying values;
	// never guess an index or accept the first of several same-named pins.
	bool PreserveCopyDefaults(UEdGraphNode* Source, UEdGraphNode* Copy, bool bRestore)
	{
		if (!Source || !Copy || Source->Pins.Num() != Copy->Pins.Num()) return false;
		TSet<UEdGraphPin*> Matched;
		for (UEdGraphPin* Original : Source->Pins)
		{
			if (!Original) return false;
			UEdGraphPin* Target = nullptr;
			for (UEdGraphPin* Candidate : Copy->Pins)
			{
				if (Candidate && Candidate->PinName == Original->PinName && Candidate->Direction == Original->Direction)
				{
					if (Target) return false;
					Target = Candidate;
				}
			}
			if (!Target || Matched.Contains(Target) || Target->PinType != Original->PinType) return false;
			Matched.Add(Target);
			if (bRestore)
			{
				Target->DefaultValue = Original->DefaultValue;
				Target->DefaultObject = Original->DefaultObject;
				Target->DefaultTextValue = Original->DefaultTextValue;
				Target->AutogeneratedDefaultValue = Original->AutogeneratedDefaultValue;
			}
			if (Target->DefaultValue != Original->DefaultValue || Target->DefaultObject != Original->DefaultObject
				|| !Target->DefaultTextValue.IdenticalTo(Original->DefaultTextValue)
				|| Target->AutogeneratedDefaultValue != Original->AutogeneratedDefaultValue) return false;
		}
		return true;
	}

	/** The node's key, made the same way every reader prints it. */
	FString KeyOf(const UEdGraphNode* InNode)
	{
		return InNode == nullptr ? FString() : TurboMCPNodeId::MakeForNode(InNode, /*bLongForm=*/true);
	}

	FString CopyNodeRefusal(const UEdGraphNode& Node, const UBlueprint* Source,
		const UBlueprint* Target, const UEdGraph& Destination)
	{
		const UK2Node_Variable* Variable = Cast<UK2Node_Variable>(&Node);
		// GraphCopy duplicates the existing reference without the engine paste fixup.
		if (Variable && Variable->VariableReference.IsLocalScope() && Node.GetGraph() != &Destination)
		{
			return FString::Printf(TEXT("Node '%s' uses local variable '%s' from scope '%s'. "
				"GraphCopy cannot carry that reference into graph '%s'. Leave the node out of the selection, recreate it in the destination, and reconnect its pins."),
				*KeyOf(&Node), *Variable->GetVarName().ToString(), *Variable->VariableReference.GetMemberScopeName(),
				*Destination.GetName());
		}

		if (Node.IsA<UK2Node_AddComponent>())
		{
			// The node names a template in the source Blueprint. A duplicate shares that template or, in another Blueprint, has none.
			return FString::Printf(TEXT("node '%s' has a component template, which GraphCopy cannot copy. Leave it out of the selection, and copy and paste it in the Blueprint editor"),
				*KeyOf(&Node));
		}

		const UK2Node* K2 = Cast<UK2Node>(&Node);
		if (!K2 || (K2->NodeCausesStructuralBlueprintChange()
			&& !CanDuplicateGetterWithoutCompile(&Node, Source, Target, &Destination)))
		{
			if (Node.IsA<UK2Node_FormatText>())
			{
				return FString::Printf(TEXT("Format Text node '%s' requires structural Blueprint changes. "
					"Leave it out of the selection, recreate it in the destination, and reconnect its pins with EditTurboMCPGraphConnect."), *KeyOf(&Node));
			}
			return FString::Printf(TEXT("node '%s' requires unsupported or structural creation; copy refuses implicit compilation inside undo"),
				*KeyOf(&Node));
		}
		return FString();
	}

	/**
	 * Whether a node answers to a key a caller wrote, in EITHER of the two forms the project prints.
	 *
	 * THE PROJECT'S READERS PRINT THE SHORT FORM AND THIS WRITER MADE THE LONG ONE, which is a real
	 * interface gap rather than a detail: an agent that reads a graph and passes a key straight back would
	 * be refused BY A TOOL THAT WAS RIGHT AND AN ID THAT WAS REAL. Measured on the first run of this suite.
	 * Accepting both is what makes the round trip work without asking a caller to know which it holds.
	 */
	bool NodeAnswersToKey(const UEdGraphNode* InNode, const FString& InKey)
	{
		if (InNode == nullptr)
		{
			return false;
		}
		return TurboMCPNodeId::MatchesNode(InNode, InKey);
	}

	/**
	 * Whether a node's class is one a collapse must REFUSE to move.
	 *
	 * THE SPEC REFUSES THE WHOLE SELECTION RATHER THAN SKIPPING THESE, because collapsing an event into a
	 * function is not the refactor an agent asked for and would silently change what runs. `Tunnel` is
	 * included because it is a boundary marker that only makes sense inside the graph it was made for.
	 */
	bool IsBoundaryNode(UEdGraphNode* InNode, FString& OutWhat)
	{
		if (InNode == nullptr)
		{
			return false;
		}
		const FString ClassName = InNode->GetClass()->GetName();
		if (ClassName.Contains(TEXT("FunctionEntry")))
		{
			OutWhat = TEXT("the function's entry node");
			return true;
		}
		if (ClassName.Contains(TEXT("FunctionResult")))
		{
			OutWhat = TEXT("the function's result node");
			return true;
		}
		if (InNode->IsA<UK2Node_Event>())
		{
			OutWhat = TEXT("an event node");
			return true;
		}
		// The graph of a math expression has only pure nodes. Another collapsed graph can hold any node.
		if (InNode->IsA<UK2Node_Composite>() && !InNode->IsA<UK2Node_MathExpression>())
		{
			OutWhat = TEXT("a collapsed graph");
			return true;
		}
		if (ClassName.Contains(TEXT("Tunnel")))
		{
			OutWhat = TEXT("a tunnel node");
			return true;
		}
		return false;
	}

	/**
	 * True when a node can only live in the Blueprint that made it.
	 *
	 * A `UK2Node_CallFunction` names a function that the TARGET asset must also expose; a
	 * `UK2Node_VariableGet`/`Set` names a variable the target must have. A copy that carried either into an
	 * asset without the member would produce a graph that does not compile, so the member is checked BEFORE
	 * anything is created and a missing one REFUSES THE WHOLE COPY - `03_TOOLS.md`: "half a block is worse
	 * than none".
	 */
	bool MemberNameOf(UEdGraphNode* InNode, FString& OutKind, FString& OutName)
	{
		if (InNode == nullptr)
		{
			return false;
		}
		const FString ClassName = InNode->GetClass()->GetName();

		if (ClassName.Contains(TEXT("K2Node_VariableGet")) || ClassName.Contains(TEXT("K2Node_VariableSet")))
		{
			// `GetVarName` is a member of both, and it is the name as the PIN carries it - which is what the
			// target has to declare, rather than the pin's display text.
			if (const UK2Node_Variable* VariableNode = Cast<UK2Node_Variable>(InNode))
			{
				// A variable of another object belongs to the class of that object, so the target needs no such member.
				if (VariableNode->VariableReference.IsLocalScope() || !VariableNode->VariableReference.IsSelfContext()) return false;
				OutKind = TEXT("variable");
				OutName = VariableNode->GetVarName().ToString();
				return !OutName.IsEmpty();
			}
			return false;
		}

		if (const UK2Node_BaseMCDelegate* DelegateNode = Cast<UK2Node_BaseMCDelegate>(InNode))
		{
			if (!DelegateNode->DelegateReference.IsSelfContext()) return false;
			OutKind = TEXT("event dispatcher");
			OutName = DelegateNode->GetPropertyName().ToString();
			return !OutName.IsEmpty();
		}

		if (const UK2Node_CallFunction* CallNode = Cast<UK2Node_CallFunction>(InNode))
		{
			// External calls retain their owning class in FunctionReference.
			// They do not require a same-named function on the destination Blueprint.
			const UFunction* Function = CallNode->GetTargetFunction();
			if (!CallNode->FunctionReference.IsSelfContext() && Function) return false;
			OutKind = TEXT("function");
			OutName = CallNode->FunctionReference.GetMemberName().ToString();
			return !OutName.IsEmpty();
		}

		if (const UK2Node_Event* EventNode = Cast<UK2Node_Event>(InNode))
		{
			OutKind = TEXT("event");
			OutName = EventNode->EventReference.GetMemberName().ToString();
			return !OutName.IsEmpty();
		}

		return false;
	}

	/** Whether the Blueprint has a property of this type and name: a variable, a component, a dispatcher or an inherited member. */
	template <typename PropertyType>
	bool BlueprintHasProperty(const UBlueprint* InBlueprint, const FString& InName)
	{
		// Each structural edit rebuilds the skeleton class, so it is current without a compile.
		return InBlueprint != nullptr && InBlueprint->SkeletonGeneratedClass != nullptr
			&& FindFProperty<PropertyType>(InBlueprint->SkeletonGeneratedClass, *InName) != nullptr;
	}

	/** Whether the Blueprint declares or inherits a callable function of this name. */
	bool BlueprintHasFunction(const UBlueprint* InBlueprint, const FString& InName)
	{
		if (InBlueprint == nullptr)
		{
			return false;
		}
		if (const UClass* Generated = InBlueprint->GeneratedClass)
		{
			if (Generated->FindFunctionByName(FName(*InName)) != nullptr)
			{
				return true;
			}
		}
		// AN UNCALLABLE NAME IS NOT A MISSING ONE. A function the Blueprint declares but has not yet compiled
		// into its class is still a name the target owns, and refusing it would be a false negative on a
		// graph that compiles - so the graph list is consulted as well as the class.
		const FString Candidate = FString::Printf(TEXT("%s"), *InName);
		for (const UEdGraph* Graph : InBlueprint->FunctionGraphs)
		{
			if (Graph != nullptr && Graph->GetName().Equals(Candidate, ESearchCase::CaseSensitive))
			{
				return true;
			}
		}
		return false;
	}

	/** Whether the Blueprint declares an event of this name, in any of its event graphs. */
	bool BlueprintHasEvent(const UBlueprint* InBlueprint, const FString& InName)
	{
		if (InBlueprint == nullptr)
		{
			return false;
		}
		if (const UClass* Generated = InBlueprint->GeneratedClass)
		{
			// A custom event becomes a function on the generated class, so the class is the right place to ask.
			if (Generated->FindFunctionByName(FName(*InName)) != nullptr)
			{
				return true;
			}
		}
		for (const UEdGraph* Graph : InBlueprint->UbergraphPages)
		{
			if (Graph == nullptr)
			{
				continue;
			}
			for (const UEdGraphNode* Node : Graph->Nodes)
			{
				if (const UK2Node_CustomEvent* EventNode = Cast<UK2Node_CustomEvent>(Node))
				{
					if (EventNode->CustomFunctionName.ToString().Equals(InName, ESearchCase::CaseSensitive))
					{
						return true;
					}
				}
			}
		}
		return false;
	}

	/** Reads the selected nodes out of a graph, refusing any key that is not there BY NAME. */
	bool CollectSelected(UEdGraph* InGraph, const TArray<FString>& InNodeKeys,
		TArray<UEdGraphNode*>& OutNodes, TArray<FString>& OutRefusals)
	{
		OutNodes.Reset();
		for (const FString& Key : InNodeKeys)
		{
			FString KeyError;
			UEdGraphNode* Found = TurboMCPNodeId::SelectNode(InGraph, Key, KeyError);
			if (Found == nullptr)
			{
				// NAMED RATHER THAN COUNTED. "one of the nodes was not found" would leave the caller to
				// discover which, and a copy is the operation where that matters most.
				//
				// AND A SAMPLE OF THE KEYS THE GRAPH ACTUALLY HAS IS PRINTED, because a key format that
				// does not match the reader's is the one failure a caller cannot diagnose from a refusal
				// alone - the two tools would disagree while both looked correct.
				TArray<FString> Samples;
				for (UEdGraphNode* Node : InGraph->Nodes)
				{
					if (Node != nullptr && Samples.Num() < 3)
					{
						Samples.Add(KeyOf(Node));
					}
				}
				OutRefusals.Add(FString::Printf(TEXT("%s The graph's own keys look like: %s"),
					*KeyError, *FString::Join(Samples, TEXT(", "))));
				continue;
			}
			if (OutNodes.Contains(Found))
			{
				OutRefusals.Add(FString::Printf(TEXT("node '%s' was selected more than once; supply each node once"), *Key));
				continue;
			}
			OutNodes.Add(Found);
		}
		return OutRefusals.Num() == 0;
	}

	/**
	 * True when the pin belongs to a node in the given set.
	 *
	 * THE MEMBERSHIP TEST IS BY POINTER AND NOT BY KEY, because two nodes can legitimately share a key prefix
	 * and a key comparison would then treat a node outside the selection as inside it - which silently turns a
	 * crossing link into an internal one and drops a wire.
	 */
	bool PinIsInside(const TSet<UEdGraphNode*>& InSelected, const UEdGraphPin* InPin)
	{
		return InPin != nullptr && InPin->GetOwningNode() != nullptr
			&& InSelected.Contains(InPin->GetOwningNode());
	}
}

bool FTurboMCPGraphStructure::PlanCopy(const FString& InSourceAsset, const FString& InSourceGraph,
	const TArray<FString>& InNodeKeys, const FString& InTargetAsset, const FString& InTargetGraph,
	const FString& InAnchorNodeKey, FPlan& OutPlan, FString& OutError)
{
	OutError.Empty();
	OutPlan = FPlan();
	OutPlan.Verb = EVerb::Copy;
	OutPlan.SourceAsset = InSourceAsset;
	OutPlan.SourceGraph = InSourceGraph;
	OutPlan.TargetAsset = InTargetAsset;
	OutPlan.TargetGraph = InTargetGraph;
	OutPlan.TargetAnchorNodeKey = InAnchorNodeKey;
	if (!InAnchorNodeKey.IsEmpty())
	{
		OutPlan.Refusals.Add(TEXT("anchor wiring is not implemented; omit AnchorNodeId to copy without an anchor"));
		return true;
	}


	if (InNodeKeys.Num() == 0)
	{
		// A NO-OP IS REPORTED AS ONE. `P1`: an empty result must be distinguishable from a result of zero,
		// and "you selected nothing" is not "the copy produced nothing".
		OutPlan.bNothingToDo = true;
		OutPlan.Refusals.Add(TEXT("no node ids were given, so there is nothing to copy"));
		return true;
	}

	FTurboMCPAssetResolver::FResolved SourceResolved;
	const FString SourceResolveError = FTurboMCPAssetResolver::Resolve(InSourceAsset, SourceResolved);
	if (!SourceResolveError.IsEmpty())
	{
		OutError = SourceResolveError;
		return false;
	}

	FTurboMCPAssetResolver::FResolved TargetResolved;
	const FString TargetResolveError = FTurboMCPAssetResolver::Resolve(InTargetAsset, TargetResolved);
	if (!TargetResolveError.IsEmpty())
	{
		OutError = TargetResolveError;
		return false;
	}


	UBlueprint* SourceBlueprint = LoadObject<UBlueprint>(nullptr, *SourceResolved.ObjectPath);
	if (SourceBlueprint == nullptr)
	{
		OutError = FString::Printf(TEXT("'%s' is not a Blueprint"), *SourceResolved.PackagePath);
		return false;
	}
	UBlueprint* TargetBlueprint = LoadObject<UBlueprint>(nullptr, *TargetResolved.ObjectPath);
	if (TargetBlueprint == nullptr)
	{
		OutError = FString::Printf(TEXT("'%s' is not a Blueprint"), *TargetResolved.PackagePath);
		return false;
	}

	UEdGraph* SourceGraphObject = FindGraph(SourceBlueprint, InSourceGraph);
	if (SourceGraphObject == nullptr)
	{
		OutError = FString::Printf(TEXT("no graph named '%s' in '%s', or the name is ambiguous"),
			*InSourceGraph, *SourceResolved.PackagePath);
		return false;
	}
	UEdGraph* TargetGraphObject = FindGraph(TargetBlueprint, InTargetGraph);
	if (TargetGraphObject == nullptr)
	{
		OutError = FString::Printf(TEXT("no graph named '%s' in '%s', or the name is ambiguous"),
			*InTargetGraph, *TargetResolved.PackagePath);
		return false;
	}

	// Compare resolved objects: graph lookup accepts case-insensitive names.
	if (SourceGraphObject == TargetGraphObject)
	{
		OutPlan.Refusals.Add(TEXT("source and destination resolve to the same graph; choose a different destination graph"));
		return true;
	}

	// Resolve every selected node before mutation.
	TArray<UEdGraphNode*> Selected;
	if (!CollectSelected(SourceGraphObject, InNodeKeys, Selected, OutPlan.Refusals))
	{
		return true;
	}

	TSet<UEdGraphNode*> SelectedSet;
	for (UEdGraphNode* Node : Selected)
	{
		SelectedSet.Add(Node);
	}

	OutPlan.TargetNodeCountBefore = TargetGraphObject->Nodes.Num();

	// Check node eligibility and required destination members.
	for (int32 Index = 0; Index < Selected.Num(); ++Index)
	{
		UEdGraphNode* Node = Selected[Index];
		const FString Refusal = CopyNodeRefusal(*Node, SourceBlueprint, TargetBlueprint, *TargetGraphObject);
		if (!Refusal.IsEmpty())
		{
			OutPlan.Refusals.Add(Refusal);
		}

		if (Node->NodePosX > MAX_int32 - 40 || Node->NodePosY > MAX_int32 - 40)
			OutPlan.Refusals.Add(FString::Printf(TEXT("node '%s' exceeds the safe copy coordinate range"), *KeyOf(Node)));
		if (!Node->CanDuplicateNode() || !Node->CanPasteHere(TargetGraphObject))
		{
			OutPlan.Refusals.Add(FString::Printf(
				TEXT("node '%s' (%s) cannot be copied into graph '%s' under Unreal's copy/paste rules"),
				*KeyOf(Node), *Node->GetClass()->GetName(), *InTargetGraph));
		}

		FCopiedNode Copied;
		Copied.SourceKey = InNodeKeys.IsValidIndex(Index) ? InNodeKeys[Index] : KeyOf(Node);
		Copied.ClassName = Node->GetClass()->GetName();
		Copied.Index = Index;
		OutPlan.Nodes.Add(Copied);

		FString Kind;
		FString Name;
		if (!MemberNameOf(Node, Kind, Name))
		{
			continue;
		}

		// Nodes copied within one Blueprint retain the same member declarations.
		const bool bSameAsset = SourceResolved.ObjectPath.Equals(TargetResolved.ObjectPath,
			ESearchCase::CaseSensitive);
		if (bSameAsset)
		{
			continue;
		}

		bool bPresent = false;
		if (Kind == TEXT("variable"))
		{
			bPresent = BlueprintHasProperty<FProperty>(TargetBlueprint, Name);
		}
		else if (Kind == TEXT("event dispatcher"))
		{
			bPresent = BlueprintHasProperty<FMulticastDelegateProperty>(TargetBlueprint, Name);
		}
		else if (Kind == TEXT("function"))
		{
			bPresent = BlueprintHasFunction(TargetBlueprint, Name);
            // Copied pins must retain their names and types in the destination.
            // A matching function name alone is not a compatible call contract.
            const UK2Node_CallFunction* Call = Cast<UK2Node_CallFunction>(Node);
            const UFunction* SourceFunction = Call ? Call->GetTargetFunction() : nullptr;
            const UFunction* TargetFunction = TargetBlueprint->GeneratedClass
                ? TargetBlueprint->GeneratedClass->FindFunctionByName(FName(*Name)) : nullptr;
            bool bCompatible = SourceFunction && TargetFunction
                && SourceFunction->IsSignatureCompatibleWith(TargetFunction)
                && (SourceFunction->FunctionFlags & (FUNC_Static | FUNC_BlueprintPure))
                    == (TargetFunction->FunctionFlags & (FUNC_Static | FUNC_BlueprintPure));
            TArray<const FProperty*> SourceParameters, TargetParameters;
            if (SourceFunction && TargetFunction)
            {
                for (TFieldIterator<FProperty> It(SourceFunction); It; ++It)
                    if (It->HasAnyPropertyFlags(CPF_Parm)) SourceParameters.Add(*It);
                for (TFieldIterator<FProperty> It(TargetFunction); It; ++It)
                    if (It->HasAnyPropertyFlags(CPF_Parm)) TargetParameters.Add(*It);
                bCompatible &= SourceParameters.Num() == TargetParameters.Num();
                for (int32 ParameterIndex = 0; bCompatible && ParameterIndex < SourceParameters.Num(); ++ParameterIndex)
                    bCompatible &= SourceParameters[ParameterIndex]->GetFName() == TargetParameters[ParameterIndex]->GetFName();
            }
            if (bPresent && !bCompatible)
                OutPlan.Refusals.Add(FString::Printf(TEXT("self function '%s' has an unresolved or incompatible destination signature; explicitly compile both Blueprints and match parameter names, types and function behavior before copying"), *Name));
		}
		else if (Kind == TEXT("event"))
		{
			bPresent = BlueprintHasEvent(TargetBlueprint, Name);
		}

		if (!bPresent)
		{
			FMissingMember Missing;
			Missing.Kind = Kind;
			Missing.Name = Name;
			Missing.SourceKey = Copied.SourceKey;
			OutPlan.Missing.Add(Missing);
		}
	}

	// ---- THE BOUNDARY, FROM THE LINKS THAT CROSS IT ------------------------------------------------------
	//
	// THE ORDER IS STABLE ON PURPOSE. Every list below is built by walking the SELECTED NODES in the order
	// the caller named them and each node's pins in the graph's own order, so the result does not depend on
	// hash iteration - which is the difference between a replayable report and one that changes run to run.
	for (UEdGraphNode* Node : Selected)
	{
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

				FCrossingLink Crossing;
				Crossing.InsideNodeKey = KeyOf(Node);
				Crossing.InsidePin = Pin->PinName.ToString();
				Crossing.bInsideInput = Pin->Direction == EGPD_Input;

				if (PinIsInside(SelectedSet, Linked))
				{
					// LinkedTo is reciprocal. Record a normal internal wire from its output
					// only; replaying the input-side duplicate can request BREAK_OTHERS
					// after the first connection and incorrectly roll back the whole copy.
					if (Pin->Direction == EGPD_Input && Linked->Direction == EGPD_Output
						&& Linked->LinkedTo.Contains(Pin))
						continue;
					// BOTH ENDS INSIDE: an internal wire, re-made between the copies.
					Crossing.OutsideNodeKey = KeyOf(Linked->GetOwningNode());
					Crossing.OutsidePin = Linked->PinName.ToString();
					Crossing.bOutsideInput = Linked->Direction == EGPD_Input;
					Crossing.bHasTarget = true;
					OutPlan.InternalLinks.Add(Crossing);
					continue;
				}

				UEdGraphNode* OutsideNode = Linked->GetOwningNode();
				Crossing.OutsideNodeKey = KeyOf(OutsideNode);
				Crossing.OutsidePin = Linked->PinName.ToString();
				Crossing.bOutsideInput = Linked->Direction == EGPD_Input;

				// A wire can reconnect only to an endpoint in the actual destination graph.
				// Sharing a Blueprint does not permit cross-graph pin connections.
				const bool bEndpointInTarget = OutsideNode && OutsideNode->GetGraph() == TargetGraphObject
					&& TargetGraphObject->Nodes.Contains(OutsideNode);
				if (bEndpointInTarget)
				{
					Crossing.bHasTarget = true;
					OutPlan.ReLinkable.Add(Crossing);
				}
				else
				{
					Crossing.bHasTarget = false;
					// THE REASON NAMES WHICH OF THE TWO FAILURES IT IS, because they need different fixes: a
					// node left behind needs to be selected too, while a missing member needs the member
					// declared in the target. Collapsing them into "unlinked" would hide which one to act on.
					Crossing.Reason = FString::Printf(
						TEXT("its other end is %s, which is not in destination graph '%s' of '%s'; ")
						TEXT("select that node as well to copy this wire"),
						*KeyOf(OutsideNode), *InTargetGraph, *TargetResolved.PackagePath);
					OutPlan.Unlinkable.Add(Crossing);
				}
			}
		}
	}

	return true;
}

namespace
{
	bool IsExecPin(const UEdGraphPin* InPin)
	{
		return InPin != nullptr && InPin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec;
	}

	bool CanMoveToFunction(const UEdGraphNode& InNode, const UEdGraph* InFunctionGraph)
	{
		// The paste test of a plain call also refuses a deprecated function, which works in each graph.
		return InNode.GetClass() == UK2Node_CallFunction::StaticClass() ? InNode.IsCompatibleWithGraph(InFunctionGraph) : InNode.CanPasteHere(InFunctionGraph);
	}

	/**
	 * True when the node completes before the next node starts, so that its outputs come from its inputs.
	 *
	 * An async task and a Timeline continue later, from an event. A function graph refuses them, but not a latent call.
	 * The result is false for a macro and a collapsed graph, because their content is not examined.
	 */
	bool CompletesAtOnce(const UEdGraphNode& InNode, const UEdGraph* InFunctionGraph)
	{
		return !InNode.IsA<UK2Node_Tunnel>() && CanMoveToFunction(InNode, InFunctionGraph);
	}

	/**
	 * The input of an unselected node that closes a cycle, or null. The node takes a value from the selection there,
	 * and it gives a value back to the selection.
	 *
	 * The compiler puts the nodes in the order of their data links, also the execution nodes, so such a cycle does
	 * not compile. `FBlueprintEditorUtils::CheckIfSelectionIsCycling` does not fit, because it never returns when two
	 * unselected nodes feed each other.
	 */
	const UEdGraphPin* FindCyclePin(const TSet<UEdGraphNode*>& InSelected, const UEdGraph* InFunctionGraph)
	{
		TArray<const UEdGraphNode*> Pending(InSelected.Array());
		TSet<const UEdGraphNode*> Visited;
		while (!Pending.IsEmpty())
		{
			const UEdGraphNode* Node = Pending.Pop(EAllowShrinking::No);
			const bool bOutside = !InSelected.Contains(Node);
			// The compiler replaces the output of a Set node with a separate Get node, which has only the target input.
			const bool bOnlyTarget = bOutside && Node->IsA<UK2Node_VariableSet>();
			for (const UEdGraphPin* Pin : Node->Pins)
			{
				if (Pin == nullptr || Pin->Direction != EGPD_Input || IsExecPin(Pin)
					|| (bOnlyTarget && Pin->PinName != UEdGraphSchema_K2::PN_Self)) continue;
				for (const UEdGraphPin* Linked : Pin->LinkedTo)
				{
					const UEdGraphNode* Source = Linked ? Linked->GetOwningNode() : nullptr;
					if (Source == nullptr) continue;
					if (InSelected.Contains(Source))
					{
						if (bOutside) return Pin;
						continue;
					}
					bool bVisited = false;
					Visited.Add(Source, &bVisited);
					if (!bVisited) bVisited = TurboMCPGraphReachability::HasExecPin(Source) && !CompletesAtOnce(*Source, InFunctionGraph);
					if (!bVisited) Pending.Add(Source);
				}
			}
		}
		return nullptr;
	}

	/** An empty function graph in a transient Blueprint, so that a node can answer `CanPasteHere` and no asset changes. */
	struct FFunctionProbe
	{
		explicit FFunctionProbe(const UBlueprint& InBlueprint)
			: Owner(NewObject<UBlueprint>(GetTransientPackage(), InBlueprint.GetClass(), NAME_None, RF_Transient))
		{
			Owner->ParentClass = InBlueprint.ParentClass;
			Owner->GeneratedClass = InBlueprint.GeneratedClass;
			Owner->SkeletonGeneratedClass = InBlueprint.SkeletonGeneratedClass;
			Graph = NewObject<UEdGraph>(Owner.Get(), NAME_None, RF_Transient);
			Graph->Schema = UEdGraphSchema_K2::StaticClass();
			Owner->FunctionGraphs.Add(Graph);
		}
		~FFunctionProbe() { Owner->MarkAsGarbage(); }

		TStrongObjectPtr<UBlueprint> Owner;
		UEdGraph* Graph = nullptr;
	};

	/** Names a pin in a refusal or a warning. */
	FString DescribePin(const UEdGraphPin* InPin)
	{
		return FString::Printf(TEXT("'%s' of node '%s'"), *InPin->PinName.ToString(), *KeyOf(InPin->GetOwningNode()));
	}

	/** The node that gives the value of an output, behind each reroute, or null. */
	const UEdGraphNode* FindValueSource(const UEdGraphPin* InOutput)
	{
		TSet<const UEdGraphNode*> Reroutes;
		while (InOutput)
		{
			const UEdGraphNode* Node = InOutput->GetOwningNodeUnchecked();
			const UK2Node_Knot* Knot = Cast<UK2Node_Knot>(Node);
			if (!Knot) return Node;
			bool bRing = false;
			Reroutes.Add(Knot, &bRing);
			const UEdGraphPin* Input = Knot->GetInputPin();
			InOutput = !bRing && Input && Input->LinkedTo.Num() == 1 ? Input->LinkedTo[0] : nullptr;
		}
		return nullptr;
	}

	/**
	 * The node whose value a reader gets at the time of the read: a pure node or a Set node. The compiler replaces the
	 * output of a Set node with a Get node. Null for the stored output of another execution node, for `self`, and for
	 * a reroute without a source.
	 */
	const UEdGraphNode* FindLiveSource(const UEdGraphPin* InOutput)
	{
		const UEdGraphNode* Node = FindValueSource(InOutput);
		if (!Node || Node->IsA<UK2Node_Self>()) return nullptr;
		return !TurboMCPGraphReachability::HasExecPin(Node) || Node->IsA<UK2Node_VariableSet>() ? Node : nullptr;
	}

	/** True for a loop of the standard macro library. Such a loop has no latent node. Another macro can use the same pin names. */
	bool IsStandardLoop(const UEdGraphNode& InNode)
	{
		const UK2Node_MacroInstance* Instance = Cast<UK2Node_MacroInstance>(&InNode);
		const UEdGraph* Macro = Instance ? Instance->GetMacroGraph() : nullptr;
		return Macro && Macro->GetOutermost()->GetFName() == TEXT("/Engine/EditorBlueprintResources/StandardMacros")
			&& InNode.FindPin(TEXT("LoopBody"), EGPD_Output) && InNode.FindPin(TEXT("Completed"), EGPD_Output);
	}

	/** Collects the unselected nodes that a flow of the graph reaches without the selection. */
	void FindIndependentNodes(const TSet<UEdGraphNode*>& InSelected, const UEdGraph* InGraph, TSet<const UEdGraphNode*>& OutNodes)
	{
		TArray<const UEdGraphNode*> Pending;
		for (const UEdGraphNode* Node : InGraph->Nodes)
		{
			// An event, a function entry and a macro input start a flow. They have no execution input.
			if (!Node || InSelected.Contains(Node) || !TurboMCPGraphReachability::HasExecPin(Node)
				|| Node->Pins.ContainsByPredicate([](const UEdGraphPin* Pin) { return IsExecPin(Pin) && Pin->Direction == EGPD_Input; })) continue;
			OutNodes.Add(Node);
			Pending.Add(Node);
		}
		while (!Pending.IsEmpty())
		{
			for (const UEdGraphPin* Pin : Pending.Pop(EAllowShrinking::No)->Pins)
			{
				if (!IsExecPin(Pin) || Pin->Direction != EGPD_Output) continue;
				for (const UEdGraphPin* Linked : Pin->LinkedTo)
				{
					const UEdGraphNode* Target = Linked ? Linked->GetOwningNodeUnchecked() : nullptr;
					bool bKnown = !Target || InSelected.Contains(Target);
					if (!bKnown) OutNodes.Add(Target, &bKnown);
					if (!bKnown) Pending.Add(Target);
				}
			}
		}
	}

	/**
	 * Refuses a collapse that takes a value away from an unselected node that executes before the call.
	 *
	 * After the collapse, a value exists only when the call returned. A selected execution node stores its output, so
	 * its readers get the last value before and after. A reroute with an unselected source, and `self`, only pass a
	 * value: a warning names each other reader that can execute without the call.
	 */
	void CheckEarlyReads(const TSet<UEdGraphNode*>& InSelected, const UEdGraphPin* InEntry, const UEdGraph* InFunctionGraph,
		TArray<FString>& Refusals, TArray<FString>& OutWarnings)
	{
		// The unselected nodes from which a path leads to the call. The walk forward starts at those that start a flow.
		TSet<const UEdGraphNode*> Leading;
		TArray<const UEdGraphNode*> Pending;
		TArray<const UEdGraphPin*> Backward{InEntry};
		while (!Backward.IsEmpty())
		{
			for (const UEdGraphPin* Linked : Backward.Pop(EAllowShrinking::No)->LinkedTo)
			{
				const UEdGraphNode* Source = Linked ? Linked->GetOwningNodeUnchecked() : nullptr;
				bool bKnown = !Source || InSelected.Contains(Source);
				if (!bKnown) Leading.Add(Source, &bKnown);
				if (bKnown) continue;
				bool bStarts = true;
				for (const UEdGraphPin* Pin : Source->Pins)
				{
					if (!IsExecPin(Pin) || Pin->Direction != EGPD_Input || Pin->LinkedTo.IsEmpty()) continue;
					Backward.Add(Pin);
					bStarts = false;
				}
				if (bStarts) Pending.Add(Source);
			}
		}

		// The walk does not go through the selection, so a node that only follows the call is not early.
		TSet<const UEdGraphNode*> Early(Pending);
		while (!Pending.IsEmpty())
		{
			const UEdGraphNode* Node = Pending.Pop(EAllowShrinking::No);
			const bool bLeads = Leading.Contains(Node);
			const bool bLoop = IsStandardLoop(*Node);
			const UK2Node_CallFunction* Call = Cast<UK2Node_CallFunction>(Node);
			if (!bLeads && ((Call && Call->IsLatentFunction()) || (!bLoop && !CompletesAtOnce(*Node, InFunctionGraph)))) continue;
			// These nodes complete one output before they start the next one. A MultiGate starts one output only.
			const bool bInOrder = bLoop || (Node->IsA<UK2Node_ExecutionSequence>() && !Node->IsA<UK2Node_MultiGate>()) || Node->IsA<UK2Node_ForEachElementInEnum>();
			for (const UEdGraphPin* Pin : Node->Pins)
			{
				if (!IsExecPin(Pin) || Pin->Direction != EGPD_Output) continue;
				const bool bPinLeads = Pin->LinkedTo.ContainsByPredicate([&](const UEdGraphPin* Linked)
				{
					const UEdGraphNode* Target = Linked ? Linked->GetOwningNodeUnchecked() : nullptr;
					return Target && (InSelected.Contains(Target) || Leading.Contains(Target));
				});
				const bool bEachPath = !bLeads || (bInOrder && !bPinLeads);
				for (const UEdGraphPin* Linked : Pin->LinkedTo)
				{
					const UEdGraphNode* Target = Linked ? Linked->GetOwningNodeUnchecked() : nullptr;
					bool bKnown = !Target || InSelected.Contains(Target) || !(bEachPath || Leading.Contains(Target));
					if (!bKnown) Early.Add(Target, &bKnown);
					if (!bKnown) Pending.Add(Target);
				}
				if (bInOrder && bPinLeads) break;
			}
		}

		TArray<const UEdGraphPin*> Readers;
		TSet<const UEdGraphNode*> Visited;
		TSet<const UEdGraphNode*> Independent;
		for (const UEdGraphNode* Node : InSelected)
		{
			for (const UEdGraphPin* Pin : Node->Pins)
			{
				if (!Pin || Pin->Direction != EGPD_Output || IsExecPin(Pin) || Pin->LinkedTo.IsEmpty()) continue;
				const UEdGraphNode* Source = FindValueSource(Pin);
				const bool bPasses = Source && !FindLiveSource(Pin);
				if (!Source || (bPasses && !Source->IsA<UK2Node_Self>() && InSelected.Contains(Source))) continue;
				if (bPasses && Independent.IsEmpty()) FindIndependentNodes(InSelected, Node->GetGraph(), Independent);
				// A source that executes only after the call gives its value to the next call.
				const bool bLateSource = bPasses && !Source->IsA<UK2Node_Self>() && !Independent.Contains(Source);
				Readers.Reset();
				Readers.Append(Pin->LinkedTo);
				Visited.Reset();
				for (int32 Index = 0; Index < Readers.Num(); ++Index)
				{
					const UEdGraphPin* Reader = Readers[Index];
					const UEdGraphNode* Consumer = Reader ? Reader->GetOwningNodeUnchecked() : nullptr;
					if (!Consumer || InSelected.Contains(Consumer)) continue;
					if (TurboMCPGraphReachability::HasExecPin(Consumer))
					{
						if (Early.Contains(Consumer))
							Refusals.Add(FString::Printf(TEXT("Pin %s gets its value from %s, and it reads the value before the selection executes. After the collapse, only the call gives the value. This would change the pin to an old value or a default value. Leave node '%s' out of the selection, or link the pin to a node that is not selected."), *DescribePin(Reader), *DescribePin(Pin), *KeyOf(Node)));
						else if (bLateSource || (bPasses && Independent.Contains(Consumer)))
							OutWarnings.Add(FString::Printf(TEXT("%s takes its value from %s, which only passes the value of node '%s'. After the collapse, it gets the value that the last call read. This is an old value or a default value if no call executed before it, or if the source executes after the call. Leave node '%s' out of the selection, or link the pin to the source."), *DescribePin(Reader), *DescribePin(Pin), *KeyOf(Source), *KeyOf(Node)));
						continue;
					}
					bool bVisited = false;
					Visited.Add(Consumer, &bVisited);
					if (bVisited) continue;
					for (const UEdGraphPin* Output : Consumer->Pins)
						if (Output && Output->Direction == EGPD_Output) Readers.Append(Output->LinkedTo);
				}
			}
		}
	}

	/**
	 * Lists the values that a collapse reads at another time.
	 *
	 * A reader executes a pure node, or reads the variable of a Set node, immediately before it uses the value. After the
	 * collapse, the call reads each outside value before the first selected node. The function gives each inside value
	 * when it returns.
	 */
	void FindMovedReads(const TSet<UEdGraphNode*>& InSelected, const UEdGraphNode* InFirst, TArray<FString>& OutWarnings)
	{
		for (const UEdGraphNode* Consumer : InSelected)
		{
			for (const UEdGraphPin* Pin : Consumer->Pins)
			{
				if (!Pin || Pin->Direction != EGPD_Output || IsExecPin(Pin) || !FindLiveSource(Pin)) continue;
				for (const UEdGraphPin* Linked : Pin->LinkedTo)
				{
					if (!Linked || InSelected.Contains(Linked->GetOwningNode())) continue;
					OutWarnings.Add(FString::Printf(TEXT("%s takes its value from %s. Now it reads the value when it executes. After the collapse, it gets the value from the end of the last call, or a default value if no call executed before it."), *DescribePin(Linked), *DescribePin(Pin)));
				}
			}
			if (Consumer == InFirst || !TurboMCPGraphReachability::HasExecPin(Consumer)) continue;
			TArray<const UEdGraphNode*> Pending{Consumer};
			TSet<const UEdGraphNode*> Visited{Consumer};
			while (!Pending.IsEmpty())
			{
				for (const UEdGraphPin* Pin : Pending.Pop(EAllowShrinking::No)->Pins)
				{
					if (!Pin || Pin->Direction != EGPD_Input) continue;
					for (const UEdGraphPin* Linked : Pin->LinkedTo)
					{
						const UEdGraphNode* Source = FindLiveSource(Linked);
						bool bVisited = !Source;
						if (!bVisited) Visited.Add(Source, &bVisited);
						if (bVisited) continue;
						if (InSelected.Contains(Source))
						{
							// A selected Set node reads its own inputs when it executes, so the outer loop examines them.
							if (!TurboMCPGraphReachability::HasExecPin(Source)) Pending.Add(Source);
							continue;
						}
						OutWarnings.Add(FString::Printf(TEXT("%s gives a value to node '%s', which is not the first node of the selection. After the collapse, the call reads the value before the first node executes. Select that source node too if the selection can change the value."), *DescribePin(Linked), *KeyOf(Consumer)));
					}
				}
			}
		}
	}

	/**
	 * Refuses a collapse that changes which nodes execute.
	 *
	 * The new function returns to its call when a path ends inside it, and the call then always runs the node that
	 * follows. So each path from the entry must end at the continuation, and only there. A Sequence runs its next
	 * output when a path ends, so only its last linked output may reach the continuation.
	 */
	void CheckCollapseFlow(const TSet<UEdGraphNode*>& Selected, UEdGraphNode* InEntry, const UEdGraphPin* InContinuation, TArray<FString>& Refusals)
	{
		const FString Next = DescribePin(InContinuation);
		// Walk back from the continuation, so that one pass finds each node that can reach it.
		TSet<UEdGraphNode*> Reaching;
		TArray<const UEdGraphPin*> Backward{InContinuation};
		while (!Backward.IsEmpty())
		{
			for (const UEdGraphPin* Linked : Backward.Pop(EAllowShrinking::No)->LinkedTo)
			{
				UEdGraphNode* Source = Linked ? Linked->GetOwningNode() : nullptr;
				bool bKnown = !Source || !Selected.Contains(Source);
				if (!bKnown) Reaching.Add(Source, &bKnown);
				if (bKnown) continue;
				for (const UEdGraphPin* Pin : Source->Pins)
				{
					if (IsExecPin(Pin) && Pin->Direction == EGPD_Input) Backward.Add(Pin);
				}
			}
		}
		const auto Leaves = [&](const UEdGraphPin* InOutput)
		{
			return InOutput->LinkedTo.ContainsByPredicate([&](const UEdGraphPin* Linked)
			{
				return Linked && (!Selected.Contains(Linked->GetOwningNode()) || Reaching.Contains(Linked->GetOwningNode()));
			});
		};
		const auto RefuseEnd = [&](const FString& InEnd)
		{
			Refusals.Add(FString::Printf(TEXT("%s, so the flow stops there. The collapse would change this: the flow would continue to %s, which follows the selection. Link the pin to the node that must follow, or change the selection so that no node follows it."), *InEnd, *Next));
		};

		TArray<UEdGraphNode*> Pending{InEntry};
		TSet<UEdGraphNode*> Visited{InEntry};
		TArray<const UEdGraphPin*> Outputs;
		while (!Pending.IsEmpty())
		{
			UEdGraphNode* Node = Pending.Pop(EAllowShrinking::No);
			const bool bInOrder = Node->IsA<UK2Node_ExecutionSequence>() || Node->IsA<UK2Node_ForEachElementInEnum>();
			Outputs.Reset();
			bool bHasOutput = false;
			for (const UEdGraphPin* Pin : Node->Pins)
			{
				if (!IsExecPin(Pin) || Pin->Direction != EGPD_Output) continue;
				bHasOutput = true;
				if (!Pin->LinkedTo.IsEmpty()) Outputs.Add(Pin);
				else if (!bInOrder) RefuseEnd(FString::Printf(TEXT("Execution output %s has no link"), *DescribePin(Pin)));
			}
			if (bInOrder)
			{
				if (Outputs.IsEmpty())
				{
					RefuseEnd(FString::Printf(TEXT("No execution output of node '%s' has a link"), *KeyOf(Node)));
					continue;
				}
				// The loop body of a ForEach node runs again, so it never may leave the function either.
				const bool bLoopBodyIsLast = Node->IsA<UK2Node_ForEachElementInEnum>()
					&& Outputs.Last()->PinName == UK2Node_ForEachElementInEnum::InsideLoopPinName;
				if (bLoopBodyIsLast)
				{
					RefuseEnd(FString::Printf(TEXT("Execution output '%s' of node '%s' has no link"),
						*UEdGraphSchema_K2::PN_Then.ToString(), *KeyOf(Node)));
					continue;
				}
				for (int32 Index = 0; Index + 1 < Outputs.Num(); ++Index)
				{
					if (Leaves(Outputs[Index]))
					{
						Refusals.Add(FString::Printf(TEXT("Execution output %s reaches %s, which follows the selection. The collapse would change which nodes execute: the new function returns there, and output %s does not execute. Select the nodes of one output only."),
							*DescribePin(Outputs[Index]), *Next, *DescribePin(Outputs[Index + 1])));
					}
				}
				Outputs.RemoveAt(0, Outputs.Num() - 1);
			}
			else if (!bHasOutput)
			{
				RefuseEnd(FString::Printf(TEXT("Node '%s' has no execution output"), *KeyOf(Node)));
			}
			else if (const UK2Node_Switch* Switch = Cast<UK2Node_Switch>(Node))
			{
				// An enum switch has one output for each value. Another switch stops for a value that has no output.
				if (!Switch->bHasDefaultPin && !Node->IsA<UK2Node_SwitchEnum>())
					RefuseEnd(FString::Printf(TEXT("Switch node '%s' has no Default output"), *KeyOf(Node)));
			}
			for (const UEdGraphPin* Pin : Outputs)
			{
				for (const UEdGraphPin* Linked : Pin->LinkedTo)
				{
					UEdGraphNode* Target = Linked ? Linked->GetOwningNode() : nullptr;
					if (!Target || !Selected.Contains(Target)) continue;
					bool bVisited = false;
					Visited.Add(Target, &bVisited);
					if (!bVisited) Pending.Add(Target);
				}
			}
		}
	}
}

bool FTurboMCPGraphStructure::PlanCollapse(const FString& InAsset, const FString& InGraphName,
	const TArray<FString>& InNodeKeys, const FString& InMemberName, const FString& InMemberKind,
	FPlan& OutPlan, FString& OutError)
{
	OutError.Empty();
	OutPlan = FPlan();
	OutPlan.Verb = EVerb::Collapse;
	OutPlan.SourceAsset = InAsset;
	OutPlan.TargetAsset = InAsset;
	OutPlan.SourceGraph = InGraphName;
	OutPlan.MemberName = InMemberName;
	OutPlan.MemberKind = InMemberKind;

	if (!InMemberKind.Equals(TEXT("function"), ESearchCase::CaseSensitive)
		&& !InMemberKind.Equals(TEXT("macro"), ESearchCase::CaseSensitive))
	{
		OutPlan.Refusals.Add(FString::Printf(
			TEXT("'%s' is not a member kind. The kind must be 'function' or 'macro'."), *InMemberKind));
		return true;
	}
	if (InMemberName.IsEmpty())
	{
		OutPlan.Refusals.Add(TEXT("the new member needs a name"));
		return true;
	}
	if (InNodeKeys.Num() == 0)
	{
		OutPlan.bNothingToDo = true;
		OutPlan.Refusals.Add(TEXT("no node ids were given, so there is nothing to extract"));
		return true;
	}

	FTurboMCPAssetResolver::FResolved Resolved;
	const FString ResolveError = FTurboMCPAssetResolver::Resolve(InAsset, Resolved);
	if (!ResolveError.IsEmpty())
	{
		OutError = ResolveError;
		return false;
	}

	UBlueprint* Blueprint = LoadObject<UBlueprint>(nullptr, *Resolved.ObjectPath);
	if (Blueprint == nullptr)
	{
		OutError = FString::Printf(TEXT("'%s' is not a Blueprint"), *Resolved.PackagePath);
		return false;
	}

	UEdGraph* Graph = FindGraph(Blueprint, InGraphName);
	if (Graph == nullptr)
	{
		OutError = FString::Printf(TEXT("no graph named '%s' in '%s', or the name is ambiguous"), *InGraphName, *Resolved.PackagePath);
		return false;
	}

	// The engine stops the editor when a macro library gets a function graph.
	if (Blueprint->BlueprintType == BPTYPE_MacroLibrary)
	{
		OutPlan.Refusals.Add(FString::Printf(TEXT("'%s' is a macro library, which does not support functions. Copy the nodes to a graph of another Blueprint with EditTurboMCPGraphCopy, and collapse them there."), *Resolved.PackagePath));
		return true;
	}
	if (Blueprint->BlueprintType == BPTYPE_Interface)
	{
		OutPlan.Refusals.Add(FString::Printf(TEXT("'%s' is a Blueprint interface, which does not support functions with a body. Collapse the nodes in a Blueprint that implements the interface."), *Resolved.PackagePath));
		return true;
	}

	// Pose pins are not execution pins, so the nodes of an animation graph would look like pure nodes.
	const UEdGraphSchema* SourceSchema = Graph->GetSchema();
	const EGraphType SourceType = SourceSchema && SourceSchema->IsA<UEdGraphSchema_K2>() ? SourceSchema->GetGraphType(Graph) : GT_MAX;
	if (SourceType != GT_Function && SourceType != GT_Ubergraph && SourceType != GT_Macro)
	{
		OutPlan.Refusals.Add(FString::Printf(TEXT("Graph '%s' is not an event graph, a function or a macro, so its nodes cannot move into a function."), *InGraphName));
		return true;
	}

    if (InMemberKind == TEXT("macro"))
    {
        OutPlan.Refusals.Add(TEXT("Macro extraction is not supported. Choose function for the supported collapse workflow."));
        return true;
    }
    bool ValidIdentifier = InMemberName.Len() > 0 && InMemberName.Len() <= 100 &&
        (FChar::IsAlpha(InMemberName[0]) || InMemberName[0] == TCHAR('_'));
    for (TCHAR Character : InMemberName)
        ValidIdentifier = ValidIdentifier && (FChar::IsAlnum(Character) || Character == TCHAR('_'));
    if (!ValidIdentifier || FName(*InMemberName).IsNone())
    {
        OutPlan.Refusals.Add(TEXT("Use a function identifier of 1 to 100 letters, digits or underscores, starting with a letter or underscore. Nothing changed."));
        return true;
    }
    FKismetNameValidator NameValidator(Blueprint);
    if (NameValidator.IsValid(InMemberName) != EValidatorResult::Ok)
    {
        OutPlan.Refusals.Add(TEXT("The proposed function name is invalid or conflicts with an existing member."));
        return true;
    }
    if (const auto Conflicts = FTurboMCPChildNames::FindConflicts(*Blueprint, {FName(*InMemberName)}); !Conflicts.IsEmpty())
    {
        for (const auto& Conflict : Conflicts)
            OutPlan.Refusals.Add(FString::Printf(TEXT("The child Blueprint '%s' already uses the name '%s'. Unreal would rename the member of the child or make it an override. Use another name, or rename the member of the child first."), *Conflict.Value->GetPathName(), *InMemberName));
        return true;
    }

	TArray<UEdGraphNode*> Selected;
	if (!CollectSelected(Graph, InNodeKeys, Selected, OutPlan.Refusals))
	{
		return true;
	}

	TSet<UEdGraphNode*> SelectedSet;
	for (UEdGraphNode* Node : Selected)
	{
		SelectedSet.Add(Node);
	}

	// ---- THE MEMBER MUST NOT ALREADY EXIST, AND A BOUNDARY NODE IS REFUSED BY NAME -----------------------
	//
	// THE SPEC NAMES THIS ONE: "Refuses a selection that contains an entry, an event or a result node,
	// naming it, because collapsing those is not a refactor the agent asked for." A refusal that named only
	// a COUNT would leave the caller to work out which node was the problem.
	for (UEdGraphNode* Node : Selected)
	{
		FString What;
		if (IsBoundaryNode(Node, What))
		{
			OutPlan.Refusals.Add(FString::Printf(
				TEXT("the selection contains %s (%s), which cannot be moved into a new member"),
				*What, *KeyOf(Node)));
		}
	}

	// A selected box must travel with all of its current contents. Splitting
	// an annotation silently would change the human meaning of the graph.
	for (UEdGraphNode* Node : Selected)
		if (UEdGraphNode_Comment* Box = Cast<UEdGraphNode_Comment>(Node))
			for (UEdGraphNode* Other : Graph->Nodes)
				if (Other && Other != Box && !SelectedSet.Contains(Other) &&
					Other->NodePosX >= Box->NodePosX && Other->NodePosY >= Box->NodePosY &&
					int64(Other->NodePosX) < int64(Box->NodePosX) + Box->NodeWidth &&
					int64(Other->NodePosY) < int64(Box->NodePosY) + Box->NodeHeight)
					OutPlan.Refusals.Add(TEXT("A selected comment contains an unselected node. Include all contents or leave the comment in the source graph."));
	for (UEdGraphNode* Node : Selected)
		if (FMath::Abs(int64(Node->NodePosX)) > 1000000 || FMath::Abs(int64(Node->NodePosY)) > 1000000)
			OutPlan.Refusals.Add(TEXT("A selected node exceeds the supported coordinate range. Move the graph closer to its origin before collapse."));

	OutPlan.TargetNodeCountBefore = Graph->Nodes.Num();

	for (int32 Index = 0; Index < Selected.Num(); ++Index)
	{
		FCopiedNode Copied;
		Copied.SourceKey = InNodeKeys.IsValidIndex(Index) ? InNodeKeys[Index] : KeyOf(Selected[Index]);
		Copied.ClassName = Selected[Index]->GetClass()->GetName();
		Copied.Index = Index;
		OutPlan.Nodes.Add(Copied);
	}

	const FFunctionProbe Probe(*Blueprint);
	if (const UEdGraphPin* Between = FindCyclePin(SelectedSet, Probe.Graph))
		OutPlan.Refusals.Add(FString::Printf(TEXT("Node '%s' is outside the selection, but it takes a value from the selection at pin '%s' and gives a value back to it. The replacement call would need its own result. Select that node too, or select only the nodes on one side of it."), *KeyOf(Between->GetOwningNode()), *Between->PinName.ToString()));

	// ---- THE BOUNDARY, WHICH FOR A COLLAPSE IS WHAT BECOMES THE MEMBER'S SIGNATURE ----------------------
	for (UEdGraphNode* Node : Selected)
	{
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

				FCrossingLink Crossing;
				Crossing.InsideNodeKey = KeyOf(Node);
				Crossing.InsidePin = Pin->PinName.ToString();
				Crossing.bInsideInput = Pin->Direction == EGPD_Input;
				Crossing.OutsideNodeKey = KeyOf(Linked->GetOwningNode());
				Crossing.OutsidePin = Linked->PinName.ToString();
				Crossing.bOutsideInput = Linked->Direction == EGPD_Input;

				if (PinIsInside(SelectedSet, Linked))
				{
					// The output end of the wire records it.
					if (Pin->Direction == EGPD_Input && Linked->Direction == EGPD_Output && Linked->LinkedTo.Contains(Pin)) continue;
					Crossing.bHasTarget = true;
					OutPlan.InternalLinks.Add(Crossing);
				}
				else
				{
					// A CROSSING LINK IS THE WHOLE POINT OF A COLLAPSE: it becomes an input or an output of
					// the new member, so it is always re-linkable and never "unlinkable" here. The list is
					// still kept separate from the internal ones because the two become different things.
					Crossing.bHasTarget = true;
					OutPlan.ReLinkable.Add(Crossing);
				}
			}
		}
	}

	// Data-only selections become pure functions. Execution selections need
	// one incoming selected pin and at most one external continuation.
	TSet<UEdGraphPin*> ExecutionInputs;
	TSet<UEdGraphPin*> ExecutionContinuations;
	bool HasExecution = false;
	for (UEdGraphNode* Node : Selected)
	{
		const int32 RefusalsBefore = OutPlan.Refusals.Num();
		if (UK2Node_Variable* Variable = Cast<UK2Node_Variable>(Node))
			if (Variable->VariableReference.IsLocalScope())
				OutPlan.Refusals.Add(TEXT("Local-variable captures require explicit parameters; select the value-producing nodes without local variable nodes."));
		if (Cast<UK2Node_BaseAsyncTask>(Node) || Cast<UK2Node_Timeline>(Node))
			OutPlan.Refusals.Add(TEXT("Async-task and timeline nodes require an event graph and cannot be extracted into a function."));
		if (Node->IsA<UK2Node_MultiGate>() || Node->IsA<UK2Node_DoOnceMultiInput>())
			OutPlan.Refusals.Add(FString::Printf(TEXT("Node '%s' keeps its state between two executions. A function resets that state at each call, so the collapse would change the behavior. Leave the node out of the selection."), *KeyOf(Node)));
		if (Cast<UK2Node_MacroInstance>(Node))
			OutPlan.Refusals.Add(TEXT("Macro instances require expanded-body analysis and cannot be collapsed by this tool yet."));
		if (UK2Node_CallFunction* Call = Cast<UK2Node_CallFunction>(Node))
		{
			UFunction* Function = Call->GetTargetFunction();
			if (!Function || Function->HasMetaData(TEXT("Latent")))
				OutPlan.Refusals.Add(TEXT("The selection contains an unresolved or latent function call."));
		}
		FString Known;
		if (OutPlan.Refusals.Num() == RefusalsBefore && !IsBoundaryNode(Node, Known) && !CanMoveToFunction(*Node, Probe.Graph))
			OutPlan.Refusals.Add(FString::Printf(TEXT("Node '%s' (%s) is not supported in a function graph. Leave it out of the selection."), *KeyOf(Node), *Node->GetClass()->GetName()));
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (!Pin) continue;
			if (Pin->PinType.PinCategory != UEdGraphSchema_K2::PC_Exec) continue;
			HasExecution = true;
			for (UEdGraphPin* Linked : Pin->LinkedTo)
			{
				if (!Linked || SelectedSet.Contains(Linked->GetOwningNode())) continue;
				if (Pin->Direction == EGPD_Input) ExecutionInputs.Add(Pin);
				else ExecutionContinuations.Add(Linked);
			}
		}
	}
	if (HasExecution && (ExecutionInputs.Num() != 1 || ExecutionContinuations.Num() > 1))
		OutPlan.Refusals.Add(TEXT("Execution collapse requires exactly one incoming execution pin and at most one external continuation. Select a single connected flow."));
	else if (ExecutionContinuations.Num() == 1)
		CheckCollapseFlow(SelectedSet, (*ExecutionInputs.CreateConstIterator())->GetOwningNode(), *ExecutionContinuations.CreateConstIterator(), OutPlan.Refusals);
	if (ExecutionInputs.Num() == 1)
	{
		const UEdGraphPin* EntryPin = *ExecutionInputs.CreateConstIterator();
		CheckEarlyReads(SelectedSet, EntryPin, Probe.Graph, OutPlan.Refusals, OutPlan.Warnings);
		FindMovedReads(SelectedSet, EntryPin->GetOwningNode(), OutPlan.Warnings);
	}
	TMap<UEdGraphPin*, FName> SignatureNames;
	int32 SignatureIndex = 0;
	for (UEdGraphNode* Node : Selected) for (UEdGraphPin* Pin : Node->Pins) if (Pin)
	{
		for (UEdGraphPin* Other : Pin->LinkedTo)
		{
			if (!Other || SelectedSet.Contains(Other->GetOwningNode())) continue;
			if (Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec) continue;
			if (Pin->ParentPin || !Pin->SubPins.IsEmpty() || Pin->PinType.bIsReference ||
				Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Wildcard ||
				Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Delegate ||
				Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_MCDelegate)
				OutPlan.Refusals.Add(TEXT("Split, reference, wildcard and delegate boundary pins are not supported. Recombine or pass a concrete value explicitly before collapse."));
			if (!SignatureNames.Contains(Pin))
			{
				const FName Name(*FString::Printf(TEXT("%s_%d"),Pin->Direction==EGPD_Input?TEXT("Input"):TEXT("Output"),++SignatureIndex));
				SignatureNames.Add(Pin,Name);
				OutPlan.Signature.Add(FString::Printf(TEXT("%s %s: %s | source %s:%s"),Pin->Direction==EGPD_Input?TEXT("input"):TEXT("output"),*Name.ToString(),*UEdGraphSchema_K2::TypeToText(Pin->PinType).ToString(),*KeyOf(Node),*Pin->PinName.ToString()));
			}
		}
	}
	if (HasExecution && ExecutionContinuations.IsEmpty())
		for (const TPair<UEdGraphPin*, FName>& Output : SignatureNames)
			if (Output.Key->Direction == EGPD_Output)
				OutPlan.Refusals.Add(FString::Printf(TEXT("Output %s feeds a node outside the selection, but no execution output leaves the selection. The new function would never return that value. Leave the node out, or select its consumer too."), *DescribePin(Output.Key)));
	OutPlan.Signature.Insert(HasExecution?TEXT("execution: one input and at most one continuation"):TEXT("pure: data evaluation remains consumer-driven"),0);
	if (OutPlan.ReLinkable.IsEmpty())
		OutPlan.Refusals.Add(TEXT("The selection has no external input or output connections. There is no connected behavior to replace."));

	return true;
}


namespace
{
bool ApplyFunctionCollapse(const FTurboMCPGraphStructure::FPlan& Plan, FString& Report, FString& Error)
{
    FTurboMCPAssetResolver::FResolved Resolved;
    Error=FTurboMCPAssetResolver::Resolve(Plan.SourceAsset,Resolved);
    if (!Error.IsEmpty()) return false;
    UBlueprint* Blueprint=LoadObject<UBlueprint>(nullptr,*Resolved.ObjectPath);
    if (!Blueprint) { Error=TurboMCPRefuse(ETurboMCPRefusal::NotFound, TEXT("unchanged: Blueprint is unavailable.")); return false; }
    UEdGraph* Source=FindGraph(Blueprint,Plan.SourceGraph);
    if (!Source) { Error=TurboMCPRefuse(ETurboMCPRefusal::NotFound, TEXT("unchanged: Source graph is unavailable.")); return false; }
    TArray<FString> Keys;
    for (const auto& Node:Plan.Nodes) Keys.Add(Node.SourceKey);
    TArray<UEdGraphNode*> Selected;
    TArray<FString> Refusals;
    if (!CollectSelected(Source,Keys,Selected,Refusals)) { Error=TEXT("unchanged: Selection no longer resolves."); return false; }
    TSet<UEdGraphNode*> Set;
    for (UEdGraphNode* Node:Selected) Set.Add(Node);
    struct FBoundary { UEdGraphPin* Inside; UEdGraphPin* Outside; FName Parameter; };
    TArray<FBoundary> Boundaries;
    TMap<UEdGraphPin*,FName> ParameterNames;
    bool Pure=true;
    int32 ParameterIndex=0;
    int32 Left=MAX_int32,Top=MAX_int32;
    for (UEdGraphNode* Node:Selected)
    {
        Left=FMath::Min(Left,Node->NodePosX);Top=FMath::Min(Top,Node->NodePosY);
        for (UEdGraphPin* Pin:Node->Pins) if (Pin)
        {
            const bool Exec=Pin->PinType.PinCategory==UEdGraphSchema_K2::PC_Exec;
            if (Exec) Pure=false;
            for (UEdGraphPin* Other:Pin->LinkedTo) if (Other && !Set.Contains(Other->GetOwningNode()))
            {
                FName Name=Exec ? (Pin->Direction==EGPD_Input?UEdGraphSchema_K2::PN_Execute:UEdGraphSchema_K2::PN_Then) : ParameterNames.FindRef(Pin);
                if (!Exec && Name.IsNone())
                {
                    Name=FName(*FString::Printf(TEXT("%s_%d"),Pin->Direction==EGPD_Input?TEXT("Input"):TEXT("Output"),++ParameterIndex));
                    ParameterNames.Add(Pin,Name);
                }
                Boundaries.Add({Pin,Other,Name});
            }
        }
    }
    FString GeometryError;
    if (!FTurboMCPGraphTidy::PrepareAlignment(Blueprint,Source,GeometryError))
    { Error=TEXT("unchanged: Could not measure graph layout: ")+GeometryError; return false; }
    TMap<UEdGraphNode*,FIntPoint> FixedPositions;
    TMap<UEdGraphNode*,FVector2D> SelectedSizes;
    for (UEdGraphNode* Node:Source->Nodes) if (Node)
    {
        if (Set.Contains(Node)) SelectedSizes.Add(Node,FTurboMCPGraphTidy::AlignmentNodeSize(Node));
        else FixedPositions.Add(Node,FIntPoint(Node->NodePosX,Node->NodePosY));
    }
    struct FOriginalPin
    {
        UEdGraphPin* Pin;
        FString Value;
        UObject* Object;
        FText Text;
        TArray<UEdGraphPin*> Internal;
    };
    TArray<FOriginalPin> OriginalPins;
    for (UEdGraphNode* Node:Selected) for (UEdGraphPin* Pin:Node->Pins) if (Pin)
    {
        FOriginalPin State{Pin,Pin->DefaultValue,Pin->DefaultObject,Pin->DefaultTextValue,{}};
        for (UEdGraphPin* Other:Pin->LinkedTo) if (Other && Set.Contains(Other->GetOwningNode())) State.Internal.Add(Other);
        OriginalPins.Add(MoveTemp(State));
    }
    FString Body;
    TArray<FString> Issues;
    const FString Before=FTurboMCPGraphText::EditSnapshot(*Blueprint,*Source,Body,Issues);
    const bool WasDirty=Blueprint->GetOutermost()->IsDirty();
    FScopedTransaction Transaction(TurboMCPTransactionGuard::TransactionContext, NSLOCTEXT("TurboMCP","CollapseFunction","Collapse nodes to function"), nullptr);
    Blueprint->Modify();Source->Modify();
    for (UEdGraphNode* Node:Source->Nodes) if(Node) Node->Modify();
    UEdGraph* Destination=FBlueprintEditorUtils::CreateNewGraph(Blueprint,FName(*Plan.MemberName),UEdGraph::StaticClass(),UEdGraphSchema_K2::StaticClass());
    FBlueprintEditorUtils::AddFunctionGraph<UClass>(Blueprint,Destination,true,nullptr);
    UK2Node_FunctionEntry* Entry=nullptr;
    for (UEdGraphNode* Node:Destination->Nodes) if(auto* Found=Cast<UK2Node_FunctionEntry>(Node)) Entry=Found;
    auto Fail=[&]()
    {
        const bool Undone=FTurboMCPRollback::EndAndUndoActiveTransaction();
        if (!Undone || Before.IsEmpty() || Blueprint->FunctionGraphs.Contains(Destination)
            || FTurboMCPGraphText::EditSnapshot(*Blueprint,*Source,Body,Issues)!=Before)
        {
            Error=TurboMCPFail(ETurboMCPRefusal::VerifyFailed,TEXT("partial: Function extraction failed, and the rollback is not verified. Nothing saved. Inspect the source graph and the new function before you continue."),ETurboMCPResultRollback::Failed);
            return false;
        }
        // The skeleton class still has the new function, and its name would refuse a second try.
        FKismetEditorUtilities::GenerateBlueprintSkeleton(Blueprint,true);
        Blueprint->GetOutermost()->SetDirtyFlag(WasDirty);
        Error=TurboMCPRefuse(ETurboMCPRefusal::VerifyFailed,TEXT("unchanged: Function extraction failed. The rollback restored the source graph and removed the new function. Nothing saved."));
        return false;
    };
    if (!Entry) return Fail();
    // A thread-safe graph can call only thread-safe functions, and a const function only const functions. A collapsed
    // graph has the rules of its function.
    const UEdGraph* SourceFunction=FBlueprintEditorUtils::GetTopLevelGraph(Source);
    Entry->MetaData.bThreadSafe=GetDefault<UEdGraphSchema_K2>()->IsGraphMarkedThreadSafe(SourceFunction);
    bool bEnforceConst=false;
    if (GetDefault<UEdGraphSchema_K2>()->IsConstFunctionGraph(SourceFunction,&bEnforceConst))
    {
        Entry->AddExtraFlags(FUNC_Const);
        Entry->bEnforceConstCorrectness=bEnforceConst;
    }
    if (Pure) Entry->SetExtraFlags(Entry->GetExtraFlags()|FUNC_BlueprintPure);
    UK2Node_FunctionResult* Result=NewObject<UK2Node_FunctionResult>(Destination,NAME_None,RF_Transactional);
    Destination->AddNode(Result,false,false);Result->CreateNewGuid();Result->AllocateDefaultPins();
    for (const auto& Pair:ParameterNames)
    {
        UK2Node_EditablePinBase* Endpoint=Pair.Key->Direction==EGPD_Input?static_cast<UK2Node_EditablePinBase*>(Entry):static_cast<UK2Node_EditablePinBase*>(Result);
        if (!Endpoint->CreateUserDefinedPin(Pair.Value,Pair.Key->PinType,Pair.Key->Direction==EGPD_Input?EGPD_Output:EGPD_Input)) return Fail();
    }
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
    UK2Node_CallFunction* Call=NewObject<UK2Node_CallFunction>(Source,NAME_None,RF_Transactional);
    Call->FunctionReference.SetSelfMember(FName(*Plan.MemberName));Source->AddNode(Call,false,false);Call->CreateNewGuid();Call->AllocateDefaultPins();
    Call->NodePosX=Left;Call->NodePosY=Top;
    const UEdGraphSchema_K2* Schema=GetDefault<UEdGraphSchema_K2>();
    for (UEdGraphNode* Node:Selected)
    {
        Source->Nodes.Remove(Node);
        if (!Node->Rename(nullptr,Destination,REN_DontCreateRedirectors)) return Fail();
        Destination->AddNode(Node,false,false);
        if (const UK2Node_MathExpression* Expression=Cast<UK2Node_MathExpression>(Node))
        {
            Source->SubGraphs.Remove(Expression->BoundGraph);
            Destination->SubGraphs.AddUnique(Expression->BoundGraph);
        }
        Node->NodePosX=Node->NodePosX-Left+320;Node->NodePosY=Node->NodePosY-Top;
    }
    Entry->NodePosX=0;Entry->NodePosY=Pure?-160:0;
    int32 Right=320;
    for (UEdGraphNode* Node:Selected)
        Right=FMath::Max(Right,Node->NodePosX+FMath::CeilToInt(SelectedSizes.FindRef(Node).X)+160);
    Result->NodePosX=Right;Result->NodePosY=Entry->NodePosY;
    for (const FBoundary& Boundary:Boundaries)
    {
        const bool Input=Boundary.Inside->Direction==EGPD_Input;
        const bool Exec=Boundary.Inside->PinType.PinCategory==UEdGraphSchema_K2::PC_Exec;
        UEdGraphPin* Gateway=Call->FindPin(Boundary.Parameter,Input?EGPD_Input:EGPD_Output);
        UEdGraphPin* Endpoint=Input?Entry->FindPin(Exec?UEdGraphSchema_K2::PN_Then:Boundary.Parameter,EGPD_Output):Result->FindPin(Exec?UEdGraphSchema_K2::PN_Execute:Boundary.Parameter,EGPD_Input);
        if (!Gateway || !Endpoint) return Fail();
        Boundary.Inside->BreakLinkTo(Boundary.Outside);
        if (!Schema->TryCreateConnection(Boundary.Outside,Gateway) || !Schema->TryCreateConnection(Boundary.Inside,Endpoint)) return Fail();
    }
    if (Pure && !Schema->TryCreateConnection(Entry->FindPin(UEdGraphSchema_K2::PN_Then),Result->FindPin(UEdGraphSchema_K2::PN_Execute))) return Fail();
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
    Source->NotifyGraphChanged();Destination->NotifyGraphChanged();
    // Measure the real replacement rather than assuming the old block's first
    // node has the same size. Keep unrelated nodes fixed and search only the
    // original selection footprint; a cramped graph must not report success.
    if (!FTurboMCPGraphTidy::PrepareAlignment(Blueprint,Source,GeometryError)) return Fail();
    const FVector2D CallSize=FTurboMCPGraphTidy::AlignmentNodeSize(Call);
    int32 SelectionRight=Left,SelectionBottom=Top;
    for (UEdGraphNode* Node:Selected)
    {
        const FVector2D Size=SelectedSizes.FindRef(Node);
        SelectionRight=FMath::Max(SelectionRight,Node->NodePosX-320+Left+FMath::CeilToInt(Size.X));
        SelectionBottom=FMath::Max(SelectionBottom,Node->NodePosY+Top+FMath::CeilToInt(Size.Y));
    }
    auto Fits=[&](int32 X,int32 Y)
    {
        for (const auto& Pair:FixedPositions)
        {
            if (Cast<UEdGraphNode_Comment>(Pair.Key)) continue; // Containing annotations are not solid nodes.
            const FVector2D Size=FTurboMCPGraphTidy::AlignmentNodeSize(Pair.Key);
            if (X < Pair.Value.X+Size.X+16 && X+CallSize.X+16 > Pair.Value.X &&
                Y < Pair.Value.Y+Size.Y+16 && Y+CallSize.Y+16 > Pair.Value.Y) return false;
        }
        return true;
    };
    bool Placed=false;
    int32 PlacementAttempts=0;
    constexpr int32 MaxPlacementAttempts=4096;
    for (int32 Y=Top;Y<=SelectionBottom && !Placed && PlacementAttempts<MaxPlacementAttempts;Y+=16)
        for (int32 X=Left;X<=SelectionRight && !Placed && PlacementAttempts<MaxPlacementAttempts;X+=16)
        {
            ++PlacementAttempts;
            if (Fits(X,Y)) {Call->NodePosX=X;Call->NodePosY=Y;Placed=true;}
        }
    Source->NotifyGraphChanged();
#if WITH_DEV_AUTOMATION_TESTS
    if (FTurboMCPGraphStructure::bFailNextCollapseForTest)
    {
        FTurboMCPGraphStructure::bFailNextCollapseForTest=false;
        return Fail();
    }
#endif
    for (const FOriginalPin& State:OriginalPins)
    {
        if (State.Pin->DefaultValue!=State.Value || State.Pin->DefaultObject!=State.Object || !State.Pin->DefaultTextValue.EqualTo(State.Text)) return Fail();
        for (UEdGraphPin* Other:State.Internal)
            if (!State.Pin->LinkedTo.Contains(Other) || !Other->LinkedTo.Contains(State.Pin)) return Fail();
    }
    for (const auto& Pair:FixedPositions)
        if (!IsValid(Pair.Key) || Pair.Key->GetGraph()!=Source || Pair.Key->NodePosX!=Pair.Value.X || Pair.Key->NodePosY!=Pair.Value.Y) return Fail();
    for (const FBoundary& Boundary:Boundaries)
    {
        const bool Input=Boundary.Inside->Direction==EGPD_Input;
        UEdGraphPin* Gateway=Call->FindPin(Boundary.Parameter,Input?EGPD_Input:EGPD_Output);
        if (!Gateway || !Boundary.Outside->LinkedTo.Contains(Gateway) || !Gateway->LinkedTo.Contains(Boundary.Outside)) return Fail();
        const bool Exec=Boundary.Inside->PinType.PinCategory==UEdGraphSchema_K2::PC_Exec;
        UEdGraphPin* Endpoint=Input?Entry->FindPin(Exec?UEdGraphSchema_K2::PN_Then:Boundary.Parameter,EGPD_Output):Result->FindPin(Exec?UEdGraphSchema_K2::PN_Execute:Boundary.Parameter,EGPD_Input);
        if (!Endpoint || !Endpoint->LinkedTo.Contains(Boundary.Inside) || !Boundary.Inside->LinkedTo.Contains(Endpoint)) return Fail();
        if (Boundary.Inside->LinkedTo.Contains(Boundary.Outside) || Boundary.Outside->LinkedTo.Contains(Boundary.Inside)) return Fail();
    }
    Report=FString::Printf(TEXT("changed: Extracted %d nodes into function '%s'; replacement call: %s. Nothing saved. Compile and inspect both graphs before saving."),Selected.Num(),*Plan.MemberName,*KeyOf(Call));
    for (const FString& Warning:Plan.Warnings) Report+=TEXT("\nwarning: ")+Warning;
    // The position does not change the behavior, so it is no reason to refuse the collapse.
    if (!Placed) Report+=TEXT("\nwarning: the area of the selection has no clear position for the replacement call, so the call overlaps another node. Move it, or tidy the graph.");
    Report+=FTurboMCPChildNames::Limit();
    return true;
}
}

#if WITH_DEV_AUTOMATION_TESTS
bool FTurboMCPGraphStructure::bFailNextCollapseForTest = false;
#endif

bool FTurboMCPGraphStructure::Apply(const FPlan& InPlan, FString& OutReport, FString& OutError)
{
	OutReport.Empty();
	OutError.Empty();

    if (!IsInGameThread() || !GEditor || !GEditor->CanTransact() || TurboMCPTransactionGuard::IsForeignTransactionActive() || GEditor->IsPlaySessionInProgress())
    { OutError = TEXT("unchanged: graph editing requires an idle editor with undo available, outside an active transaction"); return false; }

	if (InPlan.Verb == EVerb::Copy && !InPlan.TargetAnchorNodeKey.IsEmpty())
	{
		OutError = TEXT("unchanged: anchor wiring is not implemented; no nodes were copied");
		return false;
	}

	if (!InPlan.bAcceptable())
	{
		// THE PLAN ALREADY DECIDED. Re-deciding here is how a Preview and an Edit come to disagree, which is
		// the one thing the "put every check in Plan" rule exists to prevent.
		OutReport = RenderPreview(InPlan);
		return true;
	}

	if (InPlan.Verb == EVerb::Collapse)
	{
        // A retained plan is not authorization to mutate a graph that has changed.
        TArray<FString> Keys;
        for (const FCopiedNode& Node : InPlan.Nodes) Keys.Add(Node.SourceKey);
        FPlan CurrentPlan;
        if (!PlanCollapse(InPlan.SourceAsset, InPlan.SourceGraph, Keys,
            InPlan.MemberName, InPlan.MemberKind, CurrentPlan, OutError)) return false;
        if (!CurrentPlan.bAcceptable())
        {
            OutReport = RenderPreview(CurrentPlan);
            return true;
        }
        return ApplyFunctionCollapse(CurrentPlan,OutReport,OutError);
	}

	FTurboMCPAssetResolver::FResolved SourceResolved;
	const FString SourceResolveError = FTurboMCPAssetResolver::Resolve(InPlan.SourceAsset, SourceResolved);
	if (!SourceResolveError.IsEmpty())
	{
		OutError = SourceResolveError;
		return false;
	}
	FTurboMCPAssetResolver::FResolved TargetResolved;
	const FString TargetResolveError = FTurboMCPAssetResolver::Resolve(InPlan.TargetAsset, TargetResolved);
	if (!TargetResolveError.IsEmpty())
	{
		OutError = TargetResolveError;
		return false;
	}

	UBlueprint* SourceBlueprint = LoadObject<UBlueprint>(nullptr, *SourceResolved.ObjectPath);
	UBlueprint* TargetBlueprint = LoadObject<UBlueprint>(nullptr, *TargetResolved.ObjectPath);
	if (SourceBlueprint == nullptr || TargetBlueprint == nullptr)
	{
		OutError = TEXT("the source or the target could not be loaded as a Blueprint");
		return false;
	}

	UEdGraph* SourceGraph = FindGraph(SourceBlueprint, InPlan.SourceGraph);
	UEdGraph* TargetGraph = FindGraph(TargetBlueprint, InPlan.TargetGraph);
	if (SourceGraph == nullptr || TargetGraph == nullptr || !TargetGraph->GetSchema() || TargetGraph->Nodes.Num() != InPlan.TargetNodeCountBefore)
	{
		OutError = TEXT("the source or the target graph no longer exists");
		return false;
	}

	// ---- RE-RESOLVE THE SELECTION BY KEY AT APPLY TIME, WHICH IS `D-45` ---------------------------------
	//
	// THE PLAN'S KEYS ARE RE-READ RATHER THAN ITS POINTERS CARRIED. A plan can be built, then applied against
	// an asset that has been edited in between; a carried pointer would be a dangling one and a carried
	// index would silently address the wrong node. So the keys are resolved again and a key that has gone is
	// a REFUSAL that writes nothing.
	TArray<UEdGraphNode*> Selected;
	TArray<FString> SelectedRefusals;
	TArray<FString> Keys;
	for (const FCopiedNode& Node : InPlan.Nodes)
	{
		Keys.Add(Node.SourceKey);
	}
	if (!CollectSelected(SourceGraph, Keys, Selected, SelectedRefusals))
	{
		OutError = FString::Printf(TEXT("the graph changed between the plan and the apply, so NOTHING was ")
			TEXT("written: %s"), *FString::Join(SelectedRefusals, TEXT("; ")));
		return false;
	}

	// Recheck destination eligibility before opening the transaction: the graph may
	// have changed since preview, and creation helpers do not enforce paste rules.
	for (UEdGraphNode* Node : Selected)
	{
		const FString Refusal = CopyNodeRefusal(*Node, SourceBlueprint, TargetBlueprint, *TargetGraph);
		if (!Refusal.IsEmpty())
		{
			OutError = TEXT("unchanged: ") + Refusal;
			return false;
		}

		if (Node->NodePosX > MAX_int32 - 40 || Node->NodePosY > MAX_int32 - 40)
		{
			OutError = TEXT("unchanged: source node exceeds the safe copy coordinate range");
			return false;
		}
		if (!Node->CanDuplicateNode() || !Node->CanPasteHere(TargetGraph))
		{
			OutError = FString::Printf(TEXT("unchanged: node '%s' is not eligible for copy into graph '%s'"),
				*KeyOf(Node), *InPlan.TargetGraph);
			return false;
		}
	}

	const FTurboMCPSourceSnapshot Snapshot(TargetBlueprint, TargetGraph);
	// ---- ONE TRANSACTION, as the spec requires, so a refusal anywhere leaves the graph as it was --------
	TUniquePtr<FScopedTransaction> Transaction = MakeUnique<FScopedTransaction>(TurboMCPTransactionGuard::TransactionContext, NSLOCTEXT("TurboMCP", "GraphCopy", "TurboMCP copy a graph block"), nullptr);
    UTransBuffer* CopyBuffer = Cast<UTransBuffer>(GEditor->Trans);
    const FGuid CopyUndoId = Transaction->IsOutstanding() && CopyBuffer
        && CopyBuffer->ActiveCount == TurboMCPTransactionGuard::OwnedTransactionDepth() && !CopyBuffer->UndoBuffer.IsEmpty()
        ? CopyBuffer->UndoBuffer.Last()->GetId() : FGuid();
    if (!CopyUndoId.IsValid())
    {
        Transaction.Reset();
        OutError = TEXT("unchanged: graph copy could not acquire an owned undo record");
        return false;
    }
    auto RollbackCopy = [&]()
    {
        Transaction.Reset();
        return Snapshot.FailureStatus(FTurboMCPRollback::UndoEndedTransaction(CopyUndoId));
    };
	TargetBlueprint->Modify();
	TargetGraph->Modify();
    for (UEdGraphNode* Node : TargetGraph->Nodes) if (Node) Node->Modify();

	// ---- THE COPY ITSELF: THE SOURCE NODE IS THE TEMPLATE -----------------------------------------------
	TMap<UEdGraphNode*, UEdGraphNode*> MadeFrom;
	TArray<FString> MadeLines;

	for (UEdGraphNode* Source : Selected)
	{
        // Existing nodes already have pins. Duplicating then allocating them again
        // creates duplicate pin identities and can retain asymmetric source links.
        // Eligibility was checked before the transaction; preserve the full pin tree.
        const int32 CopyX = Source->NodePosX + 40;
        const int32 CopyY = Source->NodePosY + 40;
        UEdGraphNode* Made = DuplicateObject<UEdGraphNode>(Source, TargetGraph);
        if (Made)
        {
            Made->SetFlags(RF_Transactional);
            Made->CreateNewGuid();
            // These copied links are not reciprocal. Do not break the source's links.
            for (UEdGraphPin* Pin : Made->Pins) if (Pin) Pin->LinkedTo.Reset();
            TargetGraph->AddNode(Made, false, false);
        }

		if (Made == nullptr)
		{
			// THE PLAN SAID THIS WOULD WORK AND IT DID NOT. Rolling back and saying so is the spec's rule:
			// a failed creation is a FAILURE rather than a success with a note.
			OutError = FString::Printf(TEXT("the plan accepted '%s' but the graph refused to copy it at apply time.\n"),
				*Source->GetClass()->GetName()) + RollbackCopy();
			return false;
		}

		// Spawn snaps each node independently. Restore the exact common translation
		// so off-grid source spacing is preserved without float rounding.
		Made->NodePosX = CopyX;
		Made->NodePosY = CopyY;

		if (!PreserveCopyDefaults(Source, Made, true))
		{
			OutError = TEXT("copied pin identity/type/defaults could not be preserved\n") + RollbackCopy();
			return false;
		}

		MadeFrom.Add(Source, Made);
		MadeLines.Add(FString::Printf(TEXT("  source=%s -> target=%s (object=%s)"),
			*KeyOf(Source), *KeyOf(Made), *Made->GetName()));
	}

	// ---- THE WIRES, MADE HERE BECAUSE BOTH ENDS EXIST ONLY NOW ------------------------------------------
	int32 InternalMade = 0;
	int32 CrossingMade = 0;
	int32 LeftUnconnected = 0;

	for (const FCrossingLink& Link : InPlan.InternalLinks)
	{
		// BOTH ENDS ARE COPIES, so both are found by the source key through the map rather than by name.
		UEdGraphNode* FromSource = nullptr;
		UEdGraphNode* ToSource = nullptr;
		for (const TPair<UEdGraphNode*, UEdGraphNode*>& Pair : MadeFrom)
		{
			if (NodeAnswersToKey(Pair.Key, Link.InsideNodeKey))
			{
				FromSource = Pair.Key;
			}
			if (NodeAnswersToKey(Pair.Key, Link.OutsideNodeKey))
			{
				ToSource = Pair.Key;
			}
		}
		if (FromSource == nullptr || ToSource == nullptr)
		{
			++LeftUnconnected;
			continue;
		}

		UEdGraphPin* FromPin = FindPinByName(MadeFrom[FromSource], Link.InsidePin, Link.bInsideInput);
		UEdGraphPin* ToPin = FindPinByName(MadeFrom[ToSource], Link.OutsidePin, Link.bOutsideInput);
		if (FromPin == nullptr || ToPin == nullptr)
		{
			++LeftUnconnected;
			continue;
		}

        const UEdGraphSchema* Schema = TargetGraph->GetSchema();
        // Refuse implicit conversion nodes and breaking existing connections.
        if (Schema->CanCreateConnection(FromPin, ToPin).Response != CONNECT_RESPONSE_MAKE
            || !Schema->TryCreateConnection(FromPin, ToPin)
            || !FromPin->LinkedTo.Contains(ToPin) || !ToPin->LinkedTo.Contains(FromPin))
        { ++LeftUnconnected; continue; }
		++InternalMade;
	}

	// A CROSSING LINK WHOSE FAR END IS AN EXISTING NODE IN THE SAME ASSET IS RE-MADE BY KEY, so the copy is
	// wired into what was already there rather than left floating next to it.
	for (const FCrossingLink& Link : InPlan.ReLinkable)
	{
		UEdGraphNode* FromSource = nullptr;
		for (const TPair<UEdGraphNode*, UEdGraphNode*>& Pair : MadeFrom)
		{
			if (NodeAnswersToKey(Pair.Key, Link.InsideNodeKey))
			{
				FromSource = Pair.Key;
				break;
			}
		}
		if (FromSource == nullptr)
		{
			++LeftUnconnected;
			continue;
		}

		UEdGraphNode* Outside = nullptr;
		for (UEdGraphNode* Node : TargetGraph->Nodes)
		{
			if (NodeAnswersToKey(Node, Link.OutsideNodeKey))
			{
				Outside = Node;
				break;
			}
		}
		if (Outside == nullptr)
		{
			++LeftUnconnected;
			continue;
		}

		UEdGraphPin* FromPin = FindPinByName(MadeFrom[FromSource], Link.InsidePin, Link.bInsideInput);
		UEdGraphPin* ToPin = FindPinByName(Outside, Link.OutsidePin, Link.bOutsideInput);
		if (FromPin == nullptr || ToPin == nullptr)
		{
			++LeftUnconnected;
			continue;
		}

        const UEdGraphSchema* Schema = TargetGraph->GetSchema();
        // Refuse implicit conversion nodes and breaking existing connections.
        if (Schema->CanCreateConnection(FromPin, ToPin).Response != CONNECT_RESPONSE_MAKE
            || !Schema->TryCreateConnection(FromPin, ToPin)
            || !FromPin->LinkedTo.Contains(ToPin) || !ToPin->LinkedTo.Contains(FromPin))
        { ++LeftUnconnected; continue; }
		++CrossingMade;
	}

	bool bDefaultsPreserved = true;
	for (const TPair<UEdGraphNode*, UEdGraphNode*>& Pair : MadeFrom)
		bDefaultsPreserved &= PreserveCopyDefaults(Pair.Key, Pair.Value, false);

	if (!bDefaultsPreserved || LeftUnconnected || TargetGraph->Nodes.Num() != InPlan.TargetNodeCountBefore + Selected.Num())
    {
        OutError = TEXT("graph copy could not preserve defaults/planned links/node count\n") + RollbackCopy();
        return false;
    }
    FBlueprintEditorUtils::MarkBlueprintAsModified(TargetBlueprint);

	// ---- THE REPORT, FIRST LINE `changed`, AND THE UNLINKABLE LINKS NAMED RATHER THAN COUNTED -----------
	TArray<FString> Lines;
	Lines.Add(TEXT("changed"));
    Lines.Add(TEXT("compile=not_run; save=not_requested; run EditTurboMCPCompile explicitly after editing"));
	Lines.Add(FString::Printf(TEXT("copied %d node(s) from %s / %s to %s / %s"),
		MadeFrom.Num(), *InPlan.SourceAsset, *InPlan.SourceGraph, *InPlan.TargetAsset, *InPlan.TargetGraph));
	Lines.Add(FString::Printf(TEXT("target graph nodes: %d before, %d after"),
		InPlan.TargetNodeCountBefore, TargetGraph->Nodes.Num()));
	Lines.Add(FString::Printf(TEXT("internal links re-made: %d of %d"),
		InternalMade, InPlan.InternalLinks.Num()));
	Lines.Add(FString::Printf(TEXT("crossing links re-linked: %d of %d"),
		CrossingMade, InPlan.ReLinkable.Num()));

	for (const FString& Line : MadeLines)
	{
		Lines.Add(Line);
	}

	// THE UNLINKABLE LIST IS PRINTED EVEN WHEN THE PLAN HAD NONE, because a report that omits the section is
	// indistinguishable from one where nothing crossed - and this is the list a caller must not lose.
	Lines.Add(FString::Printf(TEXT("links left UNCONNECTED (%d)"), InPlan.Unlinkable.Num()));
	for (const FCrossingLink& Link : InPlan.Unlinkable)
	{
		Lines.Add(FString::Printf(TEXT("  %s:%s -> %s:%s  BECAUSE %s"),
			*Link.InsideNodeKey, *Link.InsidePin,
			*Link.OutsideNodeKey, *Link.OutsidePin, *Link.Reason));
	}

	if (LeftUnconnected > 0)
	{
		// A WIRE THE PLAN EXPECTED AND THE APPLY COULD NOT MAKE. Reported as its own count rather than folded
		// into the above, because the two have different causes: one was known before anything was written,
		// this one was discovered while writing.
		Lines.Add(FString::Printf(
			TEXT("WARNING: %d link(s) the plan expected could not be made at apply time"), LeftUnconnected));
	}

	OutReport = FString::Join(Lines, TEXT("\n"));
	return true;
}

FString FTurboMCPGraphStructure::RenderPreview(const FPlan& InPlan)
{
	TArray<FString> Lines;
	const bool bAcceptable = InPlan.bAcceptable();
	Lines.Add(bAcceptable ? TEXT("would change") : TEXT("unchanged"));

	if (InPlan.Verb == EVerb::Copy)
	{
		Lines.Add(FString::Printf(TEXT("copy: %s / %s  ->  %s / %s"),
			*InPlan.SourceAsset, *InPlan.SourceGraph, *InPlan.TargetAsset, *InPlan.TargetGraph));
	}
	else
	{
		Lines.Add(FString::Printf(TEXT("collapse: %s / %s  ->  %s '%s'"),
			*InPlan.SourceAsset, *InPlan.SourceGraph, *InPlan.MemberKind, *InPlan.MemberName));
	}

    for (const FString& Parameter : InPlan.Signature) Lines.Add(TEXT("signature: ") + Parameter);

	if (!InPlan.TargetAnchorNodeKey.IsEmpty())
	{
		Lines.Add(FString::Printf(TEXT("anchor: %s"), *InPlan.TargetAnchorNodeKey));
	}

	Lines.Add(FString::Printf(TEXT("source nodes selected: %d; destination nodes before: %d"),
		InPlan.Nodes.Num(), InPlan.TargetNodeCountBefore));

	for (const FCopiedNode& Node : InPlan.Nodes)
	{
		Lines.Add(FString::Printf(TEXT("  %s  %s"), *Node.SourceKey, *Node.ClassName));
	}

	// ---- THE THREE BOUNDARY LISTS, EACH WITH ITS OWN HEADING AND ITS OWN COUNT --------------------------
	//
	// A SILENTLY DROPPED WIRE IS THE WORST OUTCOME THIS FILE CAN PRODUCE, so `unlinkable` is printed even
	// when it is empty - an absent section and an empty one are different answers, which is `P1` applied to
	// the report itself rather than only to the numbers in it.
	Lines.Add(FString::Printf(TEXT("internal links to re-make (%d)"), InPlan.InternalLinks.Num()));
	for (const FCrossingLink& Link : InPlan.InternalLinks)
	{
		Lines.Add(FString::Printf(TEXT("  %s:%s <-> %s:%s"),
			*Link.InsideNodeKey, *Link.InsidePin, *Link.OutsideNodeKey, *Link.OutsidePin));
	}

	Lines.Add(FString::Printf(TEXT("crossing links to re-link (%d)"), InPlan.ReLinkable.Num()));
	for (const FCrossingLink& Link : InPlan.ReLinkable)
	{
		Lines.Add(FString::Printf(TEXT("  %s:%s -> %s:%s"),
			*Link.InsideNodeKey, *Link.InsidePin, *Link.OutsideNodeKey, *Link.OutsidePin));
	}

	Lines.Add(FString::Printf(TEXT("crossing links that CANNOT be re-linked and are left unconnected (%d)"),
		InPlan.Unlinkable.Num()));
	for (const FCrossingLink& Link : InPlan.Unlinkable)
	{
		Lines.Add(FString::Printf(TEXT("  %s:%s -> %s:%s  BECAUSE %s"),
			*Link.InsideNodeKey, *Link.InsidePin,
			*Link.OutsideNodeKey, *Link.OutsidePin, *Link.Reason));
	}

	if (InPlan.Missing.Num() > 0)
	{
		// ALL OR NOTHING, AND EVERY NAME GIVEN. `03_TOOLS.md`: half a block is worse than none.
		Lines.Add(FString::Printf(
			TEXT("REFUSED: the target asset does not have %d member(s) these nodes need, so NOTHING is copied:"),
			InPlan.Missing.Num()));
		for (const FMissingMember& One : InPlan.Missing)
		{
			Lines.Add(FString::Printf(TEXT("  %s '%s', needed by %s"),
				*One.Kind, *One.Name, *One.SourceKey));
		}
	}

	if (InPlan.Refusals.Num() > 0)
	{
		Lines.Add(FString::Printf(TEXT("REFUSED (%d reason(s)):"), InPlan.Refusals.Num()));
		for (const FString& Refusal : InPlan.Refusals)
		{
			Lines.Add(FString::Printf(TEXT("  %s"), *Refusal));
		}
	}

	for (const FString& Warning : InPlan.Warnings) Lines.Add(TEXT("warning: ") + Warning);

	if (InPlan.bNothingToDo)
	{
		Lines.Add(TEXT("nothing to do."));
	}

	const FString Out = FString::Join(Lines, TEXT("\n"));
	if (InPlan.Missing.IsEmpty() && InPlan.Refusals.IsEmpty())
	{
		return Out;
	}
	return TurboMCPRefuse(InPlan.Refusals.IsEmpty() ? ETurboMCPRefusal::NotFound
		: TurboMCPRefusal::FromRefusalText(FString::Join(InPlan.Refusals, TEXT("\n"))), Out);
}
