// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/EngineTypes.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_GetEnumeratorNameAsString.h"
#include "K2Node_MacroInstance.h"
#include "K2Node_Tunnel.h"
#include "K2Node_VariableGet.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "TurboMCPNodeId.h"
#include "UObject/Package.h"

/** A disposable Blueprint with one event graph and builders for the nodes that rebuild their pins on a link change. */
struct FTurboMCPGraphTestFixture
{
	UPackage* Package = nullptr;
	UBlueprint* Blueprint = nullptr;
	UEdGraph* Graph = nullptr;
	const UEdGraphSchema_K2* Schema = GetDefault<UEdGraphSchema_K2>();
	int32 NextX = 0;

	explicit FTurboMCPGraphTestFixture(const TCHAR* Name)
	{
		Package = CreatePackage(*FString::Printf(TEXT("/Game/Tests/%s_%s"), Name, *FGuid::NewGuid().ToString(EGuidFormats::Digits)));
		Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, Name, BPTYPE_Normal,
			UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("TurboMCPGraphTest"));
		if (Blueprint == nullptr) return;
		AddVariable(TEXT("Points"), Type(UEdGraphSchema_K2::PC_Struct, TBaseStructure<FVector>::Get(), EPinContainerType::Array));
		AddVariable(TEXT("OtherPoints"), Type(UEdGraphSchema_K2::PC_Struct, TBaseStructure<FVector>::Get(), EPinContainerType::Array));
		AddVariable(TEXT("Names"), Type(UEdGraphSchema_K2::PC_String, nullptr, EPinContainerType::Array));
		AddVariable(TEXT("ModeA"), Type(UEdGraphSchema_K2::PC_Byte, StaticEnum<EAttachmentRule>()));
		AddVariable(TEXT("ModeB"), Type(UEdGraphSchema_K2::PC_Byte, StaticEnum<EAttachmentRule>()));
		Graph = FBlueprintEditorUtils::CreateNewGraph(Blueprint, TEXT("Work"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
		FBlueprintEditorUtils::AddUbergraphPage(Blueprint, Graph);
		FKismetEditorUtilities::CompileBlueprint(Blueprint);
	}

	~FTurboMCPGraphTestFixture()
	{
		if (Blueprint != nullptr)
		{
			Blueprint->ClearFlags(RF_Public | RF_Standalone);
			Blueprint->MarkAsGarbage();
		}
		Package->SetDirtyFlag(false);
		Package->MarkAsGarbage();
	}

	bool IsValid() const { return Blueprint != nullptr && Graph != nullptr; }
	FString Asset() const { return Blueprint->GetPathName(); }
	FString Id(const UEdGraphNode* Node) const { return TurboMCPNodeId::MakeForNode(Node, true); }

	static FEdGraphPinType Type(const FName Category, UObject* Object = nullptr, EPinContainerType Container = EPinContainerType::None)
	{
		FEdGraphPinType Result;
		Result.PinCategory = Category;
		Result.PinSubCategoryObject = Object;
		Result.ContainerType = Container;
		return Result;
	}

	void AddVariable(const TCHAR* Name, const FEdGraphPinType& PinType)
	{
		FBlueprintEditorUtils::AddMemberVariable(Blueprint, Name, PinType);
	}

	template <typename NodeType, typename SetupType>
	NodeType* Add(SetupType&& Setup)
	{
		NodeType* Node = NewObject<NodeType>(Graph, NAME_None, RF_Transactional);
		Setup(Node);
		Graph->AddNode(Node, false, false);
		Node->CreateNewGuid();
		Node->PostPlacedNewNode();
		Node->AllocateDefaultPins();
		Node->NodePosX = NextX;
		NextX += 500;
		return Node;
	}

	UK2Node_CustomEvent* AddEvent(const TCHAR* Name)
	{
		return Add<UK2Node_CustomEvent>([Name](UK2Node_CustomEvent* Node) { Node->CustomFunctionName = Name; });
	}

	UK2Node_CallFunction* AddCall(const UClass* Owner, const TCHAR* Function)
	{
		return Add<UK2Node_CallFunction>([Owner, Function](UK2Node_CallFunction* Node) { Node->SetFromFunction(Owner->FindFunctionByName(Function)); });
	}

	UK2Node_CallFunction* AddPrint() { return AddCall(UKismetSystemLibrary::StaticClass(), TEXT("PrintString")); }

	UK2Node_VariableGet* AddGetter(const TCHAR* Name)
	{
		return Add<UK2Node_VariableGet>([Name](UK2Node_VariableGet* Node) { Node->VariableReference.SetSelfMember(Name); });
	}

	UK2Node_GetEnumeratorNameAsString* AddEnumToString()
	{
		return Add<UK2Node_GetEnumeratorNameAsString>([](UK2Node_GetEnumeratorNameAsString*) {});
	}

	UK2Node_MacroInstance* AddMacro(UEdGraph* Definition)
	{
		return Add<UK2Node_MacroInstance>([Definition](UK2Node_MacroInstance* Node) { Node->SetMacroGraph(Definition); });
	}

	/** An instance of an engine macro, for example `ForEachLoop` or `Gate`. */
	UK2Node_MacroInstance* AddStockMacro(const TCHAR* Name)
	{
		UBlueprint* Library = LoadObject<UBlueprint>(nullptr, TEXT("/Engine/EditorBlueprintResources/StandardMacros.StandardMacros"));
		if (Library == nullptr) return nullptr;
		for (UEdGraph* Definition : Library->MacroGraphs)
		{
			if (Definition != nullptr && Definition->GetName() == Name) return AddMacro(Definition);
		}
		return nullptr;
	}

	/** An instance of a macro of this Blueprint: `Run` and `Where` go in, `Done` and the vector `Out` come out. */
	UK2Node_MacroInstance* AddUserMacro()
	{
		UEdGraph* Definition = FBlueprintEditorUtils::CreateNewGraph(Blueprint, TEXT("UserMacro"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
		FBlueprintEditorUtils::AddMacroGraph(Blueprint, Definition, true, nullptr);
		UK2Node_Tunnel* Entry = nullptr;
		UK2Node_Tunnel* Exit = nullptr;
		for (UEdGraphNode* Node : Definition->Nodes)
		{
			UK2Node_Tunnel* Tunnel = Cast<UK2Node_Tunnel>(Node);
			if (Tunnel != nullptr) (Tunnel->bCanHaveOutputs ? Entry : Exit) = Tunnel;
		}
		if (Entry == nullptr || Exit == nullptr) return nullptr;
		const FEdGraphPinType Exec = Type(UEdGraphSchema_K2::PC_Exec);
		const FEdGraphPinType Vector = Type(UEdGraphSchema_K2::PC_Struct, TBaseStructure<FVector>::Get());
		UEdGraphPin* Run = Entry->CreateUserDefinedPin(TEXT("Run"), Exec, EGPD_Output);
		UEdGraphPin* Where = Entry->CreateUserDefinedPin(TEXT("Where"), Vector, EGPD_Output);
		UEdGraphPin* Done = Exit->CreateUserDefinedPin(TEXT("Done"), Exec, EGPD_Input);
		UEdGraphPin* Out = Exit->CreateUserDefinedPin(TEXT("Out"), Vector, EGPD_Input);
		Run->MakeLinkTo(Done);
		Where->MakeLinkTo(Out);
		return AddMacro(Definition);
	}

	bool Link(UEdGraphNode* From, const TCHAR* FromPin, UEdGraphNode* To, const TCHAR* ToPin)
	{
		UEdGraphPin* Output = From->FindPin(FromPin, EGPD_Output);
		UEdGraphPin* Input = To->FindPin(ToPin, EGPD_Input);
		if (Output == nullptr || Input == nullptr || !Schema->TryCreateConnection(Output, Input)) return false;
		From->NodeConnectionListChanged();
		To->NodeConnectionListChanged();
		return Linked(From, FromPin, To, ToPin);
	}

	static bool Linked(const UEdGraphNode* From, const TCHAR* FromPin, const UEdGraphNode* To, const TCHAR* ToPin)
	{
		const UEdGraphPin* Output = From->FindPin(FromPin, EGPD_Output);
		const UEdGraphPin* Input = To->FindPin(ToPin, EGPD_Input);
		return Output != nullptr && Input != nullptr && Output->LinkedTo.Contains(Input) && Input->LinkedTo.Contains(Output);
	}

	/** Splits a vector pin into X, Y and Z. */
	bool Split(UEdGraphNode* Node, const TCHAR* PinName) const
	{
		UEdGraphPin* Pin = Node->FindPin(PinName);
		if (Pin == nullptr) return false;
		Schema->SplitPin(Pin, false);
		return IsSplit(Node, PinName);
	}

	static bool IsSplit(const UEdGraphNode* Node, const TCHAR* PinName)
	{
		const UEdGraphPin* Pin = Node->FindPin(PinName);
		return Pin != nullptr && Pin->SubPins.Num() == 3;
	}

	/** Every node, pin default and link, sorted, so that two states compare as text. */
	FString State() const
	{
		TArray<FString> Rows;
		for (const UEdGraphNode* Node : Graph->Nodes)
		{
			const FString Key = Node->NodeGuid.ToString();
			Rows.Add(FString::Printf(TEXT("%s %s %d %d"), *Key, *Node->GetClass()->GetName(), Node->NodePosX, Node->NodePosY));
			for (const UEdGraphPin* Pin : Node->Pins)
			{
				const FString PinKey = Key + TEXT(".") + Pin->PinName.ToString();
				Rows.Add(PinKey + TEXT(" = ") + Pin->DefaultValue + TEXT("|") + Pin->DefaultTextValue.ToString() + TEXT("|") + GetPathNameSafe(Pin->DefaultObject));
				for (const UEdGraphPin* Other : Pin->LinkedTo)
				{
					Rows.Add(PinKey + TEXT(" -> ") + Other->GetOwningNode()->NodeGuid.ToString() + TEXT(".") + Other->PinName.ToString());
				}
			}
		}
		Rows.Sort();
		return FString::Join(Rows, TEXT("\n"));
	}
};
#endif
