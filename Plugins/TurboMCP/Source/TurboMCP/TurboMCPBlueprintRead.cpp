// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPBlueprintRead.h"
#include "TurboMCPDescribe.h"

#include "Components/ActorComponent.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_CreateDelegate.h"
#include "K2Node_BaseMCDelegate.h"
#include "K2Node_Knot.h"
#include "K2Node_ComponentBoundEvent.h"
#include "K2Node_ActorBoundEvent.h"
#include "K2Node_Event.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_Variable.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "UObject/Class.h"
#include "UObject/UnrealType.h"
#include "WidgetBlueprint.h"

#include "TurboMCPAssetResolver.h"
#include "TurboMCPGraphText.h"
#include "TurboMCPNodeId.h"

namespace
{
    /**
     * The entry nodes that lead to each node of one graph, sorted and separated by commas.
     *
     * One walk for each entry node replaces one walk for each call node. The walk follows the execution flow, and from
     * a node to the pure nodes that give it a value.
     */
    TMap<const UEdGraphNode*, FString> FindCallerRoots(const UEdGraph& Graph)
    {
        TArray<TPair<FString, const UEdGraphNode*>> Entries;
        for (const UEdGraphNode* Node : Graph.Nodes)
            if (Node && (Node->IsA<UK2Node_Event>() || Node->IsA<UK2Node_FunctionEntry>()))
                Entries.Emplace(TurboMCPNodeId::MakeForNode(Node, true), Node);
        Entries.Sort([](const TPair<FString, const UEdGraphNode*>& A, const TPair<FString, const UEdGraphNode*>& B) { return A.Key < B.Key; });

        TMap<const UEdGraphNode*, FString> Roots;
        TArray<const UEdGraphNode*> Pending;
        TSet<const UEdGraphNode*> Seen;
        for (const TPair<FString, const UEdGraphNode*>& Entry : Entries)
        {
            Seen.Reset();
            Seen.Add(Entry.Value);
            Pending.Add(Entry.Value);
            while (!Pending.IsEmpty())
            {
                const UEdGraphNode* Node = Pending.Pop(EAllowShrinking::No);
                FString& Names = Roots.FindOrAdd(Node);
                if (!Names.IsEmpty()) Names += TEXT(", ");
                Names += Entry.Key;
                for (const UEdGraphPin* Pin : Node->Pins)
                {
                    if (!Pin) continue;
                    const bool bExec = Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec;
                    if (bExec != (Pin->Direction == EGPD_Output)) continue;
                    for (const UEdGraphPin* Linked : Pin->LinkedTo)
                    {
                        const UEdGraphNode* Other = Linked ? Linked->GetOwningNodeUnchecked() : nullptr;
                        const UK2Node* Source = bExec ? nullptr : Cast<UK2Node>(Other);
                        if (!Other || (!bExec && !(Source && Source->IsNodePure()))) continue;
                        bool bSeen = false;
                        Seen.Add(Other, &bSeen);
                        if (!bSeen) Pending.Add(Other);
                    }
                }
            }
        }
        return Roots;
    }

	/**
	 * The implemented interface that owns this function graph, or null.
	 *
	 * A function graph is in `FunctionGraphs` or in one of these interfaces. A function entry node is not a
	 * test for one: the event graph also has an entry node, for the ubergraph function of the engine.
	 */
	const FBPInterfaceDescription* InterfaceOf(const UBlueprint& InBlueprint, const UEdGraph* InGraph)
	{
		return InBlueprint.ImplementedInterfaces.FindByPredicate([InGraph](const FBPInterfaceDescription& Interface)
			{ return Interface.Graphs.Contains(InGraph); });
	}

	/** How many graph names are listed before the manifest caps. */
	constexpr int32 MaxManifestNames = 60;

	/** How many variables are printed before the list caps. */
	constexpr int32 MaxVariables = 120;

	/** How many jobs one section may take before the section says it stopped. */
	constexpr int32 MaxSectionWork = 400;

	// `DescribeVariableFlags` and `DescribeFunctionParameters` USED TO LIVE HERE, in this
	// anonymous namespace. They moved to `TurboMCPDescribe` when the JSON writer became a
	// second rendering of the same facts: a flag list and a parameter list are exactly
	// what would drift, and two spellings of one fact is the disagreement
	// `04_FORMATS.md` warns about even when both are right.
	using TurboMCPDescribe::VariableFlags;
	using TurboMCPDescribe::FunctionParameters;

	/** The asset path of a Blueprint, so every section can name it the same way. */
	FString BlueprintPath(const UBlueprint* InBlueprint)
	{
		if (InBlueprint == nullptr)
		{
			return FString();
		}
		if (const UPackage* Package = InBlueprint->GetOutermost())
		{
			return FString::Printf(TEXT("%s.%s"), *Package->GetName(), *InBlueprint->GetName());
		}
		return InBlueprint->GetPathName();
	}
}

bool FTurboMCPBlueprintRead::ParseDetail(const FString& InName, EDetail& OutDetail)
{
	const FString Name = InName.TrimStartAndEnd().ToLower();
	if (Name.IsEmpty() || Name == TEXT("manifest"))
	{
		// Manifest is the default: `03_TOOLS.md` lists it first and calls the tool
		// the main Read tool, so the cheapest useful answer is the one a caller gets
		// without thinking about it.
		OutDetail = EDetail::Manifest;
		return true;
	}
	if (Name == TEXT("signatures")) { OutDetail = EDetail::Signatures; return true; }
	if (Name == TEXT("bodies"))     { OutDetail = EDetail::Bodies;     return true; }
	if (Name == TEXT("full"))       { OutDetail = EDetail::Full;       return true; }
	return false;
}

FString FTurboMCPBlueprintRead::DetailNames()
{
	return TEXT("manifest, signatures, bodies, full");
}

bool FTurboMCPBlueprintRead::PrintsBodies(EDetail InDetail)
{
	return InDetail == EDetail::Bodies || InDetail == EDetail::Full;
}

bool FTurboMCPBlueprintRead::PrintsRelations(EDetail InDetail)
{
	return InDetail != EDetail::Manifest;
}

void FTurboMCPBlueprintRead::CollectGraphs(const UBlueprint* InBlueprint, TArray<UEdGraph*>& OutGraphs)
{
	OutGraphs.Reset();
	if (InBlueprint == nullptr)
	{
		return;
	}

	TArray<UEdGraph*> AllGraphs;
	InBlueprint->GetAllGraphs(AllGraphs);
	for (UEdGraph* EventGraph : InBlueprint->EventGraphs)
	{
		if (EventGraph)
		{
			AllGraphs.Add(EventGraph);
			EventGraph->GetAllChildrenGraphs(AllGraphs);
		}
	}
	for (UEdGraph* Graph : AllGraphs)
	{
		if (Graph) OutGraphs.AddUnique(Graph);
	}

	// A stable order, so two reads of an unchanged Blueprint give the same text.
	// The engine's own array order is not guaranteed and a reader that reorders
	// between calls is hard to compare against.
	OutGraphs.Sort([](const UEdGraph& A, const UEdGraph& B)
	{
		return A.GetName() == B.GetName()
			? A.GetPathName() < B.GetPathName() : A.GetName() < B.GetName();
	});
}

bool FTurboMCPBlueprintRead::GraphMatchesFilter(const FString& InGraphName,
	const TArray<FString>& InFilter)
{
	if (InFilter.Num() == 0)
	{
		return true;
	}
	for (const FString& Item : InFilter)
	{
		// `03_TOOLS.md`: any graph whose name contains an item matches, and case
		// does not matter.
		if (InGraphName.Contains(Item, ESearchCase::IgnoreCase))
		{
			return true;
		}
	}
	return false;
}

FString FTurboMCPBlueprintRead::DescribeVariableType(const FEdGraphPinType& InType)
{
	// The engine's own type text, so a variable and a pin describe a type the same
	// way. Reimplementing this would be a second source of truth for one format.
	return UEdGraphSchema_K2::TypeToText(InType).ToString();
}

void FTurboMCPBlueprintRead::CollectScopedDeclarations(const UBlueprint* Blueprint,
	const TArray<UEdGraph*>* Graphs, TArray<FBPVariableDescription>& Variables,
	TArray<USCS_Node*>& Components)
{
	Variables.Reset();
	Components.Reset();
	if (!Blueprint) return;
	TSet<FName> Referenced;
	if (Graphs)
	{
		const auto AddMember = [&](const FMemberReference& Reference)
		{
			const UClass* Owner = Reference.GetMemberParentClass();
			if (!Reference.IsLocalScope() && (Reference.IsSelfContext()
				|| (Owner && Owner->ClassGeneratedBy == Blueprint)))
				Referenced.Add(Reference.GetMemberName());
		};
		for (const UEdGraph* Graph : *Graphs)
		{
			if (!Graph) continue;
			for (const UEdGraphNode* Node : Graph->Nodes)
			{
				if (const UK2Node_Variable* Variable = Cast<UK2Node_Variable>(Node))
					AddMember(Variable->VariableReference);
				if (const UK2Node_BaseMCDelegate* Delegate = Cast<UK2Node_BaseMCDelegate>(Node))
					AddMember(Delegate->DelegateReference);
				if (const UK2Node_ComponentBoundEvent* Event = Cast<UK2Node_ComponentBoundEvent>(Node))
					Referenced.Add(Event->ComponentPropertyName);
			}
		}
	}
	for (const FBPVariableDescription& Variable : Blueprint->NewVariables)
		if (!Graphs || Referenced.Contains(Variable.VarName)) Variables.Add(Variable);
	if (Blueprint->SimpleConstructionScript)
		for (USCS_Node* Component : Blueprint->SimpleConstructionScript->GetAllNodes())
			if (Component && (!Graphs || Referenced.Contains(Component->GetVariableName())))
				Components.Add(Component);
}

FString FTurboMCPBlueprintRead::RenderManifest(const UBlueprint* InBlueprint, const TArray<UEdGraph*>* InGraphs)
{
	TArray<FBPVariableDescription> Variables;
	TArray<USCS_Node*> Components;
	CollectScopedDeclarations(InBlueprint, InGraphs, Variables, Components);

	if (InBlueprint == nullptr)
	{
		return FString();
	}

	TArray<UEdGraph*> Graphs;
	if (InGraphs) Graphs = *InGraphs;
	else CollectGraphs(InBlueprint, Graphs);

	FString Out = FString::Printf(TEXT("asset: %s"), *BlueprintPath(InBlueprint));
	Out += FString::Printf(TEXT("\n  class: %s"), *InBlueprint->GetClass()->GetName());

	const UClass* Parent = InBlueprint->ParentClass;
	Out += FString::Printf(TEXT("\n  parent: %s"), Parent != nullptr
		? *Parent->GetPathName() : TEXT("(none)"));

	if (InBlueprint->ImplementedInterfaces.Num() == 0)
	{
		Out += TEXT("\n  interfaces: none");
	}
	else
	{
		TArray<FString> Names;
		for (const FBPInterfaceDescription& Interface : InBlueprint->ImplementedInterfaces)
		{
			Names.Add(Interface.Interface != nullptr
				? Interface.Interface->GetPathName() : TEXT("(null)"));
		}
		Out += FString::Printf(TEXT("\n  interfaces: %s"), *FString::Join(Names, TEXT(", ")));
	}

	Out += FString::Printf(TEXT("\n  counts: %d graph(s), %d variable(s), %d component(s)"),
		Graphs.Num(), Variables.Num(),
		InBlueprint->SimpleConstructionScript != nullptr
			? Components.Num() : 0);

	// The names, because `03_TOOLS.md` asks for them at this level. Each list caps
	// and says how many were left, as `04_FORMATS.md` section 1 requires.
	Out += TEXT("\n  graphs:");
	if (Graphs.Num() == 0)
	{
		Out += TEXT(" none");
	}
	for (int32 Index = 0; Index < Graphs.Num() && Index < MaxManifestNames; ++Index)
	{
		UEdGraph* Graph = Graphs[Index];
		const TCHAR* Kind = InBlueprint->FunctionGraphs.Contains(Graph) ? TEXT("function")
			: InBlueprint->MacroGraphs.Contains(Graph) ? TEXT("macro")
			: (InBlueprint->UbergraphPages.Contains(Graph) || InBlueprint->EventGraphs.Contains(Graph))
				? TEXT("event graph") : TEXT("graph");
		Out += FString::Printf(TEXT("\n    %s [%s]"), *Graph->GetName(), Kind);
	}
	if (Graphs.Num() > MaxManifestNames)
	{
		Out += FString::Printf(TEXT("\n    (%d more; pass part of a graph name in GraphFilter to select them)"),
			Graphs.Num() - MaxManifestNames);
	}

	Out += TEXT("\n  variables:");
	if (Variables.Num() == 0)
	{
		Out += TEXT(" none");
	}
	for (int32 Index = 0; Index < Variables.Num() && Index < MaxManifestNames; ++Index)
	{
		Out += FString::Printf(TEXT("\n    %s"), *Variables[Index].VarName.ToString());
	}
	if (Variables.Num() > MaxManifestNames)
	{
		Out += FString::Printf(TEXT("\n    (%d more)"),
			Variables.Num() - MaxManifestNames);
	}

	Out += TEXT("\n  components:");
	if (InBlueprint->SimpleConstructionScript == nullptr)
	{
		Out += TEXT(" none");
	}
	else
	{
		const TArray<USCS_Node*>& Nodes = Components;
		if (Nodes.Num() == 0)
		{
			Out += TEXT(" none");
		}
		for (int32 Index = 0; Index < Nodes.Num() && Index < MaxManifestNames; ++Index)
		{
			const USCS_Node* Node = Nodes[Index];
			Out += FString::Printf(TEXT("\n    %s"),
				Node != nullptr ? *Node->GetVariableName().ToString() : TEXT("(null)"));
		}
		if (Nodes.Num() > MaxManifestNames)
		{
			Out += FString::Printf(TEXT("\n    (%d more)"), Nodes.Num() - MaxManifestNames);
		}
	}

	return Out;
}

FTurboMCPBlueprintRead::FVariableDefault FTurboMCPBlueprintRead::DescribeVariableDefault(
	const UBlueprint* InBlueprint, const FBPVariableDescription& InVariable)
{
	const FName& Category = InVariable.VarType.PinCategory;
	if (Category == UEdGraphSchema_K2::PC_MCDelegate)
	{
		return {FString(), TEXT("event dispatcher; no default")};
	}

	// A full compile moves each default to the class default object and empties the declaration, so the
	// class is the first source. Creating a CDO or compiling a Blueprint during inspection would change
	// editor state and could hide the reported value.
	const UClass* Class = InBlueprint ? InBlueprint->GeneratedClass : nullptr;
	const UObject* Defaults = Class ? Class->GetDefaultObject(false) : nullptr;
	const FProperty* Property = Defaults ? FindFProperty<FProperty>(Class, InVariable.VarName) : nullptr;
	const TCHAR* Gap = !Defaults ? TEXT("the Blueprint has no compiled class")
		: !Property ? TEXT("the compiled class does not have this variable") : nullptr;
	FEdGraphPinType CompiledType;
	if (Property && GetDefault<UEdGraphSchema_K2>()->ConvertPropertyToPinType(Property, CompiledType))
	{
		const bool bValueType = Category == UEdGraphSchema_K2::PC_Struct || Category == UEdGraphSchema_K2::PC_Byte;
		if (CompiledType.PinCategory != Category || CompiledType.ContainerType != InVariable.VarType.ContainerType
			|| (bValueType && CompiledType.PinSubCategoryObject != InVariable.VarType.PinSubCategoryObject))
		{
			Gap = TEXT("the compiled class has another type for this variable");
		}
	}
	if (Gap)
	{
		return {InVariable.DefaultValue, FString::Printf(TEXT("%sclass default unavailable; %s"),
			InVariable.DefaultValue.IsEmpty() ? TEXT("") : TEXT("declaration only; "), Gap)};
	}

	FVariableDefault Result;
	Result.bFromClass = true;
	const void* Address = Property->ContainerPtrToValuePtr<void>(Defaults);
	const FSoftObjectProperty* Soft = CastField<FSoftObjectProperty>(Property);
	if (Soft)
	{
		Result.Value = Soft->GetPropertyValue(Address).ToSoftObjectPath().ToString();
	}
	else
	{
		// The export omits a struct member that equals the given default, and an import keeps the struct default for it.
		// Without a default, the export omits each member with a zero value, so a copied text can give another struct.
		const FDefaultConstructedPropertyElement TypeDefault(Property);
		Property->ExportTextItem_Direct(Result.Value, Address, TypeDefault.GetObjAddress(), nullptr, PPF_None);
	}
	Result.Status = Soft && Result.Value.IsEmpty() ? TEXT("unset class default")
		: InBlueprint->IsUpToDate() ? TEXT("current class default")
		: InBlueprint->Status == BS_Dirty ? TEXT("class default of the last compile; the Blueprint changed after it")
		: InBlueprint->Status == BS_Error ? TEXT("class default; the last compile failed")
		: TEXT("class default; the compile state is not known");
	const FStructProperty* Struct = CastField<FStructProperty>(Property);
	if (Struct && Struct->Struct && !(Struct->Struct->StructFlags & STRUCT_Atomic))
	{
		Result.Status += TEXT("; a member that is not shown has the struct default");
	}
	constexpr int32 MaxValueChars = 512;
	if (Result.Value.Len() > MaxValueChars)
	{
		Result.Status += FString::Printf(TEXT("; first %d of %d characters"), MaxValueChars, Result.Value.Len());
		Result.Value.LeftInline(MaxValueChars);
	}
	return Result;
}

FString FTurboMCPBlueprintRead::RenderVariables(const UBlueprint* InBlueprint, const TArray<UEdGraph*>* InGraphs)
{
	TArray<FBPVariableDescription> Variables;
	TArray<USCS_Node*> Components;
	CollectScopedDeclarations(InBlueprint, InGraphs, Variables, Components);

	if (InBlueprint == nullptr)
	{
		return FString();
	}

	FString Out = FString::Printf(TEXT("\nvariables: %d"), Variables.Num());
	if (Variables.Num() == 0)
	{
		Out += TEXT("\n  none");
		return Out;
	}

	int32 Shown = 0;
	for (const FBPVariableDescription& Variable : Variables)
	{
		if (Shown >= MaxVariables)
		{
			Out += FString::Printf(TEXT("\n  (%d more variable(s) not shown)"),
				Variables.Num() - Shown);
			break;
		}
		++Shown;

		// Type text from the engine, so it matches what a pin prints.
		Out += FString::Printf(TEXT("\n  %s : %s"),
			*Variable.VarName.ToString(), *DescribeVariableType(Variable.VarType));

		// The category is `Default` when unset, which is the same word the engine's
		// own graph writer uses for an uncategorised variable.
		const FString Category = Variable.Category.IsEmpty()
			? TEXT("Default") : Variable.Category.ToString();
		Out += FString::Printf(TEXT("\n      category: %s"), *Category);

		const FVariableDefault Default = DescribeVariableDefault(InBlueprint, Variable);
		const FString DisplayValue = !Default.Value.IsEmpty() ? Default.Value
			: Default.Status == TEXT("unset class default") ? TEXT("(unset)")
			: Default.bFromClass ? TEXT("(empty)")
			: Variable.VarType.PinCategory == UEdGraphSchema_K2::PC_MCDelegate ? TEXT("(none)") : TEXT("(unavailable)");
		Out += FString::Printf(TEXT("\n      default: %s (%s)"), *DisplayValue, *Default.Status);
		if (Default.bFromClass
			&& !Variable.DefaultValue.IsEmpty() && Variable.DefaultValue != Default.Value)
		{
			Out += FString::Printf(TEXT("\n      declaration default: %s"), *Variable.DefaultValue);
		}

		Out += FString::Printf(TEXT("\n      flags: %s"), *VariableFlags(Variable));

		if (!Variable.RepNotifyFunc.IsNone())
		{
			Out += FString::Printf(TEXT("\n      rep notify: %s"), *Variable.RepNotifyFunc.ToString());
		}
	}

	return Out;
}

void FTurboMCPBlueprintRead::CollectEventsAndFunctions(const UBlueprint* InBlueprint,
	TArray<FString>& OutEvents, TArray<FString>& OutFunctions,
	const TArray<UEdGraph*>* InGraphs)
{
	OutEvents.Reset();
	OutFunctions.Reset();

	if (InBlueprint == nullptr)
	{
		return;
	}

	TArray<UEdGraph*> Graphs;
	if (InGraphs) Graphs = *InGraphs;
	else CollectGraphs(InBlueprint, Graphs);

	// Signatures are read from the real `UFunction`, not from the node.
	//
	// `GetSignatureFunction` does not exist on `UK2Node_CustomEvent`, `UK2Node_Event` or
	// `UK2Node_FunctionEntry`. The function
	// a node stands for lives on a class: an event or a custom event on the Blueprint's
	// skeleton class, or the parent's for an inherited event, and a function-entry graph
	// on the Blueprint too. Reading the reflected `UFunction` also means the signature is
	// the real one rather than something rebuilt from pins.
	const UClass* SkeletonClass = InBlueprint->SkeletonGeneratedClass != nullptr
		? InBlueprint->SkeletonGeneratedClass : InBlueprint->GeneratedClass;

	for (UEdGraph* Graph : Graphs)
	{
		// A function exists even when its entry node is missing or its body is empty.
		const FBPInterfaceDescription* const Interface = InterfaceOf(*InBlueprint, Graph);
		if (Interface != nullptr || InBlueprint->FunctionGraphs.Contains(Graph))
		{
			const UFunction* Function = SkeletonClass != nullptr
				? SkeletonClass->FindFunctionByName(Graph->GetFName()) : nullptr;
			FString Line = Graph->GetName() + (Function ? FunctionParameters(Function) : FString(TEXT(" [signature unavailable]")));
			if (Interface != nullptr)
			{
				Line += FString::Printf(TEXT(" [interface: %s]"), *GetNameSafe(Interface->Interface.Get()));
			}
			OutFunctions.Add(MoveTemp(Line));
		}
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (const UK2Node_CustomEvent* Custom = Cast<UK2Node_CustomEvent>(Node))
			{
				// A custom event's function is on the Blueprint's own class.
				const FName Name = Custom->CustomFunctionName;
				const UFunction* Function = SkeletonClass != nullptr
					? SkeletonClass->FindFunctionByName(Name) : nullptr;
				const FString Label = Name.ToString();
				OutEvents.Add(FString::Printf(TEXT("%s%s [event in graph: %s]"),
					*Label, *FunctionParameters(Function), *Graph->GetName()));
			}
			else if (const UK2Node_Event* Event = Cast<UK2Node_Event>(Node))
			{
				// An inherited event's function is on the parent class, because the
				// Blueprint does not redeclare it.
				const FName Name = Event->GetFunctionName();
				const UFunction* Function = nullptr;
				if (const UClass* Parent = InBlueprint->ParentClass)
				{
					Function = Parent->FindFunctionByName(Name);
				}
				if (Function == nullptr && SkeletonClass != nullptr)
				{
					Function = SkeletonClass->FindFunctionByName(Name);
				}
				const FString Label = Name.ToString();
				OutEvents.Add(FString::Printf(TEXT("%s%s [event in graph: %s]"),
					*Label, *FunctionParameters(Function), *Graph->GetName()));
			}

		}
	}
}

FString FTurboMCPBlueprintRead::RenderSignatures(const UBlueprint* InBlueprint,
	const TArray<UEdGraph*>* InGraphs)
{
	TArray<FBPVariableDescription> Variables;
	TArray<USCS_Node*> Components;
	CollectScopedDeclarations(InBlueprint, InGraphs, Variables, Components);

	if (InBlueprint == nullptr)
	{
		return FString();
	}

	TArray<FString> Events;
	TArray<FString> Functions;
	CollectEventsAndFunctions(InBlueprint, Events, Functions, InGraphs);

	FString Out;

	auto PrintList = [&Out](const TCHAR* InLabel, const TArray<FString>& InItems)
	{
		Out += FString::Printf(TEXT("\n%s: %d"), InLabel, InItems.Num());
		if (InItems.Num() == 0)
		{
			Out += TEXT("\n  none");
			return;
		}
		int32 Shown = 0;
		for (const FString& Item : InItems)
		{
			if (Shown >= MaxSectionWork)
			{
				Out += FString::Printf(TEXT("\n  (%d more not shown)"), InItems.Num() - Shown);
				break;
			}
			++Shown;
			Out += FString::Printf(TEXT("\n  %s"), *Item);
		}
	};

	PrintList(TEXT("events"), Events);
	PrintList(TEXT("functions"), Functions);

	// Components, with their class, because a component's class is what decides
	// which nodes can be attached to it.
	Out += TEXT("\ncomponents:");
	if (InBlueprint->SimpleConstructionScript == nullptr)
	{
		Out += TEXT("\n  none");
	}
	else
	{
		const TArray<USCS_Node*>& Nodes = Components;
		if (Nodes.Num() == 0)
		{
			Out += TEXT("\n  none");
		}
		for (const USCS_Node* Node : Nodes)
		{
			if (Node == nullptr)
			{
				continue;
			}
			const UClass* ComponentClass = Node->ComponentClass;
			Out += FString::Printf(TEXT("\n  %s : %s"),
				*Node->GetVariableName().ToString(),
				ComponentClass != nullptr ? *ComponentClass->GetName() : TEXT("(unknown class)"));
		}
	}

	return Out;
}

FString FTurboMCPBlueprintRead::RenderRelations(const UBlueprint* InBlueprint,
	const TArray<UEdGraph*>& InGraphs, int32 InTotalGraphCount,
	TArray<FString>& OutNotes, FUsageSummary& OutUsage)
{
	OutUsage = FUsageSummary();
	if (InBlueprint == nullptr)
	{
		return FString();
	}

	// The relation layer is where bugs become visible without reading bodies, so it
	// is built from the structure rather than from any text.
	//
	// call graph:  which graph calls which function
	// variable map: for each variable, which graphs read it and which write it
	// dead code:   functions nothing calls, and events nothing binds
	//
	// Assets touched and disconnected groups are reported by R-REFS and by the
	// graph text writer respectively, so they are not repeated here.

	/** graph name -> the functions it calls */
	TMap<FString, TSet<FString>> CallsByGraph;
	TMap<FString, TArray<FString>> CallerSites;
    TArray<FString> DelegateSites;
	/** variable -> the graphs that write it */
	TMap<FString, TSet<FString>> WritersByVariable;
	TMap<FString, TSet<FString>> ReferenceMutationsByVariable;
	TMap<FString, TSet<FString>> PossibleWritesByVariable;
	/** variable -> the graphs that read it */
	TMap<FString, TSet<FString>> ReadersByVariable;
	/** a function of this Blueprint, by name, for the dead-code check */
	TSet<FString> OwnFunctionNames;
	/** event and custom event names bound in the graphs */
	TSet<FString> EventNames;
	/** every function called anywhere in this Blueprint */
	TSet<FString> CalledFunctions;

	// A local or another class's same-named member is not a use of our
	// declaration. Explicit references to this Blueprint's class do count.
	const auto IsOwnMemberReference = [InBlueprint](const FMemberReference& Reference)
	{
		if (Reference.IsLocalScope()) return false;
		const UClass* OwnerClass = Reference.GetMemberParentClass();
		return Reference.IsSelfContext() || (OwnerClass && OwnerClass->ClassGeneratedBy == InBlueprint);
	};
	const auto SortedGraphNames = [](const TSet<FString>* Names)
	{
		if (!Names || Names->IsEmpty()) return FString(TEXT("nothing"));
		TArray<FString> Ordered = Names->Array();
		Ordered.Sort();
		return FString::Join(Ordered, TEXT(", "));
	};

	int32 NodesScanned = 0;

	for (UEdGraph* Graph : InGraphs)
	{
		const FString GraphName = Graph->GetName();

		const TMap<const UEdGraphNode*, FString> RootsByNode = FindCallerRoots(*Graph);
		const auto CallerRoots = [&RootsByNode](const UEdGraphNode* InNode)
		{
			const FString* Names = RootsByNode.Find(InNode);
			return Names ? *Names : FString(TEXT("no static entry path found"));
		};

		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node == nullptr)
			{
				continue;
			}
			++NodesScanned;
            if (const UK2Node_BaseMCDelegate* Dispatcher = Cast<UK2Node_BaseMCDelegate>(Node))
            {
                const FString Member = Dispatcher->GetPropertyName().ToString();
                // Calls, binds and removals all reference the dispatcher, even
                // though they are not VariableGet nodes. Do not count another
                // object's same-named member as use of this Blueprint's member.
                if (IsOwnMemberReference(Dispatcher->DelegateReference) && !Dispatcher->GetPropertyName().IsNone())
                    ReadersByVariable.FindOrAdd(Member).Add(GraphName);
                DelegateSites.Add(FString::Printf(TEXT("dispatcher reference %s; operation=%s; self=%s; node=%s; runtime invocation not inferred"),
                    *Member, *Node->GetClass()->GetName(), Dispatcher->DelegateReference.IsSelfContext() ? TEXT("true") : TEXT("false"), *TurboMCPNodeId::MakeForNode(Node, true)));
            }

            if(const UK2Node_ComponentBoundEvent* ComponentBound=Cast<UK2Node_ComponentBoundEvent>(Node))
                DelegateSites.Add(FString::Printf(TEXT("component/widget %s.%s (owner class=%s) -> event %s; declared automatic binding, runtime invocation not inferred"),
                    *ComponentBound->ComponentPropertyName.ToString(),*ComponentBound->DelegatePropertyName.ToString(),
                    *GetPathNameSafe(ComponentBound->DelegateOwnerClass.Get()),*TurboMCPNodeId::MakeForNode(Node,true)));
            else if(const UK2Node_ActorBoundEvent* ActorBound=Cast<UK2Node_ActorBoundEvent>(Node))
                DelegateSites.Add(FString::Printf(TEXT("actor %s.%s (owner class=%s) -> event %s; declared automatic binding, runtime invocation not inferred"),
                    *GetPathNameSafe(ActorBound->EventOwner.Get()),*ActorBound->DelegatePropertyName.ToString(),
                    *GetPathNameSafe(ActorBound->DelegateOwnerClass.Get()),*TurboMCPNodeId::MakeForNode(Node,true)));
            FString DelegateTarget;
            bool OwnDelegateTarget=false;
            if(const UK2Node_CreateDelegate* Delegate=Cast<UK2Node_CreateDelegate>(Node))
            {
                UClass* Scope=Delegate->GetScopeClass();
                const FName Function=Delegate->GetFunctionName();
                if(!Function.IsNone())
                {
                    DelegateTarget=(Scope?Scope->GetPathName():TEXT("[unresolved object class]"))+TEXT(".")+Function.ToString();
                    OwnDelegateTarget=Scope && Scope->ClassGeneratedBy==InBlueprint;
                }
            }
            else if(const UK2Node_CustomEvent* Event=Cast<UK2Node_CustomEvent>(Node))
            { DelegateTarget=InBlueprint->GetPathName()+TEXT(".")+Event->CustomFunctionName.ToString(); OwnDelegateTarget=true; }
            if(!DelegateTarget.IsEmpty())
                for(const UEdGraphPin* P:Node->Pins) if(P && P->Direction==EGPD_Output && P->PinType.PinCategory==UEdGraphSchema_K2::PC_Delegate)
                {
                    TArray<const UEdGraphPin*> Pending;
                    for(const UEdGraphPin* Linked:P->LinkedTo) Pending.Add(Linked);
                    TSet<const UEdGraphPin*> Visited;
                    bool ThroughReroute=false;
                    for(int32 Cursor=0;Cursor<Pending.Num();++Cursor)
                    {
                        const UEdGraphPin* Consumer=Pending[Cursor];
                        if(!Consumer || !Consumer->GetOwningNodeUnchecked() || Visited.Contains(Consumer)) continue;
                        Visited.Add(Consumer);
                        if(const UK2Node_Knot* Knot=Cast<UK2Node_Knot>(Consumer->GetOwningNodeUnchecked()))
                        {
                            ThroughReroute=true;
                            for(const UEdGraphPin* K:Knot->Pins) if(K && K->Direction==EGPD_Output)
                                for(const UEdGraphPin* Next:K->LinkedTo) Pending.Add(Next);
                            continue;
                        }
                        DelegateSites.Add(FString::Printf(TEXT("%s bound via %s.%s -> %s.%s; binding entry=%s; runtime invocation not inferred"),
                            *DelegateTarget,*TurboMCPNodeId::MakeForNode(Node,true),*P->PinName.ToString(),
                            *TurboMCPNodeId::MakeForNode(Consumer->GetOwningNodeUnchecked(),true),*Consumer->PinName.ToString(),*CallerRoots(Consumer->GetOwningNodeUnchecked())));
                        if(OwnDelegateTarget)
                            if(const UK2Node_CreateDelegate* Delegate=Cast<UK2Node_CreateDelegate>(Node)) CalledFunctions.Add(Delegate->GetFunctionName().ToString());
                    }
                    if(ThroughReroute) DelegateSites.Add(TEXT("reroute traversal: ")+TurboMCPNodeId::MakeForNode(Node,true)+TEXT(".")+P->PinName.ToString()
                        +TEXT("; transparent knots followed with cycle detection; dynamic storage/dispatch is not inferred"));
                }



			if (const UK2Node_CallFunction* Call = Cast<UK2Node_CallFunction>(Node))
			{
				const FString FunctionName = Call->GetFunctionName().ToString();
				if (!FunctionName.IsEmpty())
				{
					CallsByGraph.FindOrAdd(GraphName).Add(FunctionName);
					const UFunction* Target = Call->GetTargetFunction();
                    const UClass* Owner = Target ? Target->GetOuterUClass() : nullptr;
                    if (Call->FunctionReference.IsSelfContext() || (Owner && Owner->ClassGeneratedBy == InBlueprint)) CalledFunctions.Add(FunctionName);
                    const FString TargetName = Target ? Target->GetPathName() : FunctionName + TEXT(" [unresolved owner]");
                    CallerSites.FindOrAdd(TargetName).Add(FString::Printf(TEXT("graph=%s node=%s entry=%s"),
                        *GraphName, *TurboMCPNodeId::MakeForNode(Node, true), *CallerRoots(Node)));
				}
			}
			else if (const UK2Node_VariableSet* Set = Cast<UK2Node_VariableSet>(Node))
			{
				const FString VariableName = Set->GetVarName().ToString();
				if (IsOwnMemberReference(Set->VariableReference))
					WritersByVariable.FindOrAdd(VariableName).Add(GraphName);
			}
			else if (const UK2Node_VariableGet* Get = Cast<UK2Node_VariableGet>(Node))
			{
				const FString VariableName = Get->GetVarName().ToString();
				if (IsOwnMemberReference(Get->VariableReference))
				{
					ReadersByVariable.FindOrAdd(VariableName).Add(GraphName);
					// Reroutes preserve the source reference. Do not follow arbitrary
					// value-producing nodes: their outputs may be copies, not aliases.
					TArray<const UEdGraphPin*> Pending;
					TSet<const UEdGraphPin*> Visited;
					for (const UEdGraphPin* Pin : Get->Pins)
						if (Pin && Pin->Direction == EGPD_Output)
							for (const UEdGraphPin* Linked : Pin->LinkedTo) Pending.Add(Linked);
					while (!Pending.IsEmpty())
					{
						const UEdGraphPin* Input = Pending.Pop(EAllowShrinking::No);
						if (!Input || Visited.Contains(Input) || Input->Direction != EGPD_Input) continue;
						Visited.Add(Input);
						const UEdGraphNode* Consumer = Input->GetOwningNodeUnchecked();
						if (const UK2Node_Knot* Knot = Cast<UK2Node_Knot>(Consumer))
						{
							for (const UEdGraphPin* Pin : Knot->Pins)
								if (Pin && Pin->Direction == EGPD_Output)
									for (const UEdGraphPin* Linked : Pin->LinkedTo) Pending.Add(Linked);
							continue;
						}
						const UK2Node_CallFunction* ReferenceCall = Cast<UK2Node_CallFunction>(Consumer);
						const UFunction* Function = ReferenceCall ? ReferenceCall->GetTargetFunction() : nullptr;
						const FProperty* Parameter = Function ? FindFProperty<FProperty>(Function, Input->PinName) : nullptr;
						if (!Parameter) continue;
						const FString OwnerPath = Function->GetOuterUClass()->GetPathName();
						const FName FunctionName = Function->GetFName();
						const bool bMutableReference = Parameter->HasAnyPropertyFlags(CPF_ReferenceParm)
							&& !Parameter->HasAnyPropertyFlags(CPF_ConstParm);
						const bool bArrayMutation = OwnerPath == TEXT("/Script/Engine.KismetArrayLibrary")
							&& Input->PinName == TEXT("TargetArray") && CastField<FArrayProperty>(Parameter) && bMutableReference;
						// Map/set custom thunks mutate targets declared const in their
						// C++ stubs. Resolve these exact stock operations before applying
						// the normal const-reference exclusion; never infer from display names.
						const bool bMapMutation = OwnerPath == TEXT("/Script/Engine.BlueprintMapLibrary")
							&& Input->PinName == TEXT("TargetMap") && CastField<FMapProperty>(Parameter)
							&& (FunctionName == TEXT("Map_Add") || FunctionName == TEXT("Map_Remove") || FunctionName == TEXT("Map_Clear"));
						const bool bSetMutation = OwnerPath == TEXT("/Script/Engine.BlueprintSetLibrary")
							&& Input->PinName == TEXT("TargetSet") && CastField<FSetProperty>(Parameter)
							&& (FunctionName == TEXT("Set_Add") || FunctionName == TEXT("Set_AddItems")
								|| FunctionName == TEXT("Set_Remove") || FunctionName == TEXT("Set_RemoveItems") || FunctionName == TEXT("Set_Clear"));
						const bool bKnownMutation = bArrayMutation || bMapMutation || bSetMutation;
						if (!bKnownMutation && !bMutableReference) continue;
						auto& Sites = bKnownMutation ? ReferenceMutationsByVariable : PossibleWritesByVariable;
						Sites.FindOrAdd(VariableName).Add(GraphName + TEXT(" -> ") + Function->GetName());
					}
				}
			}
			else if (const UK2Node_CustomEvent* Custom = Cast<UK2Node_CustomEvent>(Node))
			{
				EventNames.Add(Custom->CustomFunctionName.ToString());
			}
			else if (const UK2Node_Event* Event = Cast<UK2Node_Event>(Node))
			{
				EventNames.Add(Event->GetFunctionName().ToString());
			}
			else if (Node->IsA<UK2Node_FunctionEntry>())
			{
				// Only a real function graph contributes a function here. The event
				// graph also holds a function entry, for the ubergraph function the
				// engine generates, and counting it made every event appear as a
				// function that nothing calls.
				if (InBlueprint->FunctionGraphs.Contains(Graph) || InterfaceOf(*InBlueprint, Graph) != nullptr)
				{
					OwnFunctionNames.Add(GraphName);
				}
			}
		}
	}

	// Replication calls a RepNotify function, so no node shows this reference.
	for (const FBPVariableDescription& Variable : InBlueprint->NewVariables)
	{
		if (!Variable.RepNotifyFunc.IsNone())
		{
			CalledFunctions.Add(Variable.RepNotifyFunc.ToString());
		}
	}

#if WITH_EDITORONLY_DATA
	if (const UWidgetBlueprint* WidgetBlueprint = InGraphs.Num() == InTotalGraphCount
		? Cast<UWidgetBlueprint>(InBlueprint) : nullptr)
	{
		for (const FDelegateEditorBinding& Binding : WidgetBlueprint->Bindings)
		{
			const FString Site = FString::Printf(TEXT("widget binding %s.%s"), *Binding.ObjectName, *Binding.PropertyName.ToString());
			FName BoundFunction = Binding.FunctionName;
			if (Binding.Kind == EBindingKind::Function && Binding.MemberGuid.IsValid())
			{
				// Match the engine's GUID-based rename resolution without compiling.
				BoundFunction = WidgetBlueprint->SkeletonGeneratedClass
					? UBlueprint::GetFieldNameFromClassByGuid<UFunction>(WidgetBlueprint->SkeletonGeneratedClass, Binding.MemberGuid) : NAME_None;
			}
			if (Binding.Kind == EBindingKind::Function && !BoundFunction.IsNone())
				CalledFunctions.Add(BoundFunction.ToString());
			if (Binding.Kind == EBindingKind::Property && Binding.SourcePath.IsEmpty() && !Binding.SourceProperty.IsNone())
				ReadersByVariable.FindOrAdd(Binding.SourceProperty.ToString()).Add(Site);
			for (const FEditorPropertyPathSegment& Segment : Binding.SourcePath.Segments)
			{
				const FFieldVariant Member = Segment.GetMember();
				if (const UFunction* Function = Cast<UFunction>(Member.ToUObject()))
				{
					const UClass* OwnerClass = Function->GetOuterUClass();
					if (OwnerClass && OwnerClass->ClassGeneratedBy == InBlueprint)
						CalledFunctions.Add(Function->GetName());
				}
				else if (const FProperty* Property = CastField<FProperty>(Member.ToField()))
				{
					const UClass* OwnerClass = Property->GetOwnerClass();
					if (OwnerClass && OwnerClass->ClassGeneratedBy == InBlueprint)
						ReadersByVariable.FindOrAdd(Property->GetName()).Add(Site);
				}
			}
			DelegateSites.Add(FString::Printf(TEXT("%s -> function=%s sourceProperty=%s sourcePath=%s; asset-wide designer declaration, validity/runtime invocation not inferred"),
				*Site, *BoundFunction.ToString(), *Binding.SourceProperty.ToString(), *Binding.SourcePath.GetDisplayText().ToString()));
		}
	}
#endif

	FString Out;

	// The filter narrows the graphs the relations were collected from, so the
	// relations have to say which graphs they cover. Without this, filtering to one
	// graph and seeing a variable listed as "read by: nothing" reads as "this
	// Blueprint never reads it", which is a different and wrong statement.
	if (InTotalGraphCount > InGraphs.Num())
	{
		Out += FString::Printf(
			TEXT("\n; NOTE: a graph filter is active, so these relations cover the %d ")
			TEXT("matching graph(s) out of %d. A variable or function may be used in a ")
			TEXT("graph the filter excluded. Drop the filter for the whole Blueprint."),
			InGraphs.Num(), InTotalGraphCount);
	}

	// Call graph. Printed per graph and sorted, so two reads of an unchanged
	// Blueprint give the same text.
	Out += FString::Printf(TEXT("\ncall graph: %d graph(s) that call something"), CallsByGraph.Num());
	if (CallsByGraph.Num() == 0)
	{
		Out += TEXT("\n  none");
	}
	else
	{
		TArray<FString> GraphNames;
		CallsByGraph.GetKeys(GraphNames);
		GraphNames.Sort();

		for (const FString& GraphName : GraphNames)
		{
			TArray<FString> Targets = CallsByGraph[GraphName].Array();
			Targets.Sort();
			Out += FString::Printf(TEXT("\n  %s -> %s"),
				*GraphName, *FString::Join(Targets, TEXT(", ")));
		}
	}

    Out += FString::Printf(TEXT("\ncallers (scanned scope: %d/%d graphs; static calls only):"), InGraphs.Num(), InTotalGraphCount);
    TArray<FString> Callees; CallerSites.GetKeys(Callees); Callees.Sort();
    if (Callees.IsEmpty()) Out += TEXT("\n  none found");
    for (const FString& Callee : Callees)
    {
        Out += TEXT("\n  ") + Callee;
        TArray<FString>& Sites = CallerSites[Callee]; Sites.Sort();
        for (const FString& Site : Sites) Out += TEXT("\n    called from: ") + Site;
    }

    DelegateSites.Sort();
    Out += FString::Printf(TEXT("\ndelegate binding sites (scanned scope: %d/%d graphs; graph references; designer bindings included only for whole-asset reads; not proof of runtime invocation):"), InGraphs.Num(), InTotalGraphCount);
    if(DelegateSites.IsEmpty()) Out += TEXT("\n  none found");
    for(const FString& Site:DelegateSites) Out += TEXT("\n  ")+Site;

	// Variable map, in the Blueprint's own variable order so it matches the
	// variables section above.
	Out += TEXT("\nvariable map (selected graph references; mutation sites are not proof of execution or a changed value; reference tracing follows reroutes only; whole-asset reads also include unreferenced declarations):");
	if (InBlueprint->NewVariables.Num() == 0)
	{
		Out += TEXT("\n  none");
	}
	for (const FBPVariableDescription& Variable : InBlueprint->NewVariables)
	{
		const FString Name = Variable.VarName.ToString();

		const TSet<FString>* Writers = WritersByVariable.Find(Name);
		const TSet<FString>* Readers = ReadersByVariable.Find(Name);
		const TSet<FString>* Mutations = ReferenceMutationsByVariable.Find(Name);
		const TSet<FString>* PossibleWrites = PossibleWritesByVariable.Find(Name);
		if (InGraphs.Num() < InTotalGraphCount && !Writers && !Readers) continue;
		if (InGraphs.Num() == InTotalGraphCount && (!Readers || Readers->Num() == 0))
			OutUsage.VariablesWithoutReadReferences.Add(Name);

		// A variable nothing touches is a fact worth printing, and it is the kind
		// of thing that is obvious here and invisible in a body.
		const FString WriteText = SortedGraphNames(Writers);
		const FString ReadText = SortedGraphNames(Readers);

		Out += FString::Printf(TEXT("\n  %s"), *Name);
		Out += FString::Printf(TEXT("\n      read by:  %s"), *ReadText);
		Out += FString::Printf(TEXT("\n      explicit setters: %s"), *WriteText);
		if (Mutations) Out += TEXT("\n      container mutation sites: ") + SortedGraphNames(Mutations);
		if (PossibleWrites) Out += TEXT("\n      possible reference writes: ") + SortedGraphNames(PossibleWrites);

		if ((Writers == nullptr || Writers->Num() == 0)
			&& (Readers == nullptr || Readers->Num() == 0))
		{
			Out += TEXT("\n      ; no direct read/reference or write found in scanned graphs; external, native and dynamic uses are not excluded");
		}
		else if ((!Writers || Writers->IsEmpty()) && !Mutations && !PossibleWrites)
		{
			Out += TEXT("\n      ; no direct write found in scanned graphs; external/native writes and instance overrides may change the value");
		}
	}

	// Dead code. Only functions of this Blueprint are checked, and an event is
	// reported as unbound rather than dead, because an event is called by the
	// engine and not by a node.
	TArray<FString> ExternalEntries;
	TArray<FString> Uncalled;
	for (const FString& FunctionName : OwnFunctionNames)
	{
		const FName EntryName(*FunctionName);
		const UFunction* ParentFunction = InBlueprint->ParentClass
			? InBlueprint->ParentClass->FindFunctionByName(EntryName) : nullptr;
		bool bInterfaceEntry = false;
		for (const FBPInterfaceDescription& Interface : InBlueprint->ImplementedInterfaces)
		{
			if (Interface.Interface && Interface.Interface->FindFunctionByName(EntryName))
			{
				bInterfaceEntry = true;
				break;
			}
		}
		if (ParentFunction || bInterfaceEntry)
		{
			ExternalEntries.Add(FString::Printf(TEXT("%s (%s; possible external entry, runtime use not established)"), *FunctionName,
				bInterfaceEntry ? TEXT("interface contract") : TEXT("inherited function/override")));
		}
		else if (InGraphs.Num() == InTotalGraphCount && !CalledFunctions.Contains(FunctionName))
		{
			Uncalled.Add(FunctionName);
		}
	}
	Uncalled.Sort();
	OutUsage.FunctionsWithoutReferences = Uncalled;
	OutUsage.GraphsScanned = InGraphs.Num();
	OutUsage.VariablesScanned = InBlueprint->NewVariables.Num();
	OutUsage.FunctionsScanned = OwnFunctionNames.Num();
	// Lint must never interpret a filtered scan as complete asset-wide usage evidence.
	OutUsage.bCollected = InGraphs.Num() == InTotalGraphCount;

	Out += InGraphs.Num() < InTotalGraphCount
		? TEXT("\nfunctions without static references: not evaluated for a filtered read")
		: TEXT("\nfunctions with no static reference in this Blueprint's graphs (external, native and dynamic calls not scanned):");
	if (Uncalled.Num() == 0 && InGraphs.Num() == InTotalGraphCount)
	{
		Out += TEXT(" none");
	}
	for (const FString& FunctionName : Uncalled)
	{
		Out += FString::Printf(TEXT("\n  %s"), *FunctionName);
	}
	ExternalEntries.Sort();
	Out += FString::Printf(TEXT("\npossible external function entries: %d"), ExternalEntries.Num());
	for (const FString& Entry : ExternalEntries) Out += TEXT("\n  ") + Entry;

	Out += FString::Printf(TEXT("\nevent declarations (not proof of binding or invocation): %d"), EventNames.Num());
	if (EventNames.Num() == 0)
	{
		Out += TEXT(" none");
	}
	else
	{
		TArray<FString> Sorted = EventNames.Array();
		Sorted.Sort();
		Out += FString::Printf(TEXT("\n  %s"), *FString::Join(Sorted, TEXT(", ")));
	}

	if (NodesScanned == 0)
	{
		// `P1`: a section that examined nothing says so, rather than looking like a
		// Blueprint with no relations.
		Out += TEXT("\n  note: no nodes were scanned, so nothing here was checked.");
	}

	return Out;
}

FString FTurboMCPBlueprintRead::RenderBodies(const UBlueprint* InBlueprint,
	const TArray<UEdGraph*>& InGraphs, EDetail InDetail, TArray<FString>& OutNotes)
{
	if (InBlueprint == nullptr)
	{
		return FString();
	}

	FString Out = FString::Printf(TEXT("\nbodies: %d graph(s)"), InGraphs.Num());

	if (InGraphs.Num() == 0)
	{
		// A filter that matched nothing is not an error, but it must say so and
		// name the real graphs (`P7`), rather than printing an empty section.
		Out += TEXT("\n  no graph matched the filter.");
		TArray<UEdGraph*> All;
		CollectGraphs(InBlueprint, All);
		TArray<FString> Names;
		for (const UEdGraph* Graph : All)
		{
			Names.Add(Graph->GetName());
		}
		Out += FString::Printf(TEXT("\n  the graphs are: %s"),
			Names.Num() > 0 ? *FString::Join(Names, TEXT(", ")) : TEXT("(none)"));
		return Out;
	}

	const FString AssetPath = BlueprintPath(InBlueprint);

	// The graph text writer is the same one R-GRAPH-LOAD uses, so the two tools
	// cannot print a graph differently.
	const FTurboMCPGraphText Writer;
	const FTurboMCPGraphText::EDetail GraphDetail = InDetail == EDetail::Full
		? FTurboMCPGraphText::EDetail::Full
		: FTurboMCPGraphText::EDetail::Bodies;

	for (UEdGraph* Graph : InGraphs)
	{
		Out += FString::Printf(TEXT("\n\n; ---- %s ----"), *Graph->GetName());
		Out += TEXT("\n")
			+ Writer.Render(Graph, GraphDetail, AssetPath, OutNotes);
	}

	return Out;
}

FTurboMCPBlueprintRead::FResult FTurboMCPBlueprintRead::Read(
	const UBlueprint* InBlueprint, const FRequest& InRequest)
{
	FResult Result;
	Result.DetailUsed = InRequest.Detail;

	if (InBlueprint == nullptr)
	{
		Result.Text = TEXT("error: no Blueprint to read.");
		return Result;
	}

	TArray<UEdGraph*> AllGraphs;
	CollectGraphs(InBlueprint, AllGraphs);

	// All graph-dependent sections use the same selected graph set.
	TArray<UEdGraph*> Graphs;
	for (UEdGraph* Graph : AllGraphs)
	{
		if (GraphMatchesFilter(Graph->GetName(), InRequest.GraphFilter))
		{
			Graphs.Add(Graph);
		}
	}

	// A filter that matched nothing is refused rather than returning an empty
	// read, because an empty answer looks like "this Blueprint has nothing" when
	// the truth is "your filter is wrong".
	if (InRequest.GraphFilter.Num() > 0 && Graphs.Num() == 0)
	{
		TArray<FString> Names;
		for (const UEdGraph* Graph : AllGraphs)
		{
			Names.Add(Graph->GetName());
		}
		Result.Text = FString::Printf(
			TEXT("error: no graph in %s matches '%s'. Its graphs are: %s"),
			*BlueprintPath(InBlueprint),
			*FString::Join(InRequest.GraphFilter, TEXT(", ")),
			Names.Num() > 0 ? *FString::Join(Names, TEXT(", ")) : TEXT("(none)"));
		return Result;
	}

	// Build the requested detail once. Budget refusal never substitutes a manifest.
	Result.Text = FString::Printf(TEXT("read: %s"), *BlueprintPath(InBlueprint));

	if (!InRequest.GraphFilter.IsEmpty())
		Result.Text += TEXT("\nscope: selected graphs and directly referenced declarations; identity, parent and interfaces describe the asset.");
	Result.Text += TEXT("\n") + RenderManifest(InBlueprint, InRequest.GraphFilter.IsEmpty() ? nullptr : &Graphs);

	if (InRequest.Detail != EDetail::Manifest)
	{
		Result.Text += TEXT("\n") + RenderVariables(InBlueprint, InRequest.GraphFilter.IsEmpty() ? nullptr : &Graphs);
		Result.Text += TEXT("\n") + RenderSignatures(InBlueprint, InRequest.GraphFilter.IsEmpty() ? nullptr : &Graphs);
		Result.Text += TEXT("\n") + RenderRelations(InBlueprint, Graphs, AllGraphs.Num(), Result.Notes, Result.Usage);
	}

	if (PrintsBodies(InRequest.Detail))
	{
		Result.Text += RenderBodies(InBlueprint, Graphs, InRequest.Detail, Result.Notes);
	}

	if (Result.Notes.Num() > 0)
	{
		Result.Text += FString::Printf(
			TEXT("\n\n; %d item(s) could not be printed in full:"), Result.Notes.Num());
		for (const FString& Note : Result.Notes)
		{
			Result.Text += FString::Printf(TEXT("\n%s"), *Note);
		}
	}

	// Refuse an oversized document without substituting a different detail level.
	// Count diagnostic notes too, so the required size describes the actual document.
	if (InRequest.TokenBudgetChars > 0 && Result.Text.Len() > InRequest.TokenBudgetChars)
	{
		const TCHAR* DetailName = InRequest.Detail == EDetail::Full ? TEXT("full")
			: InRequest.Detail == EDetail::Bodies ? TEXT("bodies")
			: InRequest.Detail == EDetail::Signatures ? TEXT("signatures") : TEXT("manifest");
		Result.Text = FString::Printf(
			TEXT("error: %s at requested detail '%s' requires %d characters; TokenBudget is %d. ")
			TEXT("The requested document was not returned or downgraded. Raise TokenBudget to the required size, ")
			TEXT("narrow GraphFilter, or use ReadTurboMCPGraphLoad for a paged graph read. ")
			TEXT("TokenBudget applies per asset and does not enforce a hard response limit."),
			*BlueprintPath(InBlueprint), DetailName, Result.Text.Len(), InRequest.TokenBudgetChars);
	}

	return Result;
}
