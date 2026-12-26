// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Replaces the class of one placed designer widget and keeps its name, slot, variable guid, values and references.
// The edit plans each kept, converted and blocked item first. One blocked item stops the edit before a change.

#include "TurboMCPWidgetClassReplace.h"

#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPAssetResolver.h"
#include "TurboMCPDataAssetValues.h"
#include "TurboMCPNodeId.h"
#include "TurboMCPResult.h"
#include "TurboMCPRollback.h"
#include "TurboMCPTransactionGuard.h"

#include "Animation/MovieSceneWidgetMaterialTrack.h"
#include "Animation/WidgetAnimation.h"
#include "Animation/WidgetAnimationBinding.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetNavigation.h"
#include "Blueprint/WidgetTree.h"
#include "Components/DynamicEntryBoxBase.h"
#include "Components/ExpandableArea.h"
#include "Components/ListViewBase.h"
#include "Components/NamedSlot.h"
#include "Components/NamedSlotInterface.h"
#include "Components/PanelSlot.h"
#include "Components/PanelWidget.h"
#include "Components/Widget.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "K2Node_BaseMCDelegate.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CallFunctionOnMember.h"
#include "K2Node_ComponentBoundEvent.h"
#include "K2Node_CreateDelegate.h"
#include "K2Node_DynamicCast.h"
#include "K2Node_Knot.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Misc/SecureHash.h"
#include "MovieScene.h"
#include "MovieSceneBinding.h"
#include "MovieScenePossessable.h"
#include "ScopedTransaction.h"
#include "Tracks/MovieScenePropertyTrack.h"
#include "UObject/Package.h"
#include "UObject/UObjectHash.h"
#include "UObject/UnrealType.h"
#include "WidgetBlueprint.h"
#include "WidgetBlueprintEditorUtils.h"
#include "WidgetBlueprintExtension.h"

namespace TurboMCPWidgetClassReplace
{
#if WITH_DEV_AUTOMATION_TESTS
bool bFailNextEditForTest = false;
bool bFailNextEditMidwayForTest = false;
#endif
}

namespace
{
constexpr int32 MaxListedLines = 120;
constexpr int32 MaxValueCharacters = 160;

/** Codes of a blocked plan. */
const TCHAR* const UnsafeCode = TEXT("widget_replace_unsafe");
const TCHAR* const IncompatibleCode = TEXT("widget_class_incompatible");

/** One authored value that moves from an old object to the object that replaces it. */
struct FCopy
{
	const FProperty* From = nullptr;
	const FProperty* To = nullptr;
	/** True for a subobject that the old object owns: the edit duplicates it into the new owner. */
	bool bDuplicate = false;
};

/** One child of a replaced panel. The edit moves it, in order, to the new panel. */
struct FChild
{
	UWidget* Widget = nullptr;
	UPanelSlot* OldSlot = nullptr;
	/** True when the new panel uses the slot class of the old one: the old slot is then the template of the new slot. */
	bool bSameSlotClass = true;
	/** The authored slot values that move to a slot of another class. */
	TArray<FCopy> SlotCopies;
};

enum class ERetargetField : uint8
{
	Function,
	Variable,
	Delegate,
	BoundEvent,
};

/** One graph reference that names a member of the old class. The edit points it to the same member of the new class. */
struct FRetarget
{
	UEdGraphNode* Node = nullptr;
	FName Member;
	ERetargetField Field = ERetargetField::Function;
	/** The class that the reference names before the edit. The rollback check compares it. */
	UClass* OldParent = nullptr;
};

/** The content of one named slot. The edit gives the same widget to the same slot of the new host. */
struct FSlotContent
{
	FName SlotName;
	UWidget* Content = nullptr;
};

/** One animated object whose class changes. The animation records the class, so the edit updates the record. */
struct FAnimatedObject
{
	UMovieScene* MovieScene = nullptr;
	FGuid Binding;
	/** The recorded class before the edit. The rollback check compares it. */
	const UClass* OldRecord = nullptr;
	UClass* NewClass = nullptr;
};

struct FPlan
{
	UWidgetBlueprint* Blueprint = nullptr;
	UWidget* Old = nullptr;
	UClass* OldClass = nullptr;
	UClass* NewClass = nullptr;
	UPanelWidget* Parent = nullptr;
	UPanelSlot* Slot = nullptr;
	int32 Index = INDEX_NONE;
	TArray<FCopy> Copies;
	TArray<FChild> Children;
	TArray<FRetarget> Retargets;
	TArray<FSlotContent> SlotContents;
	TArray<FAnimatedObject> AnimatedObjects;
	/** Graph nodes whose links and pin identities the edit must keep: getters, their readers and bound events. */
	TArray<UEdGraphNode*> Nodes;
	TArray<FString> Lines;
	TArray<FString> Blocked;
	/** What the caller can do instead, for a replacement with no structural equivalent. */
	FString SafeSteps;
	const TCHAR* BlockCode = nullptr;
	int32 Omitted = 0;
	/** Canonical text of every planned item and of the state that it depends on. Its digest is the confirm token. */
	FString State;
	FString Token;

	void Add(const FString& Line)
	{
		State += Line;
		State += TEXT("\n");
		if (Lines.Num() < MaxListedLines) Lines.Add(Line);
		else ++Omitted;
	}

	/** The unsafe code wins over the incompatible code, because a structural refusal needs a different plan. */
	void Block(const TCHAR* Code, const FString& Line)
	{
		State += TEXT("blocked ");
		State += Line;
		State += TEXT("\n");
		if (Blocked.Num() < MaxListedLines) Blocked.Add(Line);
		else ++Omitted;
		if (BlockCode == nullptr || Code == UnsafeCode) BlockCode = Code;
	}
};

FString Shorten(const FString& Text)
{
	return Text.Len() <= MaxValueCharacters ? Text : Text.Left(MaxValueCharacters) + TEXT("...");
}

FString ExportValue(const FProperty* Property, const UObject* Object)
{
	FString Text;
	for (int32 Index = 0; Index < Property->ArrayDim; ++Index)
	{
		if (Index > 0) Text += TEXT(", ");
		Text += TurboMCPDataAssetValues::ExportValue(Property, Property->ContainerPtrToValuePtr<void>(Object, Index), const_cast<UObject*>(Object));
	}
	return Text;
}

/** A bool bitfield has a field mask per class, so a value moves through its getter and setter, never as memory. */
bool SameValue(const FProperty* A, const UObject* AObject, const FProperty* B, const UObject* BObject)
{
	if (const FBoolProperty* ABool = CastField<FBoolProperty>(A))
	{
		const FBoolProperty* BBool = CastField<FBoolProperty>(B);
		return BBool && ABool->GetPropertyValue_InContainer(AObject) == BBool->GetPropertyValue_InContainer(BObject);
	}
	for (int32 Index = 0; Index < A->ArrayDim; ++Index)
	{
		if (!A->Identical(A->ContainerPtrToValuePtr<void>(AObject, Index), B->ContainerPtrToValuePtr<void>(BObject, Index), PPF_None))
			return false;
	}
	return true;
}

void CopyValue(const FCopy& Copy, const UObject* From, UObject* To)
{
	if (const FBoolProperty* FromBool = CastField<FBoolProperty>(Copy.From))
	{
		CastFieldChecked<FBoolProperty>(Copy.To)->SetPropertyValue_InContainer(To, FromBool->GetPropertyValue_InContainer(From));
		return;
	}
	if (Copy.bDuplicate)
	{
		const FObjectProperty* FromObject = CastFieldChecked<FObjectProperty>(Copy.From);
		UObject* Owned = FromObject->GetObjectPropertyValue_InContainer(From);
		CastFieldChecked<FObjectProperty>(Copy.To)->SetObjectPropertyValue_InContainer(To, Owned ? DuplicateObject<UObject>(Owned, To) : nullptr);
		return;
	}
	Copy.To->CopyCompleteValue(Copy.To->ContainerPtrToValuePtr<void>(To), Copy.From->ContainerPtrToValuePtr<void>(From));
}

/** True for the tree links: the slot stays with the parent, and the edit moves the children and the named slot content itself. */
bool IsStructural(const FProperty* Property)
{
	// Identity, not name: a user class can declare its own property named Slots or Content.
	static const FProperty* const Structural[] = {
		UWidget::StaticClass()->FindPropertyByName(TEXT("Slot")),
		UPanelWidget::StaticClass()->FindPropertyByName(TEXT("Slots")),
		UPanelSlot::StaticClass()->FindPropertyByName(TEXT("Parent")),
		UPanelSlot::StaticClass()->FindPropertyByName(TEXT("Content")),
		UUserWidget::StaticClass()->FindPropertyByName(TEXT("NamedSlotBindings")),
		UExpandableArea::StaticClass()->FindPropertyByName(TEXT("HeaderContent")),
		UExpandableArea::StaticClass()->FindPropertyByName(TEXT("BodyContent")),
	};
	for (const FProperty* Item : Structural)
		if (Item == Property) return true;
	return false;
}

/** The saved values of an object without its tree links, for the token and for the checks before and after the edit. */
FString SavedState(const UObject* Object)
{
	FString Text;
	if (Object == nullptr) return Text;
	for (TFieldIterator<FProperty> It(Object->GetClass()); It; ++It)
		if (!It->HasAnyPropertyFlags(CPF_Transient) && !IsStructural(*It)) Text += It->GetName() + TEXT("=") + ExportValue(*It, Object) + TEXT(";");
	return Text;
}

/** A duplicated subobject is a new object, so the check compares its class, owner and values, not its address. */
bool IsCopied(const FCopy& Copy, const UObject* From, const UObject* To)
{
	if (!Copy.bDuplicate) return SameValue(Copy.From, From, Copy.To, To);
	const UObject* Source = CastFieldChecked<FObjectProperty>(Copy.From)->GetObjectPropertyValue_InContainer(From);
	const UObject* Target = CastFieldChecked<FObjectProperty>(Copy.To)->GetObjectPropertyValue_InContainer(To);
	return Source == nullptr ? Target == nullptr : Target != nullptr && Target != Source && Target->GetClass() == Source->GetClass() && Target->GetOuter() == To
		&& SavedState(Target) == SavedState(Source);
}

/**
 * Plans the move of every authored value of From, that is every value that differs from its archetype.
 * Each saved authored value gets one line: copied or blocked. A transient or deprecated value gets no line, because a save drops it.
 */
void PlanValues(FPlan& Plan, const TCHAR* Owner, const UObject* From, UClass* ToClass, bool bSlot, TArray<FCopy>& OutCopies)
{
	const UObject* Archetype = From->GetArchetype();
	const UUserWidget* UserWidget = Cast<UUserWidget>(From);
	const UWidgetTree* InnerTree = UserWidget ? UserWidget->WidgetTree.Get() : nullptr;
	for (TFieldIterator<FProperty> It(From->GetClass()); It; ++It)
	{
		const FProperty* Property = *It;
		if (Property->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated) || IsStructural(Property)) continue;
		if (Archetype != nullptr && SameValue(Property, From, Property, Archetype)) continue;
		const FObjectPropertyBase* Reference = CastField<FObjectPropertyBase>(Property);
		const UObject* Referenced = Reference ? Reference->GetObjectPropertyValue_InContainer(From) : nullptr;
		// An initialized user widget points to the widgets of its own tree. The class makes that tree, so nobody authored the pointer.
		if (Referenced != nullptr && InnerTree != nullptr && Referenced->IsIn(InnerTree)) continue;
		const FString Label = FString::Printf(TEXT("%s %s [%s]"), Owner, *Property->GetName(), *Property->GetCPPType());
		const FString Value = ExportValue(Property, From);
		// The token covers the full value. The listed line shows a short form only.
		Plan.State += Label + TEXT("=") + Value + TEXT("\n");
		// The block code depends on the owner: a slot value belongs to the structure, a widget value to its class.
		const TCHAR* Code = bSlot ? UnsafeCode : IncompatibleCode;
		const FProperty* Target = ToClass->FindPropertyByName(Property->GetFName());
		if (Target == nullptr)
		{
			Plan.Block(Code, FString::Printf(TEXT("%s = %s: %s has no property of this name"), *Label, *Shorten(Value), *ToClass->GetName()));
			continue;
		}
		if (!Target->SameType(Property) || Target->ArrayDim != Property->ArrayDim)
		{
			Plan.Block(Code, FString::Printf(TEXT("%s = %s: %s declares it as %s"), *Label, *Shorten(Value), *ToClass->GetName(), *Target->GetCPPType()));
			continue;
		}
		if (Target->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated | CPF_SkipSerialization))
		{
			Plan.Block(Code, FString::Printf(TEXT("%s: %s does not save this property, so a save would lose the value"), *Label, *ToClass->GetName()));
			continue;
		}
		if (Property->HasAnyPropertyFlags(CPF_ContainsInstancedReference))
		{
			Plan.Block(Code, FString::Printf(TEXT("%s: the value holds owned objects in a container or struct, and this tool does not duplicate them"), *Label));
			continue;
		}
		FCopy Copy{Property, Target, false};
		if (Referenced != nullptr && Referenced->IsIn(From))
		{
			// An owned subobject must move with a new owner. A plain copy would point into the trashed widget.
			if (!Property->HasAnyPropertyFlags(CPF_InstancedReference) || !CastField<FObjectProperty>(Property) || !CastField<FObjectProperty>(Target))
			{
				Plan.Block(Code, FString::Printf(TEXT("%s: the value is an object that the old %s owns without an instanced property"), *Label, bSlot ? TEXT("slot") : TEXT("widget")));
				continue;
			}
			Copy.bDuplicate = true;
			// The exported value is a path only, so the token needs the values of the subobject too.
			Plan.State += SavedState(Referenced) + TEXT("\n");
		}
		OutCopies.Add(Copy);
		Plan.Add(FString::Printf(TEXT("%s = %s: %s"), *Label, *Shorten(Value), Copy.bDuplicate ? TEXT("duplicated into the new owner") : TEXT("copied")));
	}
}

/** Empty when the new class has a function that a node can call instead of Old, with the same pins. */
FString WhyFunctionDiffers(const UFunction* Old, UClass* NewClass)
{
	if (Old == nullptr) return TEXT("the function does not resolve");
	const UFunction* New = NewClass->FindFunctionByName(Old->GetFName());
	if (New == nullptr) return FString::Printf(TEXT("%s has no function %s"), *NewClass->GetName(), *Old->GetName());
	if (!New->IsSignatureCompatibleWith(Old)) return FString::Printf(TEXT("%s.%s has another signature"), *NewClass->GetName(), *Old->GetName());
	if (((New->FunctionFlags ^ Old->FunctionFlags) & (FUNC_BlueprintPure | FUNC_Const | FUNC_Static)) != 0)
		return FString::Printf(TEXT("%s.%s differs in pure, const or static"), *NewClass->GetName(), *Old->GetName());
	// The signature check compares types only. A node keeps its links through pin names, so the names must match too.
	TFieldIterator<FProperty> OldIt(Old);
	TFieldIterator<FProperty> NewIt(New);
	for (; OldIt && NewIt; ++OldIt, ++NewIt)
	{
		if (OldIt->HasAnyPropertyFlags(CPF_Parm) && OldIt->GetFName() != NewIt->GetFName())
			return FString::Printf(TEXT("%s.%s names parameter %s %s"), *NewClass->GetName(), *Old->GetName(), *OldIt->GetName(), *NewIt->GetName());
	}
	return FString();
}

/** Empty when the new class has a property with the name and the type of Old. */
FString WhyTypeDiffers(const FProperty* Old, const UClass* NewClass)
{
	if (Old == nullptr) return TEXT("the member does not resolve");
	const FProperty* New = NewClass->FindPropertyByName(Old->GetFName());
	if (New == nullptr) return FString::Printf(TEXT("%s has no member %s"), *NewClass->GetName(), *Old->GetName());
	if (!New->SameType(Old) || New->ArrayDim != Old->ArrayDim) return FString::Printf(TEXT("%s declares %s as %s"), *NewClass->GetName(), *Old->GetName(), *New->GetCPPType());
	return FString();
}

/** Empty when the new class has a property that a node can read or write instead of Old. */
FString WhyPropertyDiffers(const FProperty* Old, UClass* NewClass)
{
	const FString Why = WhyTypeDiffers(Old, NewClass);
	if (!Why.IsEmpty()) return Why;
	const FProperty* New = NewClass->FindPropertyByName(Old->GetFName());
	constexpr EPropertyFlags Access = CPF_BlueprintVisible | CPF_BlueprintReadOnly | CPF_BlueprintAssignable | CPF_BlueprintCallable;
	if ((New->PropertyFlags & Access) != (Old->PropertyFlags & Access))
		return FString::Printf(TEXT("%s.%s has other Blueprint access"), *NewClass->GetName(), *Old->GetName());
	return FString();
}

bool IsDeclaredByAncestorOf(const UStruct* Owner, const UClass* NewClass)
{
	const UClass* OwnerClass = Cast<UClass>(Owner);
	if (OwnerClass == nullptr) return false;
	return OwnerClass->HasAnyClassFlags(CLASS_Interface) ? NewClass->ImplementsInterface(OwnerClass) : NewClass->IsChildOf(OwnerClass);
}

/** The class that the converted reference of a node names now. */
UClass* ReferencedClass(const FRetarget& Retarget)
{
	switch (Retarget.Field)
	{
	case ERetargetField::Function: return CastChecked<UK2Node_CallFunction>(Retarget.Node)->FunctionReference.GetMemberParentClass();
	case ERetargetField::Variable: return CastChecked<UK2Node_Variable>(Retarget.Node)->VariableReference.GetMemberParentClass();
	case ERetargetField::Delegate: return CastChecked<UK2Node_BaseMCDelegate>(Retarget.Node)->DelegateReference.GetMemberParentClass();
	case ERetargetField::BoundEvent: return CastChecked<UK2Node_ComponentBoundEvent>(Retarget.Node)->DelegateOwnerClass;
	}
	return nullptr;
}

void AddRetarget(FPlan& Plan, UEdGraphNode* Node, FName Member, ERetargetField Field)
{
	FRetarget Retarget{Node, Member, Field};
	Retarget.OldParent = ReferencedClass(Retarget);
	Plan.Retargets.Add(Retarget);
}

FString NodeLabel(const UEdGraphNode* Node)
{
	const UEdGraph* Graph = Node->GetGraph();
	return FString::Printf(TEXT("node %s (%s) in %s"), *TurboMCPNodeId::MakeForNode(Node, true),
		*Node->GetNodeTitle(ENodeTitleType::ListView).ToString(), Graph ? *Graph->GetName() : TEXT("?"));
}

/** Node identity, pin identities and links, sorted. The edit compares it before and after the refresh. */
FString LinkState(const UEdGraphNode* Node)
{
	TArray<FString> Parts;
	for (const UEdGraphPin* Pin : Node->Pins)
	{
		if (Pin == nullptr) continue;
		Parts.Add(FString::Printf(TEXT("%s:%s:%d%s"), *Pin->PinId.ToString(), *Pin->PinName.ToString(), (int32)Pin->Direction, Pin->bOrphanedPin ? TEXT(":orphan") : TEXT("")));
		for (const UEdGraphPin* Link : Pin->LinkedTo)
		{
			if (Link == nullptr || Link->GetOwningNodeUnchecked() == nullptr) continue;
			Parts.Add(FString::Printf(TEXT("%s->%s:%s"), *Pin->PinId.ToString(), *Link->GetOwningNodeUnchecked()->NodeGuid.ToString(), *Link->PinId.ToString()));
		}
	}
	Parts.Sort();
	return Node->NodeGuid.ToString() + TEXT("{") + FString::Join(Parts, TEXT(",")) + TEXT("}");
}

/** True when a pin that reads the widget value accepts a value of the new class unchanged. */
bool PinAccepts(const UEdGraphPin* Pin, const UClass* NewClass)
{
	const FEdGraphPinType& Type = Pin->PinType;
	if (Type.IsContainer() || Type.PinSubCategory == UEdGraphSchema_K2::PSC_Self) return false;
	const UClass* Class = Cast<UClass>(Type.PinSubCategoryObject.Get());
	if (Class == nullptr) return false;
	if (Type.PinCategory == UEdGraphSchema_K2::PC_Object || Type.PinCategory == UEdGraphSchema_K2::PC_SoftObject) return NewClass->IsChildOf(Class);
	if (Type.PinCategory == UEdGraphSchema_K2::PC_Interface) return NewClass->ImplementsInterface(Class);
	return false;
}

/** True when a target of a call is the replaced widget, or already has the new class. */
bool IsTargetOfNewClass(const FPlan& Plan, const UEdGraphPin* Source)
{
	const UK2Node_VariableGet* Getter = Cast<UK2Node_VariableGet>(Source->GetOwningNode());
	if (Getter != nullptr && Getter->VariableReference.IsSelfContext() && Getter->GetVarName() == Plan.Old->GetFName()) return true;
	const UClass* Class = Cast<UClass>(Source->PinType.PinSubCategoryObject.Get());
	return Class != nullptr && Class->IsChildOf(Plan.NewClass);
}

/** Plans one node that reads the widget value through Pin. */
void PlanReader(FPlan& Plan, UEdGraphPin* Pin)
{
	UEdGraphNode* Node = Pin->GetOwningNode();
	Plan.Nodes.AddUnique(Node);
	const FString Label = NodeLabel(Node);
	if (const UK2Node_DynamicCast* CastNode = Cast<UK2Node_DynamicCast>(Node))
	{
		const UClass* Target = CastNode->TargetType;
		// The cast input accepts any object, so only the cast result shows a change of the runtime flow.
		if (Target != nullptr && Plan.NewClass->IsChildOf(Target) != Plan.OldClass->IsChildOf(Target))
		{
			Plan.Block(IncompatibleCode, FString::Printf(TEXT("%s: the cast to %s %s for the old class and %s for the new class"), *Label, *Target->GetName(),
				Plan.OldClass->IsChildOf(Target) ? TEXT("succeeds") : TEXT("fails"), Plan.NewClass->IsChildOf(Target) ? TEXT("succeeds") : TEXT("fails")));
			return;
		}
	}
	if (const UK2Node_CreateDelegate* Create = Cast<UK2Node_CreateDelegate>(Node); Create != nullptr && Pin == Create->GetObjectInPin())
	{
		// The pin accepts any object. The node finds the function by name on the class of the linked widget.
		const FName FunctionName = Create->GetFunctionName();
		const UFunction* Function = Plan.OldClass->FindFunctionByName(FunctionName);
		if (Function != nullptr && IsDeclaredByAncestorOf(Function->GetOwnerClass(), Plan.NewClass))
			Plan.Add(FString::Printf(TEXT("%s: kept, the new class has the same function %s"), *Label, *FunctionName.ToString()));
		else
			Plan.Block(IncompatibleCode, FString::Printf(TEXT("%s: the node binds %s of the widget, and %s does not inherit this function"), *Label, *FunctionName.ToString(), *Plan.NewClass->GetName()));
		return;
	}
	if (const UK2Node_CallFunction* Call = Cast<UK2Node_CallFunction>(Node); Call != nullptr && Pin->PinName == UEdGraphSchema_K2::PN_Self)
	{
		// An interface message accepts any object and does nothing when the object lacks the interface.
		const UFunction* Function = Call->GetTargetFunction();
		const UClass* Interface = Function ? Function->GetOwnerClass() : nullptr;
		if (Interface != nullptr && Interface->HasAnyClassFlags(CLASS_Interface) && Plan.OldClass->ImplementsInterface(Interface) != Plan.NewClass->ImplementsInterface(Interface))
		{
			Plan.Block(IncompatibleCode, FString::Printf(TEXT("%s: the message needs the interface %s, and only one of the two classes has it"), *Label, *Interface->GetName()));
			return;
		}
	}
	if (PinAccepts(Pin, Plan.NewClass))
	{
		Plan.Add(FString::Printf(TEXT("%s pin %s: kept, the pin accepts %s"), *Label, *Pin->PinName.ToString(), *Plan.NewClass->GetName()));
		return;
	}
	// The pin needs the old class: only a member access on the widget can move to the same member of the new class.
	if (Pin->PinName == UEdGraphSchema_K2::PN_Self)
	{
		// The node has one member reference for all its targets, so a conversion would break a target of another class.
		if (Pin->LinkedTo.Num() > 1 && Pin->LinkedTo.ContainsByPredicate([&Plan](const UEdGraphPin* Source) { return !IsTargetOfNewClass(Plan, Source); }))
		{
			Plan.Block(IncompatibleCode, FString::Printf(TEXT("%s: the node has %d targets, and a conversion for this widget would break another target. Give this widget its own node first"), *Label, Pin->LinkedTo.Num()));
			return;
		}
		if (const UK2Node_CallFunction* Call = Cast<UK2Node_CallFunction>(Node))
		{
			const UFunction* Function = Call->GetTargetFunction();
			const FString Why = WhyFunctionDiffers(Function, Plan.NewClass);
			if (Why.IsEmpty())
			{
				AddRetarget(Plan, Node, Function->GetFName(), ERetargetField::Function);
				Plan.Add(FString::Printf(TEXT("%s: converted, calls %s.%s"), *Label, *Plan.NewClass->GetName(), *Function->GetName()));
			}
			else
				Plan.Block(IncompatibleCode, FString::Printf(TEXT("%s: %s"), *Label, *Why));
			return;
		}
		if (const UK2Node_Variable* Variable = Cast<UK2Node_Variable>(Node))
		{
			const FProperty* Property = Variable->GetPropertyForVariable();
			const FString Why = WhyPropertyDiffers(Property, Plan.NewClass);
			if (Why.IsEmpty())
			{
				AddRetarget(Plan, Node, Property->GetFName(), ERetargetField::Variable);
				Plan.Add(FString::Printf(TEXT("%s: converted, uses %s.%s"), *Label, *Plan.NewClass->GetName(), *Property->GetName()));
			}
			else
				Plan.Block(IncompatibleCode, FString::Printf(TEXT("%s: %s"), *Label, *Why));
			return;
		}
		if (const UK2Node_BaseMCDelegate* Delegate = Cast<UK2Node_BaseMCDelegate>(Node))
		{
			const FProperty* Property = Delegate->GetProperty();
			const FString Why = WhyPropertyDiffers(Property, Plan.NewClass);
			if (Why.IsEmpty())
			{
				AddRetarget(Plan, Node, Property->GetFName(), ERetargetField::Delegate);
				Plan.Add(FString::Printf(TEXT("%s: converted, uses %s.%s"), *Label, *Plan.NewClass->GetName(), *Property->GetName()));
			}
			else
				Plan.Block(IncompatibleCode, FString::Printf(TEXT("%s: %s"), *Label, *Why));
			return;
		}
	}
	Plan.Block(IncompatibleCode, FString::Printf(TEXT("%s pin %s: the pin type %s does not accept %s, and this tool does not convert this node"),
		*Label, *Pin->PinName.ToString(), *UEdGraphSchema_K2::TypeToText(Pin->PinType).ToString(), *Plan.NewClass->GetName()));
}

/** Plans every graph reference to the widget variable: getters and their readers, setters, bound events, member calls. */
void PlanGraphs(FPlan& Plan)
{
	const FName Name = Plan.Old->GetFName();
	TArray<UEdGraph*> Graphs;
	Plan.Blueprint->GetAllGraphs(Graphs);
	TArray<UEdGraphPin*> Readers;
	for (const UEdGraph* Graph : Graphs)
	{
		if (Graph == nullptr) continue;
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (UK2Node_VariableGet* Getter = Cast<UK2Node_VariableGet>(Node))
			{
				if (!Getter->VariableReference.IsSelfContext() || Getter->GetVarName() != Name) continue;
				Plan.Nodes.AddUnique(Node);
				Plan.Add(FString::Printf(TEXT("%s: kept, its value pin takes %s at the next compile"), *NodeLabel(Node), *Plan.NewClass->GetName()));
				if (const UEdGraphPin* Value = Getter->GetValuePin()) Readers.Append(Value->LinkedTo);
			}
			else if (const UK2Node_VariableSet* Setter = Cast<UK2Node_VariableSet>(Node))
			{
				if (Setter->VariableReference.IsSelfContext() && Setter->GetVarName() == Name)
					Plan.Block(IncompatibleCode, FString::Printf(TEXT("%s: the node writes the widget variable, and this tool does not convert a write"), *NodeLabel(Node)));
			}
			else if (UK2Node_ComponentBoundEvent* Event = Cast<UK2Node_ComponentBoundEvent>(Node))
			{
				if (Event->ComponentPropertyName != Name) continue;
				Plan.Nodes.AddUnique(Node);
				const FMulticastDelegateProperty* Delegate = Event->GetTargetDelegateProperty();
				const FString Label = FString::Printf(TEXT("%s bound event %s"), *NodeLabel(Node), *Event->DelegatePropertyName.ToString());
				if (Delegate == nullptr)
					Plan.Block(IncompatibleCode, Label + TEXT(": the delegate does not resolve on the old class"));
				else if (Event->DelegateOwnerClass != nullptr && Plan.NewClass->IsChildOf(Event->DelegateOwnerClass))
					Plan.Add(Label + TEXT(": kept, the new class has the same delegate"));
				else
				{
					const FMulticastDelegateProperty* NewDelegate = FindFProperty<FMulticastDelegateProperty>(Plan.NewClass, Event->DelegatePropertyName);
					if (NewDelegate != nullptr && NewDelegate->SameType(Delegate))
					{
						AddRetarget(Plan, Node, Event->DelegatePropertyName, ERetargetField::BoundEvent);
						Plan.Add(Label + FString::Printf(TEXT(": converted, binds %s.%s"), *Plan.NewClass->GetName(), *Event->DelegatePropertyName.ToString()));
					}
					else
						Plan.Block(IncompatibleCode, Label + FString::Printf(TEXT(": %s has no delegate %s with the same signature"), *Plan.NewClass->GetName(), *Event->DelegatePropertyName.ToString()));
				}
			}
			else if (UK2Node_CallFunctionOnMember* MemberCall = Cast<UK2Node_CallFunctionOnMember>(Node))
			{
				if (!MemberCall->MemberVariableToCallOn.IsSelfContext() || MemberCall->MemberVariableToCallOn.GetMemberName() != Name) continue;
				Plan.Nodes.AddUnique(Node);
				const UFunction* Function = MemberCall->GetTargetFunction();
				const FString Label = NodeLabel(Node);
				if (Function != nullptr && IsDeclaredByAncestorOf(Function->GetOwnerClass(), Plan.NewClass))
					Plan.Add(Label + TEXT(": kept, the new class has the same function"));
				else if (const FString Why = WhyFunctionDiffers(Function, Plan.NewClass); Why.IsEmpty())
				{
					AddRetarget(Plan, Node, Function->GetFName(), ERetargetField::Function);
					Plan.Add(FString::Printf(TEXT("%s: converted, calls %s.%s"), *Label, *Plan.NewClass->GetName(), *Function->GetName()));
				}
				else
					Plan.Block(IncompatibleCode, FString::Printf(TEXT("%s: %s"), *Label, *Why));
			}
		}
	}
	// Reroute nodes pass the value on. Every other reader decides here.
	TSet<const UEdGraphNode*> Visited;
	for (int32 Index = 0; Index < Readers.Num(); ++Index)
	{
		UEdGraphPin* Pin = Readers[Index];
		if (Pin == nullptr || Pin->GetOwningNodeUnchecked() == nullptr) continue;
		if (const UK2Node_Knot* Knot = Cast<UK2Node_Knot>(Pin->GetOwningNode()))
		{
			bool bSeen = false;
			Visited.Add(Knot, &bSeen);
			if (bSeen) continue;
			Plan.Nodes.AddUnique(Pin->GetOwningNode());
			if (const UEdGraphPin* Out = Knot->GetOutputPin()) Readers.Append(Out->LinkedTo);
			continue;
		}
		PlanReader(Plan, Pin);
	}
	for (const UEdGraphNode* Node : Plan.Nodes) Plan.State += LinkState(Node) + TEXT("\n");
}

/** Empty when the new class has a setter that an animation can call instead of the setter of the old class. */
FString WhySetterDiffers(const FProperty* Old, const UClass* OldClass, const UClass* NewClass, FName PropertyName)
{
	const FProperty* New = NewClass->FindPropertyByName(Old->GetFName());
	// The sequencer calls the setter of the property, or a function named Set<Property> without the b of a bool.
	if (New->HasSetter()) return FString();
	FString Name = PropertyName.ToString();
	if (Old->IsA<FBoolProperty>()) Name.RemoveFromStart(TEXT("b"), ESearchCase::CaseSensitive);
	const FName Setter(*(TEXT("Set") + Name));
	const UFunction* OldSetter = OldClass->FindFunctionByName(Setter);
	const UFunction* NewSetter = NewClass->FindFunctionByName(Setter);
	if (NewSetter == nullptr && (OldSetter != nullptr || Old->HasSetter()))
		return FString::Printf(TEXT("%s has no setter for %s, so the animation would not update the widget"), *NewClass->GetName(), *PropertyName.ToString());
	if (NewSetter != nullptr && OldSetter != nullptr && !NewSetter->IsSignatureCompatibleWith(OldSetter))
		return FString::Printf(TEXT("%s.%s has another signature"), *NewClass->GetName(), *Setter.ToString());
	return FString();
}

/** The class that the animation records for an animated object. Does not load it. */
const UClass* RecordedClass(UMovieScene* MovieScene, const FGuid& Binding)
{
	const FMovieScenePossessable* Possessable = MovieScene->FindPossessable(Binding);
	return Possessable ? Possessable->GetLoadedPossessedObjectClass() : nullptr;
}

/**
 * Plans one animation binding of an object whose class changes: the replaced widget, or the slot of one of its children.
 * The binding finds the object by the widget name, so only the tracks depend on the class.
 */
void PlanAnimation(FPlan& Plan, const UWidgetAnimation& Animation, const FWidgetAnimationBinding& Binding, const FString& Owner,
	const UObject* Old, UClass* NewClass, const TArray<FCopy>& Copies, const TCHAR* Code)
{
	const FString Prefix = FString::Printf(TEXT("animation %s of %s"), *Animation.GetName(), *Owner);
	if (Binding.DynamicBinding.Function != nullptr)
	{
		Plan.Block(Code, FString::Printf(TEXT("%s: the function %s resolves the animated object at run time, and this tool cannot check it"), *Prefix, *Binding.DynamicBinding.Function->GetName()));
		return;
	}
	UMovieScene* MovieScene = Animation.GetMovieScene();
	const FMovieSceneBinding* SceneBinding = MovieScene ? MovieScene->FindBinding(Binding.AnimationGuid) : nullptr;
	Plan.Add(FString::Printf(TEXT("%s: binding %s kept by name, %d tracks"), *Prefix, *Binding.AnimationGuid.ToString(EGuidFormats::Digits), SceneBinding ? SceneBinding->GetTracks().Num() : 0));
	if (SceneBinding == nullptr) return;
	const UClass* OldClass = Old->GetClass();
	for (const UMovieSceneTrack* Track : SceneBinding->GetTracks())
	{
		if (Track == nullptr) continue;
		FString Path;
		FName PropertyName;
		const UMovieSceneWidgetMaterialTrack* MaterialTrack = Cast<UMovieSceneWidgetMaterialTrack>(Track);
		if (const UMovieScenePropertyTrack* PropertyTrack = Cast<UMovieScenePropertyTrack>(Track))
		{
			Path = PropertyTrack->GetPropertyPath().ToString();
			PropertyName = PropertyTrack->GetPropertyName();
		}
		else if (MaterialTrack != nullptr)
			Path = FString::JoinBy(MaterialTrack->GetBrushPropertyNamePath(), TEXT("."), [](FName Name) { return Name.ToString(); });
		else
		{
			Plan.Block(Code, FString::Printf(TEXT("%s, track %s (%s): this tool cannot check what the track uses"), *Prefix, *Track->GetTrackName().ToString(), *Track->GetClass()->GetName()));
			continue;
		}
		const FString Label = FString::Printf(TEXT("%s, track %s (%s)"), *Prefix, *Path, *Track->GetClass()->GetName());
		// The same type of the first member gives the same type to each nested member of the path.
		int32 HeadLength = 0;
		while (HeadLength < Path.Len() && Path[HeadLength] != TEXT('.') && Path[HeadLength] != TEXT('[')) ++HeadLength;
		const FProperty* Property = OldClass->FindPropertyByName(FName(*Path.Left(HeadLength)));
		FString Why = WhyTypeDiffers(Property, NewClass);
		if (Why.IsEmpty() && MaterialTrack == nullptr) Why = WhySetterDiffers(Property, OldClass, NewClass, PropertyName);
		// A material track changes the material that the value holds, so the new widget must get the same value.
		if (Why.IsEmpty() && MaterialTrack != nullptr && !Copies.ContainsByPredicate([Property](const FCopy& Copy) { return Copy.From == Property; })
			&& !SameValue(Property, Old, NewClass->FindPropertyByName(Property->GetFName()), NewClass->GetDefaultObject()))
			Why = FString::Printf(TEXT("the default material value of %s differs"), *NewClass->GetName());
		if (Why.IsEmpty()) Plan.Add(Label + TEXT(": kept, the new class has the same animated property"));
		else Plan.Block(Code, FString::Printf(TEXT("%s: %s"), *Label, *Why));
	}
	if (MovieScene->FindPossessable(Binding.AnimationGuid) != nullptr)
		Plan.AnimatedObjects.Add({MovieScene, Binding.AnimationGuid, RecordedClass(MovieScene, Binding.AnimationGuid), NewClass});
}

void PlanAnimations(FPlan& Plan)
{
	const FName Name = Plan.Old->GetFName();
	for (const UWidgetAnimation* Animation : Plan.Blueprint->Animations)
	{
		if (Animation == nullptr) continue;
		for (const FWidgetAnimationBinding& Binding : Animation->AnimationBindings)
		{
			if (Binding.bIsRootWidget) continue;
			// WidgetName names the widget. SlotWidgetName is set when the animated object is the slot that holds this widget.
			const bool bSlot = !Binding.SlotWidgetName.IsNone();
			if (Binding.WidgetName == Name)
			{
				if (bSlot) Plan.Add(FString::Printf(TEXT("animation %s of the parent slot: kept, the slot object stays"), *Animation->GetName()));
				else PlanAnimation(Plan, *Animation, Binding, TEXT("the widget"), Plan.Old, Plan.NewClass, Plan.Copies, IncompatibleCode);
				continue;
			}
			if (!bSlot) continue;
			const FChild* Child = Plan.Children.FindByPredicate([&Binding](const FChild& Item) { return Item.Widget->GetFName() == Binding.WidgetName; });
			if (Child == nullptr) continue;
			const FString Owner = FString::Printf(TEXT("the slot of child %s"), *Child->Widget->GetName());
			if (Child->bSameSlotClass)
				Plan.Add(FString::Printf(TEXT("animation %s of %s: kept, the slot class stays"), *Animation->GetName(), *Owner));
			else
				PlanAnimation(Plan, *Animation, Binding, Owner, Child->OldSlot, CastChecked<UPanelWidget>(Plan.NewClass->GetDefaultObject())->GetSlotClass(), Child->SlotCopies, UnsafeCode);
		}
	}
}

/** Plans a designer binding whose source path goes through the variable of the widget, for example Title.Text. */
void PlanBindingSource(FPlan& Plan, const FDelegateEditorBinding& Binding, FName Name)
{
	// The first segment is a member of the user widget itself.
	const TArray<FEditorPropertyPathSegment>& Segments = Binding.SourcePath.Segments;
	if (Segments.IsEmpty() || Segments[0].GetMemberName() != Name) return;
	const FString Label = FString::Printf(TEXT("designer binding of %s.%s reads the widget (%s)"), *Binding.ObjectName, *Binding.PropertyName.ToString(), *Binding.SourcePath.GetDisplayText().ToString());
	if (Segments.Num() == 1)
		Plan.Block(IncompatibleCode, Label + TEXT(": the binding gives the widget itself, and this tool cannot check its use"));
	else if (IsDeclaredByAncestorOf(Cast<UClass>(Segments[1].GetStruct()), Plan.NewClass))
		Plan.Add(Label + TEXT(": kept, the new class has the same member"));
	else
		Plan.Block(IncompatibleCode, Label + FString::Printf(TEXT(": %s does not inherit the member %s"), *Plan.NewClass->GetName(), *Segments[1].GetMemberName().ToString()));
}

/** Plans the bindings of one Blueprint extension, for example the view bindings of a viewmodel. */
void PlanExtension(FPlan& Plan, const UBlueprintExtension& Extension, FName Name)
{
	const FString Owner = Extension.GetClass()->GetName();
	// Read by reflection: the module of an extension is optional, and an extension can name a widget and not report it.
	int32 Named = 0;
	int32 Whole = 0;
	TArray<UObject*> Objects;
	GetObjectsWithOuter(&Extension, Objects, EGetObjectsFlags::IncludeNestedObjects, RF_Transient, EInternalObjectFlags::Garbage);
	Objects.Add(const_cast<UBlueprintExtension*>(&Extension));
	for (const UObject* Object : Objects)
	{
		for (TPropertyValueIterator<FNameProperty> It(Object->GetClass(), Object); It; ++It)
		{
			const FNameProperty* Property = It.Key();
			// Only these two names hold a widget name. A viewmodel field can have the name of the widget too.
			if (Property->GetFName() != TEXT("WidgetName") && Property->GetFName() != TEXT("TargetName")) continue;
			if (Property->GetPropertyValue(It.Value()) != Name) continue;
			++Named;
			// A property path of a view binding has a list of members. An empty list means the widget itself.
			const FArrayProperty* Members = FindFProperty<FArrayProperty>(Property->GetOwnerStruct(), TEXT("Paths"));
			if (Members == nullptr) continue;
			const uint8* Container = static_cast<const uint8*>(It.Value()) - Property->GetOffset_ForInternal();
			Whole += FScriptArrayHelper_InContainer(Members, Container).Num() == 0 ? 1 : 0;
		}
	}
	TSet<FName> Properties;
	TSet<FName> Functions;
	if (const UWidgetBlueprintExtension* WidgetExtension = Cast<UWidgetBlueprintExtension>(&Extension))
		WidgetExtension->GatherWidgetMemberReferences(Name, Plan.OldClass, Properties, Functions);
	if (Whole > 0 || (Named > 0 && Properties.IsEmpty() && Functions.IsEmpty()))
		Plan.Block(IncompatibleCode, FString::Printf(TEXT("extension %s names the widget %d times without a member that this tool can check"), *Owner, Whole > 0 ? Whole : Named));
	// The extension stores the class that declares the member, so a member with the same name on another class is no match.
	auto PlanMember = [&Plan, &Owner](FName Member, const UClass* Declaring)
	{
		const FString Label = FString::Printf(TEXT("extension %s uses %s"), *Owner, *Member.ToString());
		if (IsDeclaredByAncestorOf(Declaring, Plan.NewClass)) Plan.Add(Label + TEXT(": kept, the new class inherits it"));
		else Plan.Block(IncompatibleCode, FString::Printf(TEXT("%s: %s does not inherit this member of %s"), *Label, *Plan.NewClass->GetName(), *GetNameSafe(Declaring)));
	};
	for (const FName Member : Properties)
	{
		const FProperty* Property = Plan.OldClass->FindPropertyByName(Member);
		PlanMember(Member, Property ? Property->GetOwnerClass() : nullptr);
	}
	for (const FName Member : Functions)
	{
		const UFunction* Function = Plan.OldClass->FindFunctionByName(Member);
		PlanMember(Member, Function ? Function->GetOwnerClass() : nullptr);
	}
}

/** Plans designer bindings, animations, navigation, desired focus and extension references. */
void PlanDesignerReferences(FPlan& Plan)
{
	const FName Name = Plan.Old->GetFName();
	const FString NameText = Name.ToString();
	for (const FDelegateEditorBinding& Binding : Plan.Blueprint->Bindings)
	{
		PlanBindingSource(Plan, Binding, Name);
		if (Binding.ObjectName != NameText) continue;
		// A property binding sets the delegate <Property>Delegate; an event binding sets the delegate <Property>.
		const FName Bindable(*(Binding.PropertyName.ToString() + TEXT("Delegate")));
		const FDelegateProperty* OldDelegate = FindFProperty<FDelegateProperty>(Plan.OldClass, Bindable);
		if (OldDelegate == nullptr) OldDelegate = FindFProperty<FDelegateProperty>(Plan.OldClass, Binding.PropertyName);
		const FDelegateProperty* NewDelegate = OldDelegate ? FindFProperty<FDelegateProperty>(Plan.NewClass, OldDelegate->GetFName()) : nullptr;
		const FString Label = FString::Printf(TEXT("designer binding %s -> %s"), *Binding.PropertyName.ToString(),
			Binding.FunctionName.IsNone() ? *Binding.SourcePath.GetDisplayText().ToString() : *Binding.FunctionName.ToString());
		// The line shows the display text only. The token needs the kind, the guid and the full source path.
		FDelegateEditorBinding::StaticStruct()->ExportText(Plan.State, &Binding, nullptr, nullptr, PPF_None, nullptr);
		Plan.State += TEXT("\n");
		if (NewDelegate != nullptr && NewDelegate->SameType(OldDelegate))
			Plan.Add(Label + TEXT(": kept, the new class has the same bindable delegate"));
		else
			Plan.Block(IncompatibleCode, Label + FString::Printf(TEXT(": %s has no bindable delegate for %s with the same signature"), *Plan.NewClass->GetName(), *Binding.PropertyName.ToString()));
	}
	PlanAnimations(Plan);
	int32 Navigation = 0;
	Plan.Blueprint->WidgetTree->ForEachWidget([&Plan, &Navigation, Name](UWidget* Item)
	{
		if (Item->Navigation == nullptr) return;
		for (const FWidgetNavigationData* Rule : {&Item->Navigation->Up, &Item->Navigation->Down, &Item->Navigation->Left,
			&Item->Navigation->Right, &Item->Navigation->Next, &Item->Navigation->Previous})
		{
			if (Rule->Rule != EUINavigationRule::Explicit || Rule->WidgetToFocus != Name) continue;
			++Navigation;
			Plan.State += TEXT("navigation ") + Item->GetName() + TEXT("\n");
		}
	});
	if (Navigation > 0) Plan.Add(FString::Printf(TEXT("explicit navigation rules that name the widget: %d, kept by name"), Navigation));
	const UUserWidget* Defaults = Plan.Blueprint->GeneratedClass ? Cast<UUserWidget>(Plan.Blueprint->GeneratedClass->GetDefaultObject(false)) : nullptr;
	if (Defaults != nullptr && Defaults->GetDesiredFocusWidgetName() == Name) Plan.Add(TEXT("desired focus widget: kept by name"));
	for (const TObjectPtr<UBlueprintExtension>& Extension : Plan.Blueprint->GetExtensions())
		if (Extension != nullptr) PlanExtension(Plan, *Extension, Name);
}

/** Blocks a view that game code fills at run time when the new class has no such view. The tool never invents a migration of its data. */
void PlanDataView(FPlan& Plan)
{
	const FString NewName = Plan.NewClass->GetName();
	const FString OldName = Plan.Old->GetName();
	FString Fill;
	if (Plan.Old->IsA<UListViewBase>() && !Plan.NewClass->IsChildOf<UListViewBase>())
	{
		Plan.Block(UnsafeCode, FString::Printf(TEXT("list items: game code gives them to the list at run time (SetListItems, AddItem), and %s has no item list"), *NewName));
		const FProperty* Mode = Plan.OldClass->FindPropertyByName(TEXT("SelectionMode"));
		Plan.Block(UnsafeCode, FString::Printf(TEXT("selection and scroll position (selection mode %s): the list keeps them for each item, and %s has neither"), Mode ? *ExportValue(Mode, Plan.Old) : TEXT("unknown"), *NewName));
		Plan.Block(UnsafeCode, FString::Printf(TEXT("entry widgets (%s): the list makes one for each visible item and gives it the item (OnListItemObjectSet), and %s does not"),
			*GetNameSafe(CastChecked<UListViewBase>(Plan.Old)->GetEntryWidgetClass()), *NewName));
		Fill = TEXT("make one entry for each item (BP_CreateEntry of a DynamicEntryBox), give the item to the entry, and keep the selection in the entries or in your own code");
	}
	else if (Plan.Old->IsA<UDynamicEntryBoxBase>() && !Plan.NewClass->IsChildOf<UDynamicEntryBoxBase>())
	{
		Plan.Block(UnsafeCode, FString::Printf(TEXT("entry widgets: game code makes them at run time (CreateEntry, BP_CreateEntry), and %s has no such entries"), *NewName));
		Fill = TEXT("give the new widget the content that the entries showed");
	}
	else
		return;
	Plan.SafeSteps = FString::Printf(TEXT("Safe steps: 1. Keep %s, and add a %s with another name next to it (EditTurboMCPWidgetAdd). 2. In the graph or in C++, %s. ")
		TEXT("3. Move each reference of a blocked line to the new widget, then compile and test. 4. Remove %s (EditTurboMCPWidgetRemove)."), *OldName, *NewName, *Fill, *OldName);
}

/** Plans the content of the named slots of a replaced host. */
void PlanNamedSlots(FPlan& Plan)
{
	if (Plan.Old->IsA<UNamedSlot>() && !Plan.NewClass->IsChildOf<UNamedSlot>())
		Plan.Block(UnsafeCode, FString::Printf(TEXT("the widget is the named slot %s of this Widget Blueprint: placed instances and child Blueprints can hold content in it, and they would lose it"), *Plan.Old->GetName()));
	const INamedSlotInterface* Host = Cast<INamedSlotInterface>(Plan.Old);
	if (Host == nullptr) return;
	TArray<FName> SlotNames;
	Host->GetSlotNames(SlotNames);
	if (Plan.Old->IsA<UUserWidget>())
	{
		// The list can hold content of a slot that the class no longer has. The designer hides it, but the asset saves it.
		static const FProperty* const Bindings = UUserWidget::StaticClass()->FindPropertyByName(TEXT("NamedSlotBindings"));
		for (const FNamedSlotBinding& Binding : *Bindings->ContainerPtrToValuePtr<TArray<FNamedSlotBinding>>(Plan.Old)) SlotNames.AddUnique(Binding.Name);
	}
	TArray<FName> NewNames;
	if (const INamedSlotInterface* NewHost = Cast<INamedSlotInterface>(Plan.NewClass->GetDefaultObject())) NewHost->GetSlotNames(NewNames);
	for (const FName SlotName : SlotNames)
	{
		UWidget* Content = Host->GetContentForSlot(SlotName);
		if (Content == nullptr) continue;
		const FString Label = FString::Printf(TEXT("named slot %s holds %s"), *SlotName.ToString(), *Content->GetName());
		if (!NewNames.Contains(SlotName))
			Plan.Block(UnsafeCode, Label + FString::Printf(TEXT(", and %s has no named slot %s"), *Plan.NewClass->GetName(), *SlotName.ToString()));
		else if (Content->Slot != nullptr)
			// An initialized host puts the content in its own inner tree. The move would leave the content in that tree.
			Plan.Block(UnsafeCode, Label + TEXT(", and the old widget has a live inner tree. Save this Blueprint and load it again, then preview again"));
		else
		{
			Plan.SlotContents.Add({SlotName, Content});
			Plan.Add(Label + TEXT(": kept, the new class has the same named slot"));
		}
	}
}

/** Plans the move of the children of a replaced panel. */
void PlanChildren(FPlan& Plan)
{
	const UPanelWidget* OldPanel = Cast<UPanelWidget>(Plan.Old);
	const int32 Count = OldPanel ? OldPanel->GetChildrenCount() : 0;
	Plan.Add(FString::Printf(TEXT("children: %d"), Count));
	if (Count == 0) return;
	const UPanelWidget* NewPanel = Cast<UPanelWidget>(Plan.NewClass->GetDefaultObject());
	if (NewPanel == nullptr || (Count > 1 && !NewPanel->CanHaveMultipleChildren()))
	{
		TArray<FString> Names;
		Names.Reserve(Count);
		for (const UWidget* Child : OldPanel->GetAllChildren()) Names.Add(GetNameSafe(Child));
		Plan.Block(UnsafeCode, FString::Printf(TEXT("the old widget is a panel with %d children, and %s %s. The replacement would lose: %s"), Count, *Plan.NewClass->GetName(),
			NewPanel ? TEXT("holds one child only") : TEXT("is not a panel"), *FString::Join(Names, TEXT(", "))));
		Plan.SafeSteps = FString::Printf(TEXT("Safe steps: use a panel class that holds %d children, or move the named children to another panel first. Then preview again."), Count);
		return;
	}
	UClass* NewSlotClass = NewPanel->GetSlotClass();
	if (NewSlotClass == nullptr)
	{
		Plan.Block(UnsafeCode, FString::Printf(TEXT("%s reports no slot class"), *Plan.NewClass->GetName()));
		return;
	}
	for (int32 Index = 0; Index < Count; ++Index)
	{
		FChild Child;
		Child.Widget = OldPanel->GetChildAt(Index);
		Child.OldSlot = Child.Widget ? Child.Widget->Slot.Get() : nullptr;
		if (Child.Widget == nullptr || Child.OldSlot == nullptr)
		{
			Plan.Block(UnsafeCode, FString::Printf(TEXT("child %d has no widget or no slot"), Index));
			continue;
		}
		Child.bSameSlotClass = Child.OldSlot->GetClass() == NewSlotClass;
		const FString Owner = FString::Printf(TEXT("child %d %s slot"), Index, *Child.Widget->GetName());
		Plan.Add(FString::Printf(TEXT("%s: %s -> %s%s"), *Owner, *Child.OldSlot->GetClass()->GetName(), *NewSlotClass->GetName(),
			Child.bSameSlotClass ? TEXT(", every value copied") : TEXT("")));
		if (Child.bSameSlotClass)
		{
			// The old slot is the template of the new slot. Its values still go into the token.
			Plan.State += SavedState(Child.OldSlot) + TEXT("\n");
		}
		else
			PlanValues(Plan, *Owner, Child.OldSlot, NewSlotClass, /*bSlot=*/true, Child.SlotCopies);
		Plan.Children.Add(MoveTemp(Child));
	}
}

/** Returns an empty string on success, else the refusal message. Sets OutCode to the refusal code. */
FString ResolveClass(const FString& Input, UClass*& OutClass, FString& OutCode)
{
	const FString Path = Input.TrimStartAndEnd();
	OutClass = nullptr;
	if (Path.StartsWith(TEXT("/Script/")))
	{
		OutClass = LoadObject<UClass>(nullptr, *Path);
		if (OutClass == nullptr)
		{
			OutCode = TEXT("class_unresolved");
			return FString::Printf(TEXT("No class %s is loaded. Use /Script/Module.Class, for example /Script/UMG.RichTextBlock."), *Path);
		}
	}
	else
	{
		FTurboMCPAssetResolver::FResolved Resolved;
		const FString Error = FTurboMCPAssetResolver::Resolve(Path, Resolved);
		if (!Error.IsEmpty())
		{
			OutCode = Error.Contains(TEXT("ambiguous")) || Error.Contains(TEXT("more than one")) ? TEXT("class_ambiguous") : TEXT("class_unresolved");
			return TEXT("NewClass: ") + Error.Replace(TEXT("error: "), TEXT(""));
		}
		const UWidgetBlueprint* Source = LoadObject<UWidgetBlueprint>(nullptr, *Resolved.ObjectPath);
		if (Source == nullptr)
		{
			OutCode = TEXT("invalid_class");
			return TEXT("NewClass must be a Widget Blueprint or a native widget class path such as /Script/UMG.TextBlock.");
		}
		if (Source->GeneratedClass == nullptr || (Source->Status != BS_UpToDate && Source->Status != BS_UpToDateWithWarnings))
		{
			OutCode = TEXT("compile_required");
			return FString::Printf(TEXT("Compile the Widget Blueprint %s first, so that its class is current."), *Source->GetPathName());
		}
		OutClass = Source->GeneratedClass;
	}
	if (!OutClass->IsChildOf(UWidget::StaticClass()))
	{
		OutCode = TEXT("invalid_class");
		return FString::Printf(TEXT("%s is not a widget class."), *OutClass->GetPathName());
	}
	if (OutClass->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists))
	{
		OutCode = TEXT("invalid_class");
		return FString::Printf(TEXT("%s is abstract, deprecated or replaced by a newer class. Use a concrete, current class, for example a Widget Blueprint child of it."), *OutClass->GetPathName());
	}
	OutCode.Reset();
	return FString();
}

/** True when the class or a widget that its designer tree places depends on the Blueprint itself. */
bool DependsOn(UClass* Class, const UWidgetBlueprint* Blueprint)
{
	TArray<UClass*> Pending{Class};
	TSet<UClass*> Visited;
	while (!Pending.IsEmpty())
	{
		UClass* Current = Pending.Pop();
		bool bSeen = false;
		if (Current == nullptr) continue;
		Visited.Add(Current, &bSeen);
		if (bSeen) continue;
		if (Current->ClassGeneratedBy == Blueprint) return true;
		Pending.Add(Current->GetSuperClass());
		if (const UWidgetBlueprint* Dependency = Cast<UWidgetBlueprint>(Current->ClassGeneratedBy))
			if (Dependency->WidgetTree) Dependency->WidgetTree->ForEachWidget([&Pending](UWidget* Item) { Pending.Add(Item->GetClass()); });
	}
	return false;
}

struct FRun
{
	FTurboMCPResult Result;

	FRun()
	{
		Result.OperationId = FTurboMCPResult::NewOperationId();
		Result.Compile = ETurboMCPResultCompile::NotRun;
	}

	FString Respond(const FString& Body) const { return Result.AppendTo(Body); }

	FString Refuse(const TCHAR* Code, const FString& Message)
	{
		Result.Outcome = ETurboMCPResultOutcome::Refused;
		Result.Code = Code;
		return Respond(TEXT("refused: ") + Message + TEXT("\nNothing changed."));
	}
};

FString Body(const FPlan& Plan)
{
	FString Text = FString::Join(Plan.Lines, TEXT("\n"));
	if (!Plan.Blocked.IsEmpty()) Text += FString::Printf(TEXT("\nblocked (%d):\n  "), Plan.Blocked.Num()) + FString::Join(Plan.Blocked, TEXT("\n  "));
	if (Plan.Omitted > 0) Text += FString::Printf(TEXT("\n(%d more lines not shown. The confirm token covers them.)"), Plan.Omitted);
	return Text;
}

/** Builds the plan. Returns an empty string when the edit can apply it, otherwise the complete answer: a refusal or unchanged. */
FString BuildPlan(FRun& Run, const FString& Asset, const FString& Widget, const FString& NewClass, bool bEdit, FPlan& Plan)
{
	if (!IsInGameThread() || GEditor == nullptr || GEditor->IsPlaySessionInProgress() || TurboMCPTransactionGuard::IsForeignTransactionActive()
		|| (bEdit && !GEditor->CanTransact()))
		return Run.Refuse(TEXT("editor_not_idle"), TEXT("Use an idle editor outside play sessions and active transactions."));
	const FString WidgetName = Widget.TrimStartAndEnd();
	if (Asset.TrimStartAndEnd().IsEmpty() || WidgetName.IsEmpty() || WidgetName.Len() >= NAME_SIZE || NewClass.TrimStartAndEnd().IsEmpty())
		return Run.Refuse(TEXT("invalid_request"), TEXT("Asset, Widget and NewClass are all required. Widget is the exact designer name from ReadTurboMCPWidgetTree."));

	FTurboMCPAssetResolver::FResolved Resolved;
	const FString ResolveError = FTurboMCPAssetResolver::Resolve(Asset, Resolved);
	if (!ResolveError.IsEmpty()) return Run.Refuse(TEXT("asset_unresolved"), ResolveError.Replace(TEXT("error: "), TEXT("")));
	Plan.Blueprint = LoadObject<UWidgetBlueprint>(nullptr, *Resolved.ObjectPath);
	if (Plan.Blueprint == nullptr || Plan.Blueprint->WidgetTree == nullptr)
		return Run.Refuse(TEXT("invalid_target"), TEXT("Asset must be a Widget Blueprint with a designer tree."));
	if (Plan.Blueprint->bBeingCompiled || Plan.Blueprint->bQueuedForCompilation)
		return Run.Refuse(TEXT("compile_in_progress"), TEXT("The Widget Blueprint is compiling. Try again after the compile ends."));
	Run.Result.Assets.Add(Plan.Blueprint->GetPathName());
	UWidgetTree* Tree = Plan.Blueprint->WidgetTree;
	Plan.Old = Tree->FindWidget(FName(*WidgetName));
	if (Plan.Old == nullptr)
		return Run.Refuse(TEXT("widget_not_found"), TEXT("The Widget Blueprint has no widget with this exact name. Use ReadTurboMCPWidgetTree."));
	Plan.OldClass = Plan.Old->GetClass();

	FString Code;
	FString Error = ResolveClass(NewClass, Plan.NewClass, Code);
	if (!Error.IsEmpty()) return Run.Refuse(*Code, Error);
	if (DependsOn(Plan.NewClass, Plan.Blueprint))
		return Run.Refuse(TEXT("invalid_class"), FString::Printf(TEXT("%s depends on this Widget Blueprint, so the replacement would create a circular widget dependency."), *Plan.NewClass->GetPathName()));

	const FName Name = Plan.Old->GetFName();
	Tree->ForEachWidget([&Plan](UWidget* Item)
	{
		const UPanelWidget* Owner = Item->GetParent();
		Plan.State += FString::Printf(TEXT("%s|%s|%s|%d\n"), *Item->GetName(), *Item->GetClass()->GetPathName(),
			Owner ? *Owner->GetName() : TEXT("-"), Owner ? Owner->GetChildIndex(Item) : -1);
	});

	Plan.Add(FString::Printf(TEXT("asset: %s"), *Plan.Blueprint->GetPathName()));
	Plan.Add(FString::Printf(TEXT("widget: %s"), *Name.ToString()));
	Plan.Add(FString::Printf(TEXT("old class: %s"), *Plan.OldClass->GetPathName()));
	Plan.Add(FString::Printf(TEXT("new class: %s"), *Plan.NewClass->GetPathName()));
	Plan.Parent = Plan.Old->GetParent();
	if (Plan.Parent != nullptr)
	{
		Plan.Index = Plan.Parent->GetChildIndex(Plan.Old);
		Plan.Slot = Plan.Old->Slot;
		Plan.Add(FString::Printf(TEXT("parent: %s (%s), index %d of %d"), *Plan.Parent->GetName(), *Plan.Parent->GetClass()->GetName(), Plan.Index, Plan.Parent->GetChildrenCount()));
		if (Plan.Slot == nullptr || Plan.Index == INDEX_NONE)
			Plan.Block(UnsafeCode, TEXT("the widget has no slot in its parent"));
		else
		{
			Plan.Add(FString::Printf(TEXT("slot: %s, kept: the same slot object and its values stay"), *Plan.Slot->GetClass()->GetName()));
			Plan.State += SavedState(Plan.Slot) + TEXT("\n");
		}
	}
	else if (Tree->RootWidget == Plan.Old)
		Plan.Add(TEXT("parent: none, the widget is the root of the designer tree"));
	else
	{
		const UWidget* SlotHost = FWidgetBlueprintEditorUtils::FindNamedSlotHostWidgetForContent(Plan.Old, Tree);
		const FName SlotName = SlotHost ? CastChecked<INamedSlotInterface>(SlotHost)->FindSlotForContent(Plan.Old) : Tree->FindSlotForContent(Plan.Old);
		Plan.Block(UnsafeCode, FString::Printf(TEXT("the widget is the content of a named slot. This tool replaces a panel child or the root only. The slot is %s of %s."),
			*SlotName.ToString(), SlotHost ? *SlotHost->GetName() : TEXT("the parent class")));
	}

	const FGuid* Guid = Plan.Blueprint->WidgetVariableNameToGuidMap.Find(Name);
	Plan.Add(FString::Printf(TEXT("variable: %s, guid %s, kept by name"), Plan.Old->bIsVariable ? TEXT("yes") : TEXT("no"),
		Guid ? *Guid->ToString(EGuidFormats::Digits) : TEXT("none")));
	if (const UClass* ParentClass = Plan.Blueprint->ParentClass)
	{
		const FObjectPropertyBase* Bind = CastField<FObjectPropertyBase>(ParentClass->FindPropertyByName(Name));
		if (Bind != nullptr && FWidgetBlueprintEditorUtils::IsBindWidgetProperty(Bind) && Bind->PropertyClass != nullptr)
		{
			if (Plan.NewClass->IsChildOf(Bind->PropertyClass))
				Plan.Add(FString::Printf(TEXT("BindWidget property %s of %s needs %s: kept, the new class meets it"), *Bind->GetName(), *ParentClass->GetName(), *Bind->PropertyClass->GetName()));
			else
				Plan.Block(IncompatibleCode, FString::Printf(TEXT("BindWidget property %s of %s needs %s, and %s is not a child of it"),
					*Bind->GetName(), *ParentClass->GetName(), *Bind->PropertyClass->GetName(), *Plan.NewClass->GetName()));
		}
	}
	PlanDataView(Plan);
	PlanNamedSlots(Plan);
	PlanValues(Plan, TEXT("property"), Plan.Old, Plan.NewClass, /*bSlot=*/false, Plan.Copies);
	PlanChildren(Plan);
	PlanGraphs(Plan);
	PlanDesignerReferences(Plan);
	// Hash the UTF-8 bytes: an ANSI conversion would map two different non-ASCII values to one token.
	const FTCHARToUTF8 Utf8(*Plan.State);
	Plan.Token = FMD5::HashBytes(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
	Run.Result.bComplete = Plan.Omitted == 0;
	Run.Result.Omitted = Plan.Omitted;
	if (Plan.NewClass == Plan.OldClass)
	{
		Run.Result.Outcome = ETurboMCPResultOutcome::Unchanged;
		return Run.Respond(TEXT("unchanged: The widget already has this class.\n") + Body(Plan));
	}
	if (Plan.BlockCode != nullptr)
		return Run.Refuse(Plan.BlockCode, TEXT("The class replacement has items that this tool cannot keep. Each blocked line names the item and the reason.\n") + Body(Plan)
			+ (Plan.SafeSteps.IsEmpty() ? FString() : TEXT("\n") + Plan.SafeSteps));
	return FString();
}

const TCHAR* Limits = TEXT("Checks cover this Blueprint only. External assets, child Blueprints and string lookups are not checked. "
	"Values that equal the class default of the old class are not copied: the new widget keeps its own class defaults.");

FString Preview(const FString& Asset, const FString& Widget, const FString& NewClass)
{
	FRun Run;
	FPlan Plan;
	const FString Refusal = BuildPlan(Run, Asset, Widget, NewClass, /*bEdit=*/false, Plan);
	if (!Refusal.IsEmpty()) return Refusal;
	Run.Result.Outcome = ETurboMCPResultOutcome::Planned;
	return Run.Respond(TEXT("preview: Replace the class of one placed widget. Nothing changed.\n") + Body(Plan)
		+ TEXT("\nconfirm: ") + Plan.Token
		+ TEXT("\nThe edit needs this confirm token. A change to the tree, to a listed value or to a listed reference makes the token stale. ")
		+ Limits + TEXT(" The edit runs a structural refresh, not a full compile, and does not save."));
}

/** Detaches and discards a staged widget that never entered the tree. */
void Discard(UWidget* Staged)
{
	Staged->Rename(nullptr, GetTransientPackage(), REN_DontCreateRedirectors | REN_NonTransactional);
	Staged->MarkAsGarbage();
}

/** Everything that the edit must keep, read before the change. */
struct FSnapshot
{
	FName Name;
	TArray<FString> Links;
	FString SlotValues;
	FGuid Guid;
	int32 Bindings = 0;
	bool bDirty = false;

	explicit FSnapshot(const FPlan& Plan)
	{
		Name = Plan.Old->GetFName();
		Links.Reserve(Plan.Nodes.Num());
		for (const UEdGraphNode* Node : Plan.Nodes) Links.Add(LinkState(Node));
		SlotValues = SavedState(Plan.Slot);
		Guid = Plan.Blueprint->WidgetVariableNameToGuidMap.FindRef(Name);
		Bindings = CountBindings(Plan.Blueprint, Name);
		bDirty = Plan.Blueprint->GetOutermost()->IsDirty();
	}

	static int32 CountBindings(const UWidgetBlueprint* Blueprint, FName InName)
	{
		const FString Text = InName.ToString();
		int32 Count = 0;
		for (const FDelegateEditorBinding& Binding : Blueprint->Bindings) Count += Binding.ObjectName == Text ? 1 : 0;
		return Count;
	}
};

/** Checks the tree, the values and the references after the change. Returns one line per failed check. */
TArray<FString> VerifyReplaced(const FPlan& Plan, const FSnapshot& Before, const UWidget* New)
{
	TArray<FString> Failed;
	const UWidgetTree* Tree = Plan.Blueprint->WidgetTree;
	if (Tree->FindWidget(Before.Name) != New || New->GetClass() != Plan.NewClass) Failed.Add(TEXT("the tree does not find the new widget under the old name"));
	if (Tree->FindWidget(Plan.Old->GetFName()) == Plan.Old || Plan.Old->GetOuter() != GetTransientPackage()) Failed.Add(TEXT("the old widget is still in the tree"));
	if (Plan.Parent != nullptr)
	{
		if (Plan.Parent->GetChildAt(Plan.Index) != New || New->Slot != Plan.Slot || Plan.Slot->Content != New) Failed.Add(TEXT("the parent slot or the index changed"));
		else if (SavedState(Plan.Slot) != Before.SlotValues) Failed.Add(TEXT("a parent slot value changed"));
	}
	else if (Tree->RootWidget != New) Failed.Add(TEXT("the new widget is not the root"));
	if (New->bIsVariable != Plan.Old->bIsVariable) Failed.Add(TEXT("the variable flag changed"));
	if (Plan.Blueprint->WidgetVariableNameToGuidMap.FindRef(Before.Name) != Before.Guid) Failed.Add(TEXT("the variable guid changed"));
	for (const FCopy& Copy : Plan.Copies)
		if (!IsCopied(Copy, Plan.Old, New)) Failed.Add(FString::Printf(TEXT("property %s differs from the old value"), *Copy.To->GetName()));
	const UPanelWidget* NewPanel = Cast<UPanelWidget>(New);
	for (int32 Index = 0; Index < Plan.Children.Num(); ++Index)
	{
		const FChild& Child = Plan.Children[Index];
		const UPanelSlot* Slot = Child.Widget->Slot;
		if (NewPanel == nullptr || NewPanel->GetChildAt(Index) != Child.Widget || Slot == nullptr || Slot->Parent != NewPanel)
		{
			Failed.Add(FString::Printf(TEXT("child %s is not at index %d of the new panel"), *Child.Widget->GetName(), Index));
			continue;
		}
		if (Child.bSameSlotClass && SavedState(Slot) != SavedState(Child.OldSlot))
			Failed.Add(FString::Printf(TEXT("child %s slot values differ from the old slot"), *Child.Widget->GetName()));
		for (const FCopy& Copy : Child.SlotCopies)
			if (!IsCopied(Copy, Child.OldSlot, Slot)) Failed.Add(FString::Printf(TEXT("child %s slot value %s differs"), *Child.Widget->GetName(), *Copy.To->GetName()));
	}
	const INamedSlotInterface* NewHost = Cast<INamedSlotInterface>(New);
	for (const FSlotContent& Item : Plan.SlotContents)
		if (NewHost == nullptr || NewHost->GetContentForSlot(Item.SlotName) != Item.Content) Failed.Add(FString::Printf(TEXT("named slot %s does not hold %s"), *Item.SlotName.ToString(), *Item.Content->GetName()));
	for (const FAnimatedObject& Item : Plan.AnimatedObjects)
		if (RecordedClass(Item.MovieScene, Item.Binding) != Item.NewClass) Failed.Add(FString::Printf(TEXT("%s does not record the new class"), *Item.MovieScene->GetPathName()));
	for (int32 Index = 0; Index < Plan.Nodes.Num(); ++Index)
	{
		const UEdGraphNode* Node = Plan.Nodes[Index];
		const UEdGraph* Graph = Node->GetGraph();
		if (Graph == nullptr || !Graph->Nodes.Contains(Node)) Failed.Add(FString::Printf(TEXT("node %s left its graph"), *Node->NodeGuid.ToString()));
		else if (LinkState(Node) != Before.Links[Index]) Failed.Add(FString::Printf(TEXT("%s changed its pins or links"), *NodeLabel(Node)));
	}
	for (const FRetarget& Retarget : Plan.Retargets)
		if (ReferencedClass(Retarget) != Plan.NewClass) Failed.Add(FString::Printf(TEXT("%s does not name the new class"), *NodeLabel(Retarget.Node)));
	if (FSnapshot::CountBindings(Plan.Blueprint, Before.Name) != Before.Bindings) Failed.Add(TEXT("the designer bindings of the widget changed"));
	return Failed;
}

/** Checks that the undo put back the old widget, its place, its children, the graph links and the converted references. */
bool VerifyRestored(const FPlan& Plan, const FSnapshot& Before, const UWidget* New)
{
	const UWidgetTree* Tree = Plan.Blueprint->WidgetTree;
	if (Tree->FindWidget(Before.Name) != Plan.Old || Plan.Old->GetClass() != Plan.OldClass || Plan.Old->GetOuter() != Tree || New->GetParent() != nullptr) return false;
	if (Plan.Parent != nullptr ? (Plan.Parent->GetChildAt(Plan.Index) != Plan.Old || Plan.Old->Slot != Plan.Slot || SavedState(Plan.Slot) != Before.SlotValues)
		: Tree->RootWidget != Plan.Old) return false;
	const UPanelWidget* OldPanel = Cast<UPanelWidget>(Plan.Old);
	for (int32 Index = 0; Index < Plan.Children.Num(); ++Index)
	{
		const FChild& Child = Plan.Children[Index];
		if (OldPanel == nullptr || OldPanel->GetChildAt(Index) != Child.Widget || Child.Widget->Slot != Child.OldSlot || Child.OldSlot->Parent != OldPanel) return false;
	}
	const INamedSlotInterface* OldHost = Cast<INamedSlotInterface>(Plan.Old);
	for (const FSlotContent& Item : Plan.SlotContents)
		if (OldHost->GetContentForSlot(Item.SlotName) != Item.Content) return false;
	for (const FAnimatedObject& Item : Plan.AnimatedObjects)
		if (RecordedClass(Item.MovieScene, Item.Binding) != Item.OldRecord) return false;
	for (int32 Index = 0; Index < Plan.Nodes.Num(); ++Index)
		if (LinkState(Plan.Nodes[Index]) != Before.Links[Index]) return false;
	for (const FRetarget& Retarget : Plan.Retargets)
		if (ReferencedClass(Retarget) != Retarget.OldParent) return false;
	return Plan.Blueprint->WidgetVariableNameToGuidMap.FindRef(Before.Name) == Before.Guid;
}

/** Changes the tree and the references. Each step reports its own failure. The caller checks the full result. */
TArray<FString> ApplyCore(const FPlan& Plan, const FSnapshot& Before, UWidget* New)
{
	UWidgetTree* Tree = Plan.Blueprint->WidgetTree;
	// The old widget leaves the tree but stays alive, so that an undo can put it back.
	const FName Trash = MakeUniqueObjectName(GetTransientPackage(), Plan.OldClass, *(TEXT("TRASH_") + Before.Name.ToString()));
	if (!Plan.Old->Rename(*Trash.ToString(), GetTransientPackage(), REN_DontCreateRedirectors)) return {TEXT("the old widget could not leave the name")};
	if (!New->Rename(*Before.Name.ToString(), Tree, REN_DontCreateRedirectors) || New->GetFName() != Before.Name) return {TEXT("the new widget could not take the name")};
	if (Plan.Parent != nullptr)
	{
		// ReplaceChildAt keeps the slot object, so the slot values and the index stay as they are.
		if (!Plan.Parent->ReplaceChildAt(Plan.Index, New)) return {TEXT("the parent refused the new widget")};
		Plan.Old->Slot = nullptr;
	}
	else
		Tree->RootWidget = New;
#if WITH_DEV_AUTOMATION_TESTS
	if (TurboMCPWidgetClassReplace::bFailNextEditMidwayForTest)
	{
		TurboMCPWidgetClassReplace::bFailNextEditMidwayForTest = false;
		return {TEXT("test failpoint in the middle of the edit")};
	}
#endif

	UPanelWidget* OldPanel = Cast<UPanelWidget>(Plan.Old);
	UPanelWidget* NewPanel = Cast<UPanelWidget>(New);
	for (const FChild& Child : Plan.Children)
	{
		if (OldPanel == nullptr || NewPanel == nullptr || !OldPanel->RemoveChildAt(OldPanel->GetChildIndex(Child.Widget)))
			return {FString::Printf(TEXT("child %s could not leave the old panel"), *Child.Widget->GetName())};
		UPanelSlot* NewSlot = NewPanel->AddChild(Child.Widget, Child.bSameSlotClass ? Child.OldSlot : nullptr);
		if (NewSlot == nullptr) return {FString::Printf(TEXT("the new panel refused child %s"), *Child.Widget->GetName())};
		for (const FCopy& Copy : Child.SlotCopies) CopyValue(Copy, Child.OldSlot, NewSlot);
	}
	if (INamedSlotInterface* NewHost = Cast<INamedSlotInterface>(New))
	{
		// The old host keeps its references. It is out of the tree, and an undo needs them.
		for (const FSlotContent& Item : Plan.SlotContents) NewHost->SetContentForSlot(Item.SlotName, Item.Content);
		// The slot guid lets the engine follow a later rename of the slot.
		if (UUserWidget* NewUserWidget = Cast<UUserWidget>(New)) NewUserWidget->AssignGUIDToBindings();
	}
	for (const FAnimatedObject& Item : Plan.AnimatedObjects)
		Item.MovieScene->FindPossessable(Item.Binding)->SetPossessedObjectClass(Item.NewClass);

	for (const FRetarget& Retarget : Plan.Retargets)
	{
		switch (Retarget.Field)
		{
		case ERetargetField::Function:
			CastChecked<UK2Node_CallFunction>(Retarget.Node)->FunctionReference.SetExternalMember(Retarget.Member, Plan.NewClass);
			break;
		case ERetargetField::Variable:
			CastChecked<UK2Node_Variable>(Retarget.Node)->VariableReference.SetExternalMember(Retarget.Member, Plan.NewClass);
			break;
		case ERetargetField::Delegate:
			CastChecked<UK2Node_BaseMCDelegate>(Retarget.Node)->DelegateReference.SetExternalMember(Retarget.Member, Plan.NewClass);
			break;
		case ERetargetField::BoundEvent:
			CastChecked<UK2Node_ComponentBoundEvent>(Retarget.Node)->DelegateOwnerClass = Plan.NewClass;
			break;
		}
	}
	// The refresh regenerates the skeleton class, so the widget variable takes the new class. The next compile reconstructs the nodes.
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Plan.Blueprint);
	return {};
}

FString Edit(const FString& Asset, const FString& Widget, const FString& NewClass, const FString& Confirm)
{
	FRun Run;
	FPlan Plan;
	const FString Refusal = BuildPlan(Run, Asset, Widget, NewClass, /*bEdit=*/true, Plan);
	if (!Refusal.IsEmpty()) return Refusal;
	const FString Token = Confirm.TrimStartAndEnd();
	if (Token.IsEmpty())
		return Run.Refuse(TEXT("invalid_request"), TEXT("Confirm is required. Copy the confirm token from PreviewTurboMCPWidgetClassReplace with the same arguments."));
	if (Token != Plan.Token)
		return Run.Refuse(TEXT("stale_preview"), TEXT("The confirm token is stale: the tree, a listed value or a listed reference changed since the preview, or the arguments differ. Preview again."));
	UTransBuffer* Buffer = Cast<UTransBuffer>(GEditor->Trans);
	if (Buffer == nullptr)
		return Run.Refuse(TEXT("undo_unavailable"), TEXT("The editor has no undo buffer, so the edit cannot own a transaction."));

	const FSnapshot Before(Plan);
	UWidgetTree* Tree = Plan.Blueprint->WidgetTree;
	// Stage the replacement off the tree and check every copied value before the tree changes.
	const FName StageName = MakeUniqueObjectName(Tree, Plan.NewClass, *(TEXT("TurboMCPReplace_") + Before.Name.ToString()));
	UWidget* New = Tree->ConstructWidget<UWidget>(Plan.NewClass, StageName);
	if (New == nullptr || New->GetClass() != Plan.NewClass)
	{
		Run.Result.Outcome = ETurboMCPResultOutcome::Failed;
		Run.Result.Code = TEXT("target_not_created");
		return Run.Respond(TEXT("failed: Unreal did not construct the replacement widget. Nothing changed."));
	}
	New->SetFlags(RF_Transactional);
	Run.Result.Effects.Add(TEXT("widget_constructor_executed"));
	for (const FCopy& Copy : Plan.Copies) CopyValue(Copy, Plan.Old, New);
	// The flag is an authored choice even when it equals the default of the old class, and the two defaults can differ.
	New->bIsVariable = Plan.Old->bIsVariable;
	TArray<FString> Staged;
	for (const FCopy& Copy : Plan.Copies)
		if (!IsCopied(Copy, Plan.Old, New)) Staged.Add(Copy.To->GetName());
	if (!Staged.IsEmpty())
	{
		Discard(New);
		Run.Result.Outcome = ETurboMCPResultOutcome::Failed;
		Run.Result.Code = TEXT("readback_mismatch");
		return Run.Respond(TEXT("failed: The staged replacement failed verification for these values: ") + FString::Join(Staged, TEXT(", "))
			+ TEXT(". The staged widget was discarded before the tree changed. Nothing changed."));
	}

	TUniquePtr<FScopedTransaction> Transaction = MakeUnique<FScopedTransaction>(TurboMCPTransactionGuard::TransactionContext,
		NSLOCTEXT("TurboMCP", "WidgetClassReplace", "Replace widget class"), nullptr);
	// Inside a host undo capture the capture transaction is the outer one, so this one is a level deeper.
	if (!Transaction->IsOutstanding() || Buffer->ActiveCount != TurboMCPTransactionGuard::OwnedTransactionDepth() || Buffer->UndoBuffer.IsEmpty())
	{
		Transaction.Reset();
		Discard(New);
		return Run.Refuse(TEXT("undo_unavailable"), TEXT("The edit could not open an owned undo transaction."));
	}
	Plan.Blueprint->Modify();
	Tree->SetFlags(RF_Transactional);
	Tree->Modify();
	for (UObject* Object : TArray<UObject*>{Plan.Parent, Plan.Slot, Plan.Old, New})
	{
		if (Object == nullptr) continue;
		Object->SetFlags(RF_Transactional);
		Object->Modify();
	}
	for (const FChild& Child : Plan.Children)
	{
		Child.Widget->SetFlags(RF_Transactional);
		Child.Widget->Modify();
		Child.OldSlot->SetFlags(RF_Transactional);
		Child.OldSlot->Modify();
	}
	for (const FAnimatedObject& Item : Plan.AnimatedObjects)
	{
		Item.MovieScene->SetFlags(RF_Transactional);
		Item.MovieScene->Modify();
	}
	for (const FRetarget& Retarget : Plan.Retargets)
	{
		// A node that a script created can lack the flag, and then Modify records nothing for the undo.
		Retarget.Node->SetFlags(RF_Transactional);
		Retarget.Node->Modify();
	}

	TArray<FString> Failed = ApplyCore(Plan, Before, New);
	if (Failed.IsEmpty()) Failed = VerifyReplaced(Plan, Before, New);
#if WITH_DEV_AUTOMATION_TESTS
	if (TurboMCPWidgetClassReplace::bFailNextEditForTest)
	{
		TurboMCPWidgetClassReplace::bFailNextEditForTest = false;
		Failed.Add(TEXT("test failpoint"));
	}
#endif
	const FString Report = Body(Plan);
	UPackage* Package = Plan.Blueprint->GetOutermost();
	if (!Failed.IsEmpty())
	{
		const bool bUndone = FTurboMCPRollback::EndAndUndoActiveTransaction();
		Transaction.Reset();
		bool bRestored = false;
		if (bUndone)
		{
			// The undo restores the objects, not the skeleton class. A second refresh brings the skeleton back to the old class.
			FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Plan.Blueprint);
			bRestored = VerifyRestored(Plan, Before, New);
		}
		Run.Result.Outcome = ETurboMCPResultOutcome::Failed;
		Run.Result.Code = TEXT("postcondition_mismatch");
		Run.Result.bComplete = false;
		if (bRestored)
		{
			Discard(New);
			Package->SetDirtyFlag(Before.bDirty);
			Run.Result.Rollback = ETurboMCPResultRollback::Complete;
			Run.Result.SetChanged(false);
		}
		else
		{
			Run.Result.Rollback = bUndone ? ETurboMCPResultRollback::Failed : ETurboMCPResultRollback::NotSupported;
			Run.Result.SetChangedUnknown();
		}
		return Run.Respond(TEXT("failed: The replacement failed verification: ") + FString::Join(Failed, TEXT("; ")) + TEXT(".\n")
			+ (bRestored ? FString(TEXT("The owned undo restored the old widget, its place, its children and the graph links, and these were checked. The dirty flag of the package is restored."))
				: bUndone ? FString(TEXT("The owned undo ran, but the restore could not be verified. Inspect the asset with ReadTurboMCPWidgetTree before a save or another edit."))
				: FString(TEXT("The owned undo could not run. Inspect the asset before a save or another edit.")))
			+ TEXT("\n") + Report);
	}
	Transaction.Reset();
	Run.Result.Outcome = ETurboMCPResultOutcome::Changed;
	Run.Result.SetChanged(true);
	Run.Result.Effects.Add(TEXT("structural_refresh"));
	return Run.Respond(TEXT("edited: Replaced the class of one placed widget in memory and checked the result.\n") + Report
		+ FString::Printf(TEXT("\nchecked: the name, the parent slot object, the index, the variable flag and guid, %d copied values, %d moved children, %d named slot contents, %d graph nodes with their pins and links, %d converted references."),
			Plan.Copies.Num(), Plan.Children.Num(), Plan.SlotContents.Num(), Plan.Nodes.Num(), Plan.Retargets.Num())
		+ FString::Printf(TEXT("\npackage: %s is dirty%s."), *Package->GetName(), Before.bDirty ? TEXT(", as before") : TEXT(" now, it was clean before"))
		+ TEXT("\nOne undo restores the old widget. The structural refresh is not a full compile. Compile with EditTurboMCPCompile, read the tree, then save with EditTurboMCPSave. ")
		+ Limits);
}
}

FString UTurboMCPPreviewToolset::PreviewTurboMCPWidgetClassReplace(const FString& Asset, const FString& Widget, const FString& NewClass)
{
	return Preview(Asset, Widget, NewClass);
}

FString UTurboMCPEditToolset::EditTurboMCPWidgetClassReplace(const FString& Asset, const FString& Widget, const FString& NewClass, const FString& Confirm)
{
	return Edit(Asset, Widget, NewClass, Confirm);
}
