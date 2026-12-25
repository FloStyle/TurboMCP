// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPNodeId.h"
#include "BlueprintActionDatabase.h"
#include "BlueprintNodeSpawner.h"
#include "K2Node_DynamicCast.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_MakeStruct.h"
#include "K2Node_BreakStruct.h"

#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraphNode_Comment.h"
#include "Engine/Blueprint.h"
#include "K2Node.h"
#include "K2Node_CallParentFunction.h"
#include "K2Node_CallFunction.h"
#include "K2Node_PromotableOperator.h"
#include "BlueprintTypePromotion.h"
#include "UObject/Class.h"
#include "UObject/UnrealType.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_AddDelegate.h"
#include "K2Node_AssignDelegate.h"
#include "K2Node_BaseMCDelegate.h"
#include "K2Node_CallDelegate.h"
#include "K2Node_ClearDelegate.h"
#include "K2Node_ComponentBoundEvent.h"
#include "K2Node_RemoveDelegate.h"
#include "K2Node_FunctionResult.h"
#include "K2Node_Variable.h"
#include "K2Node_VariableGet.h"
#include "WidgetBlueprint.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Widget.h"
#include "K2Node_VariableSet.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Misc/Char.h"
#include "Misc/Guid.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	int32 FindLastUnquotedColon(const FString& InText)
	{
		bool bInsideQuotes = false;
		for (int32 Index = InText.Len() - 1; Index >= 0; --Index)
		{
			if (InText[Index] == TEXT('"'))
			{
				bInsideQuotes = !bInsideQuotes;
			}
			else if (InText[Index] == TEXT(':') && !bInsideQuotes)
			{
				return Index;
			}
		}
		return INDEX_NONE;
	}

	int32 FindFirstUnquotedColon(const FString& InText)
	{
		bool bInsideQuotes = false;
		for (int32 Index = 0; Index < InText.Len(); ++Index)
		{
			if (InText[Index] == TEXT('"'))
			{
				bInsideQuotes = !bInsideQuotes;
			}
			else if (InText[Index] == TEXT(':') && !bInsideQuotes)
			{
				return Index;
			}
		}
		return INDEX_NONE;
	}
}

namespace TurboMCPNodeId
{
	FString MakeKey(const FGuid& InGuid, int32 InDigits)
	{
		// DigitsLower rather than Digits: `3.1` requires lower case, and the
		// engine's other formats are upper case.
		const FString Full = InGuid.ToString(EGuidFormats::DigitsLower);

		if (InDigits <= 0)
		{
			InDigits = StandardKeyDigits;
		}
		if (InDigits >= Full.Len())
		{
			return Full;
		}
		return Full.Left(InDigits);
	}

	FString Make(const FString& InAssetPath, const FString& InGraphName,
		const FGuid& InNodeGuid, bool bLongForm, int32 InDigits)
	{
		if (InAssetPath.IsEmpty() || InGraphName.IsEmpty())
		{
			// A partial ID would resolve to the wrong node or to none, so an
			// unusable input produces an empty ID the caller must refuse on.
			return FString();
		}

		// `3.1`: the AssetName is the asset's own name in full, and the long form
		// is the full object path. A caller passing the object path is reduced
		// here rather than being trusted, so both spellings give one ID.
		FString AssetPart = InAssetPath;
		if (!bLongForm)
		{
			int32 LastDot = INDEX_NONE;
			if (AssetPart.FindLastChar(TEXT('.'), LastDot))
			{
				AssetPart = AssetPart.Mid(LastDot + 1);
			}
			int32 LastSlash = INDEX_NONE;
			if (AssetPart.FindLastChar(TEXT('/'), LastSlash))
			{
				AssetPart = AssetPart.Mid(LastSlash + 1);
			}
		}

		// `3.1` says to quote the graph name if it has spaces. The separators of an ID and
		// of an ID list need the same treatment, so the ID can be read back unambiguously.
		int32 Special = INDEX_NONE;
		const bool bQuote = InGraphName.FindChar(TEXT(' '), Special) || InGraphName.FindChar(TEXT(':'), Special)
			|| InGraphName.FindChar(TEXT(','), Special) || InGraphName.FindChar(TEXT('|'), Special)
			|| InGraphName.FindChar(TEXT('"'), Special);
		// A doubled quote keeps the quotes balanced, so a scan for separators needs no escape rule.
		const FString GraphPart = bQuote
			? TEXT("\"") + InGraphName.Replace(TEXT("\""), TEXT("\"\"")) + TEXT("\"") : InGraphName;

		return FString::Printf(TEXT("%s:%s:%s"), *AssetPart, *GraphPart,
			*MakeKey(InNodeGuid, InDigits));
	}

	FString MakeForNode(const UEdGraphNode* InNode, bool bLongForm)
	{
		if (InNode == nullptr)
		{
			return FString();
		}

		const UEdGraph* Graph = InNode->GetGraph();
		if (Graph == nullptr)
		{
			// A node with no graph cannot be addressed, because the ID carries the
			// graph name. Returning an empty ID makes the caller refuse rather
			// than print something that will not resolve later.
			return FString();
		}

		const UObject* Asset = GetGraphAsset(Graph);
		if (Asset == nullptr)
		{
			return FString();
		}

		FString AssetPath = Asset->GetPathName();
		if (bLongForm)
		{
			if (const UPackage* Package = Asset->GetOutermost())
			{
				AssetPath = FString::Printf(TEXT("%s.%s"), *Package->GetName(),
					*Asset->GetName());
			}
		}

		const int32 Digits = UniqueKeyDigits(Graph, InNode->NodeGuid);
		return Make(AssetPath, Graph->GetName(), InNode->NodeGuid, bLongForm, Digits);
	}

	const UObject* GetGraphAsset(const UEdGraph* InGraph)
	{
		if (InGraph == nullptr)
		{
			return nullptr;
		}
		// A collapsed graph's direct outer is its composite node. An ID that named
		// that node could not be resolved by any tool, so the Blueprint is used.
		if (const UBlueprint* Blueprint = InGraph->GetTypedOuter<UBlueprint>())
		{
			return Blueprint;
		}
		return InGraph->GetOuter();
	}

	FParsed Parse(const FString& InId)
	{
		FParsed Result;
		if (InId.IsEmpty())
		{
			return Result;
		}

		// Split from the right, so a quoted colon in a graph name cannot steal
		// the node key. Separators inside quotes are part of the graph name.
		FString Remainder = InId;

		const int32 LastColon = FindLastUnquotedColon(Remainder);
		if (LastColon == INDEX_NONE)
		{
			// One part only. It can only be an asset.
			Result.AssetName = Remainder;
			Result.bIsLongForm = Remainder.StartsWith(TEXT("/"));
			return Result;
		}

		Result.NodeKey = Remainder.Mid(LastColon + 1).TrimStartAndEnd();
		Remainder = Remainder.Left(LastColon);

		// The asset name never contains a colon, so the first unquoted colon in
		// what is left separates the asset from the graph.
		const int32 AssetEnd = FindFirstUnquotedColon(Remainder);
		if (AssetEnd != INDEX_NONE)
		{
			Result.GraphName = Remainder.Mid(AssetEnd + 1);
			Remainder = Remainder.Left(AssetEnd);
		}
		else
		{
			// Two parts. The spec's example has three, and a node needs all three
			// to resolve, so this is recorded as a graph with no node key rather
			// than being guessed at.
			Result.GraphName = Remainder;
			Remainder.Empty();
		}

		Result.AssetName = Remainder.TrimStartAndEnd();
		Result.GraphName.TrimStartAndEndInline();
		Result.bIsLongForm = Result.AssetName.StartsWith(TEXT("/"));

		// `3.1` allows the graph name to be quoted when it holds spaces, and this
		// format also quotes colons. Strip the quotes so the name matches the graph.
		Result.GraphName = UnquoteName(Result.GraphName);

		return Result;
	}

	FString UnquoteName(const FString& InName)
	{
		if (InName.Len() < 2 || !InName.StartsWith(TEXT("\"")) || !InName.EndsWith(TEXT("\"")))
		{
			return InName;
		}
		return InName.Mid(1, InName.Len() - 2).Replace(TEXT("\"\""), TEXT("\""));
	}

	TArray<FString> SplitList(const FString& InRaw)
	{
		int32 QuoteCount = 0;
		for (const TCHAR Character : InRaw)
		{
			QuoteCount += Character == TEXT('"') ? 1 : 0;
		}
		// An unbalanced quote protects nothing, or it would join all the entries after it.
		const bool bUseQuotes = QuoteCount % 2 == 0;

		TArray<FString> Parts;
		bool bInsideQuotes = false;
		int32 Start = 0;
		for (int32 Index = 0; Index <= InRaw.Len(); ++Index)
		{
			const bool bEnd = Index == InRaw.Len();
			if (!bEnd && InRaw[Index] == TEXT('"'))
			{
				bInsideQuotes = bUseQuotes && !bInsideQuotes;
			}
			if (bEnd || (!bInsideQuotes && (InRaw[Index] == TEXT(',') || InRaw[Index] == TEXT('|'))))
			{
				FString Part = InRaw.Mid(Start, Index - Start).TrimStartAndEnd();
				if (!Part.IsEmpty())
				{
					Parts.Add(MoveTemp(Part));
				}
				Start = Index + 1;
			}
		}
		return Parts;
	}

	FString NormaliseKey(const FString& InKey)
	{
		FString Trimmed = InKey.TrimStartAndEnd().ToLower();
		if (Trimmed.IsEmpty())
		{
			return FString();
		}

		// Only hex survives. Anything else means the caller wrote something that
		// is not a key, and comparing it would silently match nothing.
		for (const TCHAR Ch : Trimmed)
		{
			const bool bIsHex =
				(Ch >= TEXT('0') && Ch <= TEXT('9'))
				|| (Ch >= TEXT('a') && Ch <= TEXT('f'));
			if (!bIsHex)
			{
				return FString();
			}
		}

		// The writer emits at least the standard width. Refuse shorter input rather
		// than inventing a different prefix by padding it with zeros.
		if (Trimmed.Len() < StandardKeyDigits)
		{
			return FString();
		}
		return Trimmed;
	}

	int32 FindNodesByKey(const UEdGraph* InGraph, const FString& InKey,
		TArray<UEdGraphNode*>& OutMatches)
	{
		OutMatches.Reset();
		if (InGraph == nullptr)
		{
			return 0;
		}

		const FString Wanted = NormaliseKey(InKey);
		if (Wanted.IsEmpty())
		{
			return 0;
		}

		for (UEdGraphNode* Node : InGraph->Nodes)
		{
			if (Node == nullptr)
			{
				continue;
			}

			const FString NodeKey = Node->NodeGuid.ToString(EGuidFormats::DigitsLower);
			if (NodeKey.StartsWith(Wanted))
			{
				OutMatches.Add(Node);
			}
		}

		// The count is returned rather than a bool so the caller can tell "gone"
		// from "ambiguous". `3.1` says to use more digits when two nodes share the
		// first six, and that advice is only reachable if the count is known.
		return OutMatches.Num();
	}

	int32 UniqueKeyDigits(const UEdGraph* InGraph, const FGuid& InGuid)
	{
		if (InGraph == nullptr)
		{
			return StandardKeyDigits;
		}

		// The key is a prefix of the hexadecimal GUID, so it needs one digit more than the longest shared
		// prefix. This runs for each printed ID, so it compares integers and builds no string.
		int32 Shared = 0;
		for (const UEdGraphNode* Node : InGraph->Nodes)
		{
			if (Node == nullptr || Node->NodeGuid == InGuid)
			{
				continue;
			}
			for (int32 Word = 0; Word < 4; ++Word)
			{
				if (const uint32 Difference = Node->NodeGuid[Word] ^ InGuid[Word])
				{
					Shared = FMath::Max(Shared, Word * 8 + static_cast<int32>(FMath::CountLeadingZeros(Difference)) / 4);
					break;
				}
			}
		}
		return FMath::Max(StandardKeyDigits, Shared + 1);
	}

	UEdGraph* FindGraphByName(const UBlueprint* InBlueprint, const FString& InGraphName, int32& OutMatchCount)
	{
		OutMatchCount = 0;

		if (InBlueprint == nullptr || InGraphName.IsEmpty())
		{
			return nullptr;
		}

		// Every graph kind is searched, because an ID names a graph and not a kind
		// of graph. A caller asking for `EventGraph` should find it whichever
		// array the Blueprint happens to keep it in.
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
		TArray<UEdGraph*> Candidates;
		for (UEdGraph* Graph : AllGraphs)
		{
			if (Graph) Candidates.AddUnique(Graph);
		}

		UEdGraph* First = nullptr;
		for (UEdGraph* Graph : Candidates)
		{
			if (Graph->GetName().Equals(InGraphName, ESearchCase::IgnoreCase))
			{
				++OutMatchCount;
				if (First == nullptr)
				{
					First = Graph;
				}
			}
		}

		// The FIRST match is still the answer, so no existing caller changes behaviour. The COUNT is the new
		// information: `OutMatchCount > 1` means the name is ambiguous and a mutating caller must refuse.
		return First;
	}

	// Callers without an ambiguity count must never receive an arbitrary graph.
	UEdGraph* FindGraphByName(const UBlueprint* InBlueprint, const FString& InGraphName)
	{
		int32 MatchCount = 0;
		UEdGraph* Graph = FindGraphByName(InBlueprint, InGraphName, MatchCount);
		return MatchCount == 1 ? Graph : nullptr;
	}

	FString Unlocalised(const FText& InText)
	{
		// FTextInspector::GetSourceString is the static that returns the text
		// before translation, which is what makes a type ID the same on every
		// machine's locale. `FText` itself has no such member in this engine
		// version: the method of that name at Text.h line 365 belongs to
		// FTextFormat, which is an easy and silent mistake to make.
		if (const FString* Source = FTextInspector::GetSourceString(InText))
		{
			if (!Source->IsEmpty())
			{
				return *Source;
			}
		}
		return InText.ToString();
	}

	FString GetVariableNodeTypeId(const UK2Node_Variable* InNode)
	{
		if (InNode == nullptr)
		{
			return FString();
		}

		const FName VarName = InNode->GetVarName();
		if (VarName.IsNone())
		{
			return FString();
		}

        if(InNode->IsA<UK2Node_VariableGet>() && InNode->VariableReference.IsLocalScope() && InNode->GetGraph())
        {
            const UBlueprint* ScopeBlueprint=FBlueprintEditorUtils::FindBlueprintForGraph(InNode->GetGraph());
            if(ScopeBlueprint) for(const UEdGraph* FunctionGraph:ScopeBlueprint->FunctionGraphs)
                if(FunctionGraph && FunctionGraph->GetName()==InNode->VariableReference.GetMemberScopeName())
                    for(const UEdGraphNode* Node:FunctionGraph->Nodes) if(Node && Node->IsA<UK2Node_FunctionEntry>())
                        for(const UEdGraphPin* P:Node->Pins) if(P && P->Direction==EGPD_Output && P->PinName==VarName && P->PinType.PinCategory!=UEdGraphSchema_K2::PC_Exec)
                            return FString::Printf(TEXT("FunctionInput|%s|%s|%s"),*ScopeBlueprint->GetPathName(),*FunctionGraph->GetName(),*VarName.ToString());
        }

        // Preserve the declaring class in reader-emitted identities. Category/name
        // alone is not unique across Blueprint or engine classes.
        const FProperty* Property=InNode->GetPropertyForVariableFromSkeleton();
        if(!Property) Property=InNode->GetPropertyForVariable();
        if(Property)
        {
            const UFunction* InputFunction=Cast<UFunction>(Property->GetOwnerStruct());
            if(InputFunction && Property->HasAnyPropertyFlags(CPF_Parm) && !Property->HasAnyPropertyFlags(CPF_ReturnParm)
                && InNode->IsA<UK2Node_VariableGet>() && InNode->VariableReference.IsLocalScope())
            {
                const UBlueprint* OwnerBlueprint=InNode->GetGraph()?FBlueprintEditorUtils::FindBlueprintForGraph(InNode->GetGraph()):nullptr;
                if(OwnerBlueprint) return FString::Printf(TEXT("FunctionInput|%s|%s|%s"),*OwnerBlueprint->GetPathName(),*InputFunction->GetName(),*Property->GetName());
            }

            const UClass* PropertyOwner=Property->GetOwnerClass();
            const UBlueprint* DeclaringBlueprint=PropertyOwner?Cast<UBlueprint>(PropertyOwner->ClassGeneratedBy):nullptr;
            return FString::Printf(TEXT("Variable|%s|%s|%s"),
                *(DeclaringBlueprint?DeclaringBlueprint->GetPathName():PropertyOwner?PropertyOwner->GetPathName():Property->GetOwnerStruct()->GetPathName()),
                InNode->IsA<UK2Node_VariableSet>()?TEXT("Set"):TEXT("Get"),*Property->GetName());
        }

		// The variable's category lives on the Blueprint, not on the node, so the
		// owning Blueprint is found through the graph. A node with no Blueprint
		// behind it cannot be given a canonical ID.
		UBlueprint* Blueprint = nullptr;
		if (const UEdGraph* Graph = InNode->GetGraph())
		{
			Blueprint = FBlueprintEditorUtils::FindBlueprintForGraph(Graph);
		}
		if (Blueprint == nullptr)
		{
			return FString();
		}

        if (InNode->IsA<UK2Node_VariableGet>() && InNode->VariableReference.IsSelfContext())
        {
            const UWidgetBlueprint* WidgetBP=Cast<UWidgetBlueprint>(Blueprint);
            for (const UClass* Ancestor=Blueprint->ParentClass;
                WidgetBP && (!WidgetBP->WidgetTree || !WidgetBP->WidgetTree->RootWidget) && Ancestor;
                Ancestor=Ancestor->GetSuperClass())
                if (const UWidgetBlueprint* ParentWidgetBP=Cast<UWidgetBlueprint>(Ancestor->ClassGeneratedBy))
                    WidgetBP=ParentWidgetBP;
            if (WidgetBP && WidgetBP->WidgetTree)
                if (const UWidget* Widget=WidgetBP->WidgetTree->FindWidget(VarName))
                    if (Widget->bIsVariable)
                        return FString::Printf(TEXT("Variable|%s|Get|%s"),*WidgetBP->GetPathName(),*VarName.ToString());
        }

		// The engine's writer calls an uncategorised variable's category
		// `Default`, which is what makes `Variables|Default|SetHealth` the
		// canonical form. A variable with a real category uses that instead.
		FString Category = TEXT("Default");
		for (const FBPVariableDescription& Variable : Blueprint->NewVariables)
		{
			if (Variable.VarName == VarName)
			{
				const FString Declared = Unlocalised(Variable.Category);
				if (!Declared.IsEmpty())
				{
					Category = Declared;
				}
				break;
			}
		}

		const bool bIsSet = InNode->IsA<UK2Node_VariableSet>();
		return FString::Printf(TEXT("Variables|%s|%s%s"),
			*Category, bIsSet ? TEXT("Set") : TEXT("Get"), *VarName.ToString());
	}

	FString GetNodeTitle(const UEdGraphNode* InNode)
	{
		if (InNode == nullptr)
		{
			return FString();
		}
		return Unlocalised(InNode->GetNodeTitle(ENodeTitleType::ListView));
	}

	namespace
	{
		/**
		 * `@<owner path>` when a cast to another class has the same type ID, or an empty string.
		 *
		 * The write tools refuse such an ID without its owner. The action database names the owner: the Blueprint
		 * of a generated class, or the native class. The name lookup comes first, so a unique name, which is the
		 * usual case, does not touch the database.
		 */
		FString CastOwnerSuffix(const UK2Node_DynamicCast& InCast)
		{
			const UClass* Target = InCast.TargetType;
			if (Target == nullptr) return FString();
			auto OwnerOf = [](const UClass* InClass) -> const UObject*
			{
				const UBlueprint* Blueprint = UBlueprint::GetBlueprintFromClass(InClass);
				return Blueprint != nullptr ? static_cast<const UObject*>(Blueprint) : InClass;
			};
			const UObject* Owner = OwnerOf(Target);
			const FString Name = Owner->GetName();
			TArray<UObject*> SameName;
			for (const FName ClassName : { FName(*Name, FNAME_Find), FName(*(Name + TEXT("_C")), FNAME_Find) })
			{
				if (!ClassName.IsNone()) StaticFindAllObjectsFast(SameName, UClass::StaticClass(), ClassName);
			}
			auto HasCast = [&InCast](const UObject* InOwner)
			{
				const FBlueprintActionDatabase::FActionList* Actions = FBlueprintActionDatabase::Get().GetAllActions().Find(FObjectKey(InOwner));
				return Actions != nullptr && Actions->ContainsByPredicate([&InCast](const UBlueprintNodeSpawner* Spawner)
					{ return Spawner != nullptr && Spawner->NodeClass == InCast.GetClass(); });
			};
			for (const UObject* Object : SameName)
			{
				const UObject* Other = OwnerOf(CastChecked<UClass>(Object));
				if (Other == Owner || !IsValid(Other) || Other->GetFName() != Owner->GetFName() || !HasCast(Other)) continue;
				return HasCast(Owner) ? TEXT("@") + Owner->GetPathName() : FString();
			}
			return FString();
		}
	}

	FString GetNodeTypeId(const UEdGraphNode* InNode)
	{
		if (InNode == nullptr)
		{
			return FString();
		}

        // Struct paths distinguish equal display names and do not depend on locale.
        // Only concrete make/break nodes use this identity; other struct operations
        // have different creation requirements and retain their existing handling.
        if (InNode->GetClass() == UK2Node_MakeStruct::StaticClass()
            || InNode->GetClass() == UK2Node_BreakStruct::StaticClass())
        {
            const auto* StructNode = CastChecked<UK2Node_StructOperation>(InNode);
            return StructNode->StructType
                ? FString(InNode->IsA<UK2Node_MakeStruct>() ? TEXT("Struct|Make|") : TEXT("Struct|Break|")) + StructNode->StructType->GetPathName()
                : FString();
        }

        // Bound events and dispatcher nodes carry their declaring class. Two classes
        // can declare one delegate name, and the menu category and title are the same.
        if (const UK2Node_ComponentBoundEvent* Bound = Cast<UK2Node_ComponentBoundEvent>(InNode))
        {
            const FString Id = MakeBoundEventTypeId(Bound->ComponentPropertyName, Bound->DelegateOwnerClass.Get(), Bound->DelegatePropertyName);
            if (!Id.IsEmpty()) return Id;
        }
        if (const UK2Node_BaseMCDelegate* Dispatcher = Cast<UK2Node_BaseMCDelegate>(InNode))
        {
            const FProperty* Property = Dispatcher->GetProperty();
            const FString Id = Property ? MakeDispatcherTypeId(InNode->GetClass(), Property->GetOwnerClass(), Property->GetFName()) : FString();
            if (!Id.IsEmpty()) return Id;
        }

		// Every whitespace character goes, not just the outer ones. A title like
		// `sin ( degrees )` and one like `sin(degrees)` must give one type ID, and
		// the engine's writer compares the string exactly.
		auto StripWhitespace = [](const FString& InText)
		{
			FString Out;
			Out.Reserve(InText.Len());
			for (const TCHAR Ch : InText)
			{
				if (!FChar::IsWhitespace(Ch))
				{
					Out.AppendChar(Ch);
				}
			}
			return Out;
		};

		const FString Title = StripWhitespace(GetNodeTitle(InNode));
		if (Title.IsEmpty())
		{
			return FString();
		}

		// The custom event form is not derivable from category and title, so it is
		// special-cased exactly as the engine's toolset does. Without this an
		// agent would be handed a type ID the writer cannot build.
		if (InNode->IsA<UK2Node_CustomEvent>())
		{
			return FString::Printf(TEXT("AddEvent|Custom|%s"), *Title);
		}

		// Terminators and parent calls have no palette category, but both are
		// addressable graph nodes and must round-trip through the reader/checker.
		if (InNode->IsA<UK2Node_FunctionResult>())
		{
			return TEXT("Function|Result");
		}
		if (InNode->IsA<UK2Node_CallParentFunction>())
		{
			return FString::Printf(TEXT("Parent|%s"), *Title);
		}

		if (const UK2Node_PromotableOperator* Operator = Cast<UK2Node_PromotableOperator>(InNode))
			return TEXT("Utilities|Operators|") + StripWhitespace(Unlocalised(
				FTypePromotion::GetUserFacingOperatorName(Operator->GetOperationName())));

        if (InNode->GetClass() == UK2Node_CallFunction::StaticClass())
            if (const UFunction* Function = CastChecked<UK2Node_CallFunction>(InNode)->GetTargetFunction())
            {
                const UClass* Owner = Function->GetOuterUClass();
                const UBlueprint* Source = Owner ? Cast<UBlueprint>(Owner->ClassGeneratedBy) : nullptr;
                return TEXT("Function|") + (Source
                    ? Source->GetPathName() + TEXT(".") + Function->GetName() : Function->GetPathName());
            }

		// Variable get and set nodes are the other special case: they are not
		// palette nodes, so they have no menu category at all, and the generic rule
		// below would refuse them. That made every variable access in a graph
		// unprintable until this was added.
		if (const UK2Node_Variable* VariableNode = Cast<UK2Node_Variable>(InNode))
		{
			return GetVariableNodeTypeId(VariableNode);
		}

		// The category comes from the node's menu category, which is what the
		// engine's own Blueprint toolset reads. `UEdGraphNode` has no category, so
		// a node that is not a UK2Node (a material expression, for example) has
		// none, and is reported as having no addressable type ID rather than half
		// of one.
		const UK2Node* K2Node = Cast<UK2Node>(InNode);
		const FString Category = K2Node != nullptr
			? StripWhitespace(Unlocalised(K2Node->GetMenuCategory()))
			: FString();

		if (Category.IsEmpty())
		{
			return FString();
		}

		const UK2Node_DynamicCast* CastNode = Cast<UK2Node_DynamicCast>(InNode);
		return FString::Printf(TEXT("%s|%s%s"), *Category, *Title, CastNode != nullptr ? *CastOwnerSuffix(*CastNode) : TEXT(""));
	}
    namespace
    {
        /** One ID, parsed once, then compared with many nodes. */
        struct FIdMatcher
        {
            explicit FIdMatcher(const FString& InId)
            {
                const FString Requested = InId.TrimStartAndEnd();
                Key = NormaliseKey(Requested);
                if (!Key.IsEmpty())
                {
                    return;
                }
                Parsed = Parse(Requested);
                if (Parsed.IsComplete())
                {
                    Key = NormaliseKey(Parsed.NodeKey);
                    bQualified = !Key.IsEmpty();
                }
            }

            bool IsValid() const { return !Key.IsEmpty(); }

            /**
             * A qualified ID MUST name the asset and the graph, so it can never
             * select a node of another asset or graph. A bare key names any graph.
             */
            bool NamesGraph(const UEdGraph* InGraph) const
            {
                if (!bQualified)
                {
                    return InGraph != nullptr;
                }
                const UObject* Asset = GetGraphAsset(InGraph);
                if (Asset == nullptr || !InGraph->GetName().Equals(Parsed.GraphName, ESearchCase::IgnoreCase))
                {
                    return false;
                }
                if (!Parsed.bIsLongForm)
                {
                    return Asset->GetName().Equals(Parsed.AssetName, ESearchCase::IgnoreCase);
                }
                // The asset resolver accepts the package path alone, so the ID rule accepts it too.
                const UPackage* Package = Asset->GetOutermost();
                return Parsed.AssetName.Equals(Asset->GetPathName(), ESearchCase::IgnoreCase)
                    || (Package && (Parsed.AssetName.Equals(Package->GetName(), ESearchCase::IgnoreCase)
                        || Parsed.AssetName.Equals(Package->GetName() + TEXT(".") + Asset->GetName(),
                            ESearchCase::IgnoreCase)));
            }

            /** The key is a prefix of the lower-case hexadecimal GUID. No string is built for each node. */
            bool MatchesKey(const FGuid& InGuid) const
            {
                static constexpr int32 GuidDigits = 32;
                if (Key.Len() > GuidDigits)
                {
                    return false;
                }
                for (int32 Index = 0; Index < Key.Len(); ++Index)
                {
                    const uint32 Nibble = (InGuid[Index / 8] >> ((7 - Index % 8) * 4)) & 0xFu;
                    if (Key[Index] != TEXT("0123456789abcdef")[Nibble])
                    {
                        return false;
                    }
                }
                return true;
            }

            FString Key;
            FParsed Parsed;
            bool bQualified = false;
        };
    }

    bool MatchesNode(const UEdGraphNode* Node, const FString& Id)
    {
        const FIdMatcher Matcher(Id);
        return Node && Matcher.IsValid() && Matcher.NamesGraph(Node->GetGraph())
            && Matcher.MatchesKey(Node->NodeGuid);
    }

    UEdGraphNode* SelectNode(const UEdGraph* InGraph, const FString& InId, FString& OutError,
        int32* OutMatchCount)
    {
        OutError.Reset();
        if (OutMatchCount != nullptr)
        {
            *OutMatchCount = 0;
        }
        const FIdMatcher Matcher(InId);
        if (!Matcher.IsValid())
        {
            OutError = FString::Printf(TEXT("'%s' is not a node ID. Use the full ID <AssetName>:<GraphName>:<NodeKey>, ")
                TEXT("its long form with the asset path, or a bare key of six or more hexadecimal digits. Get a current ID ")
                TEXT("from ReadTurboMCPNodeFind or ReadTurboMCPGraphLoad."),
                *InId.TrimStartAndEnd());
            return nullptr;
        }
        TArray<UEdGraphNode*, TInlineAllocator<2>> Matches;
        // The asset and graph parts are checked once for the graph, not once for each node.
        if (InGraph != nullptr && Matcher.NamesGraph(InGraph))
        {
            for (UEdGraphNode* Node : InGraph->Nodes)
            {
                if (Node != nullptr && Matcher.MatchesKey(Node->NodeGuid))
                {
                    Matches.Add(Node);
                }
            }
        }
        if (OutMatchCount != nullptr)
        {
            *OutMatchCount = Matches.Num();
        }
        if (Matches.Num() == 1)
        {
            return Matches[0];
        }
        OutError = Matches.IsEmpty()
            ? FString::Printf(TEXT("node ID '%s' names no node in graph '%s'. Get a current ID from ")
                TEXT("ReadTurboMCPNodeFind or ReadTurboMCPGraphLoad."),
                *InId.TrimStartAndEnd(), InGraph ? *InGraph->GetName() : TEXT("(none)"))
            : AmbiguousIdMessage(InId, Matches);
        return nullptr;
    }

    UEdGraphNode* SelectCommentBox(const UEdGraph* InGraph, const FString& InId, FString& OutError)
    {
        int32 MatchCount = 0;
        UEdGraphNode* Only = SelectNode(InGraph, InId, OutError, &MatchCount);
        if (MatchCount < 2)
        {
            return Only;
        }
        const FIdMatcher Matcher(InId);
        TArray<UEdGraphNode*, TInlineAllocator<2>> Boxes;
        for (UEdGraphNode* Node : InGraph->Nodes)
        {
            if (Node != nullptr && Node->IsA<UEdGraphNode_Comment>() && Matcher.MatchesKey(Node->NodeGuid))
            {
                Boxes.Add(Node);
            }
        }
        if (Boxes.Num() == 1)
        {
            OutError.Reset();
            return Boxes[0];
        }
        if (Boxes.Num() > 1)
        {
            OutError = AmbiguousIdMessage(InId, Boxes);
        }
        return nullptr;
    }

    FString AmbiguousIdMessage(const FString& InId, TConstArrayView<UEdGraphNode*> InMatches)
    {
        TArray<FString> Ids;
        Ids.Reserve(InMatches.Num());
        for (const UEdGraphNode* Node : InMatches)
        {
            Ids.Add(MakeForNode(Node, /*bLongForm=*/true));
        }
        const UEdGraph* Graph = InMatches.Num() > 0 && InMatches[0] ? InMatches[0]->GetGraph() : nullptr;
        if (TSet<FString>(Ids).Num() < Ids.Num())
        {
            // Equal IDs cannot tell the nodes apart, so the text gives the position of each node.
            for (int32 Index = 0; Index < Ids.Num(); ++Index)
            {
                Ids[Index] += FString::Printf(TEXT(" at (%d, %d)"), InMatches[Index]->NodePosX, InMatches[Index]->NodePosY);
            }
            return FString::Printf(TEXT("node ID '%s' is ambiguous: it fits %d nodes in graph '%s', and some of them share ")
                TEXT("one GUID: %s. No ID selects only one of the nodes that share a GUID. In the Blueprint editor, duplicate ")
                TEXT("one of these nodes and delete the original. The duplicate gets a new GUID. Then read the graph again."),
                *InId.TrimStartAndEnd(), InMatches.Num(), Graph ? *Graph->GetName() : TEXT("(none)"),
                *FString::Join(Ids, TEXT(", ")));
        }
        return FString::Printf(TEXT("node ID '%s' is ambiguous: it fits %d nodes in graph '%s'. ")
            TEXT("Use one of these full IDs: %s."),
            *InId.TrimStartAndEnd(), InMatches.Num(), Graph ? *Graph->GetName() : TEXT("(none)"),
            *FString::Join(Ids, TEXT(", ")));
    }

    FString BareKeyWithoutScopeMessage(const FString& InId)
    {
        return FString::Printf(TEXT("'%s' is not a complete node ID. A bare key names a node only inside a graph, ")
            TEXT("and this tool takes no graph. Use the full ID <AssetName>:<GraphName>:<NodeKey> or its long form ")
            TEXT("with the asset path."), *InId.TrimStartAndEnd());
    }

    int32 FindVariableByName(const TArray<FBPVariableDescription>& InVariables, const FString& InName,
        FString& OutError)
    {
        OutError.Reset();
        const FString Wanted = InName.TrimStartAndEnd();
        int32 Found = INDEX_NONE;
        TArray<FString, TInlineAllocator<2>> Names;
        for (int32 Index = 0; Index < InVariables.Num(); ++Index)
        {
            // ToString keeps the stored spelling. FName equality would also ignore case,
            // but the hint below must name each spelling.
            const FString Name = InVariables[Index].VarName.ToString();
            if (Name.Equals(Wanted, ESearchCase::IgnoreCase))
            {
                Found = Index;
                Names.Add(Name);
            }
        }
        if (Names.Num() > 1)
        {
            OutError = FString::Printf(TEXT("'%s' fits %d declarations: %s. Names that differ only in letter case ")
                TEXT("cannot select one of them. Rename one of them in the Blueprint editor first."),
                *Wanted, Names.Num(), *FString::Join(Names, TEXT(", ")));
            return INDEX_NONE;
        }
        return Found;
    }

    FString DeclaringClassPath(const UClass* InClass)
    {
        if (InClass == nullptr) return FString();
        // ClassGeneratedBy, not GetAuthoritativeClass: the latter is fatal for a
        // generated class without a Blueprint, and both classes of one Blueprint
        // already share ClassGeneratedBy.
        if (const UBlueprint* Blueprint = Cast<UBlueprint>(InClass->ClassGeneratedBy))
            return Blueprint->GetPathName();
        return InClass->GetPathName();
    }

    FString MakeBoundEventTypeId(FName InComponentProperty, const UClass* InDelegateOwner, FName InDelegate)
    {
        const FString Owner = DeclaringClassPath(InDelegateOwner);
        if (InComponentProperty.IsNone() || InDelegate.IsNone() || Owner.IsEmpty()) return FString();
        return FString::Printf(TEXT("BoundEvent|%s|%s|%s"), *InComponentProperty.ToString(), *Owner, *InDelegate.ToString());
    }

    FString MakeDispatcherTypeId(const UClass* InNodeClass, const UClass* InDeclaringClass, FName InDispatcher)
    {
        const FString Owner = DeclaringClassPath(InDeclaringClass);
        if (InNodeClass == nullptr || InDispatcher.IsNone() || Owner.IsEmpty()) return FString();
        // Assign derives from Add, so the subclass is tested first.
        const TCHAR* Operation = InNodeClass->IsChildOf<UK2Node_AssignDelegate>() ? TEXT("Assign")
            : InNodeClass->IsChildOf<UK2Node_AddDelegate>() ? TEXT("Bind")
            : InNodeClass->IsChildOf<UK2Node_RemoveDelegate>() ? TEXT("Unbind")
            : InNodeClass->IsChildOf<UK2Node_ClearDelegate>() ? TEXT("UnbindAll")
            : InNodeClass->IsChildOf<UK2Node_CallDelegate>() ? TEXT("Call") : nullptr;
        if (Operation == nullptr) return FString();
        return FString::Printf(TEXT("Dispatcher|%s|%s|%s"), *Owner, Operation, *InDispatcher.ToString());
    }

}
