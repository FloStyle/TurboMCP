// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPTransactionGuard.h"
#include "TurboMCPResult.h"

#include "Containers/UnrealString.h"

#include "TurboMCPWidgetTreeSync.h"

#include "TurboMCPAssetResolver.h"
#include "TurboMCPChildNames.h"
#include "TurboMCPDataAssetValues.h"
#include "TurboMCPNameLength.h"
#include "TurboMCPRollback.h"
#include "Editor.h"
#include "WidgetBlueprint.h"
#include "TurboMCPWidgetOps.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Widget.h"
#include "Components/PanelWidget.h"
#include "Components/PanelSlot.h"
#include "UObject/UnrealType.h"
#include "Misc/OutputDevice.h"
#include "ScopedTransaction.h"
#include "Misc/ScopeExit.h"
#include "Kismet2/Kismet2NameValidators.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Animation/WidgetAnimation.h"
#include "Animation/WidgetAnimationBinding.h"
#include "MovieScene.h"
#include "MovieScenePossessable.h"
#include "EdGraph/EdGraph.h"
#include "K2Node_Variable.h"
#include "K2Node_ComponentBoundEvent.h"
#include "K2Node_CallFunctionOnMember.h"
#include "Blueprint/UserWidget.h"
#include "TurboMCPNodeId.h"
#include "Blueprint/WidgetNavigation.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "AssetRegistry/AssetData.h"
#include "Misc/PackageName.h"
#include "Modules/ModuleManager.h"
#include "WidgetBlueprintEditorUtils.h"
#include "UObject/ObjectRedirector.h"
#include "Engine/World.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

// Read selected widget-tree data through the shared inspector; no writer is invoked here.
FString UTurboMCPReadToolset::ReadTurboMCPWidgetTree(const FString& Asset)
{
	const FString Text = FTurboMCPWidgetTreeSync::Read(Asset);

	// `Read` already prefixes its own refusals, so this only ensures exactly one prefix survives. The guard
	// is on the RESULT rather than on a flag, because a flag can disagree with the string it describes.
	return Text.StartsWith(TEXT("error:")) || Text.StartsWith(TEXT("read:"))
		? Text
		: FString::Printf(TEXT("read: %s"), *Text);
}


namespace
{
/** The BindWidget property of the parent class with this name, or null. The widget compiler looks for a widget with this name. */
const FObjectPropertyBase* FindBindWidgetProperty(const UWidgetBlueprint* Blueprint, FName Name, bool& bOutOptional)
{
    bOutOptional = false;
    const FObjectPropertyBase* Property = Blueprint->ParentClass ? CastField<FObjectPropertyBase>(Blueprint->ParentClass->FindPropertyByName(Name)) : nullptr;
    return Property && Property->PropertyClass && FWidgetBlueprintEditorUtils::IsBindWidgetProperty(Property, bOutOptional) ? Property : nullptr;
}

/**
 * An undo and a rollback of an add leave the widget object in the tree object, outside the designer tree.
 * That object keeps the name, so a new object with this name is not possible until this function moves it.
 */
UWidget* FindDetachedWidget(UWidgetTree* Tree, FName Name)
{
    UWidget* Widget = FindObjectFast<UWidget>(Tree, Name);
    return Widget && Tree->FindWidget(Name) != Widget ? Widget : nullptr;
}

void ReleaseWidgetName(UWidgetTree* Tree, FName Name)
{
    if (UWidget* Detached = FindDetachedWidget(Tree, Name))
        Detached->Rename(nullptr, GetTransientPackage(), REN_DontCreateRedirectors | REN_NonTransactional);
}

/** True when an object other than a detached widget has this name in the tree object. */
bool IsTreeNameUsed(UWidgetTree* Tree, FName Name)
{
    return StaticFindObjectFast(UObject::StaticClass(), Tree, Name) && !FindDetachedWidget(Tree, Name);
}

/** Refuses a widget class that the BindWidget property cannot hold. */
FString RefuseBindWidgetClass(const FObjectPropertyBase* Property, const UClass* WidgetClass)
{
    return TurboMCPRefuse(ETurboMCPRefusal::InvalidArgument, FString::Printf(TEXT("unchanged: %s is a BindWidget property of %s and needs the class %s. The widget has the class %s. Use a widget of the needed class, or choose another name. Nothing changed."),
        *Property->GetName(), *Property->GetOwnerClass()->GetPathName(), *Property->PropertyClass->GetPathName(), *WidgetClass->GetPathName()));
}

/** Renames the widget in every animation binding, for the widget itself and for its slot. Needs an open transaction. */
void RenameAnimationBindings(UWidgetBlueprint* Blueprint, FName From, FName To)
{
    for (UWidgetAnimation* Animation : Blueprint->Animations)
    {
        if (!Animation || !Animation->AnimationBindings.ContainsByPredicate([From](const FWidgetAnimationBinding& Binding) { return Binding.WidgetName == From; }))
            continue;
        UMovieScene* MovieScene = Animation->MovieScene;
        Animation->SetFlags(RF_Transactional);
        Animation->Modify();
        if (MovieScene)
        {
            MovieScene->SetFlags(RF_Transactional);
            MovieScene->Modify();
        }
        for (FWidgetAnimationBinding& Binding : Animation->AnimationBindings)
        {
            if (Binding.WidgetName != From) continue;
            Binding.WidgetName = To;
            // The possessable of a slot binding does not have the name of the widget.
            FMovieScenePossessable* Possessable = MovieScene && Binding.SlotWidgetName.IsNone() ? MovieScene->FindPossessable(Binding.AnimationGuid) : nullptr;
            if (Possessable) Possessable->SetName(To.ToString());
        }
    }
}
}

// Use the editor's rename operation so graph and designer references follow the name.
// This does not rewrite arbitrary strings or promise a project-wide reference migration.

FString UTurboMCPEditToolset::EditTurboMCPWidgetRename(
    const FString& Asset, const FString& Widget, const FString& NewName)
{
    if (!IsInGameThread() || !GEditor || !GEditor->CanTransact() ||
        GEditor->IsPlaySessionInProgress() || TurboMCPTransactionGuard::IsForeignTransactionActive())
        return TEXT("error: Widget rename requires an idle editor outside PIE and transactions. Nothing changed.");
    // Reject rather than silently sanitize a requested identifier.
    const FString Name = NewName.TrimStartAndEnd();
    if (Name.IsEmpty() || Name.Len() > 100 ||
        !(FChar::IsAlpha(Name[0]) || Name[0] == TCHAR('_')))
        return TEXT("error: NewName must be an identifier of 1 to 100 letters, digits or underscores, starting with a letter or underscore. Nothing changed.");
    for (TCHAR Character : Name)
        if (!(FChar::IsAlnum(Character) || Character == TCHAR('_')))
            return TEXT("error: NewName must contain only letters, digits or underscores. Display labels with spaces are not supported. Nothing changed.");
    FTurboMCPAssetResolver::FResolved Resolved;
    const FString Error = FTurboMCPAssetResolver::Resolve(Asset, Resolved);
    if (!Error.IsEmpty()) return Error;
    UWidgetBlueprint* Blueprint = LoadObject<UWidgetBlueprint>(nullptr, *Resolved.ObjectPath);
    if (!Blueprint || !Blueprint->WidgetTree)
        return TEXT("error: Asset must be a Widget Blueprint with a widget tree. Nothing changed.");
    UWidget* Target = Blueprint->WidgetTree->FindWidget(FName(*Widget.TrimStartAndEnd()));
    if (!Target)
        return TEXT("error: Widget was not found in the named asset. Use ReadTurboMCPWidgetTree for its exact designer object name. Nothing changed.");
    const FString OldName = Target->GetName();
    if (Target->GetFName() == FName(*Name))
        return FString::Printf(TEXT("unchanged: Widget is already named %s (names are case-insensitive)."), *OldName);
    FKismetNameValidator Validator(Blueprint, Target->GetFName());
    bool bOptional = false;
    const FObjectPropertyBase* BindWidget = FindBindWidgetProperty(Blueprint, FName(*Name), bOptional);
    // The validator reports an inherited BindWidget property as a used name, but the widget must have this name.
    if (IsTreeNameUsed(Blueprint->WidgetTree, FName(*Name)) || (!BindWidget && Validator.IsValid(Name) != EValidatorResult::Ok))
        return TEXT("error: NewName conflicts with an existing widget, Blueprint member or reserved name. Choose an unused identifier. Nothing changed.");
    if (BindWidget && !Target->IsA(BindWidget->PropertyClass)) return RefuseBindWidgetClass(BindWidget, Target->GetClass());
    // The engine renames the members of a child here also when the widget is not a variable. A child inherits a BindWidget name.
    if (!BindWidget)
        if (const FString Refusal = FTurboMCPChildNames::Refusal(*Blueprint, {FName(*Name)}); !Refusal.IsEmpty()) return Refusal;
    // The stock operation updates designer bindings, navigation, desired focus and graph references, and
    // requests the structural refresh. Its transaction nests in this one, so one undo reverts everything.
    FScopedTransaction Transaction(TurboMCPTransactionGuard::TransactionContext, NSLOCTEXT("TurboMCP", "WidgetRename", "Rename designer widget"), nullptr);
    const FName OldFName = Target->GetFName();
    const bool bWasDirty = Blueprint->GetPackage()->IsDirty();
    ReleaseWidgetName(Blueprint->WidgetTree, FName(*Name));
    // The stock operation stops at the first slot binding of an animation and never records the animation.
    // Rename every animation binding first, so that the structural refresh sees the final names.
    RenameAnimationBindings(Blueprint, OldFName, FName(*Name));
    const bool bRenamed = TurboMCPWidgetOps::RenameWidget(Blueprint, Target, Name);
    if (Target->GetFName() == OldFName)
    {
        RenameAnimationBindings(Blueprint, FName(*Name), OldFName);
        TurboMCPTransactionGuard::CancelAfterRestore(Transaction);
        Blueprint->GetPackage()->SetDirtyFlag(bWasDirty);
    }
    if (!bRenamed || Target->GetFName() != FName(*Name))
        return FString::Printf(TEXT("error: Unreal did not confirm the requested rename from %s to %s. Current widget name: %s. Inspect the tree before retrying; no save was requested."), *OldName, *Name, *Target->GetName());
    return FString::Printf(TEXT("edited: Renamed widget %s to %s in %s using Unreal's editor rename operation. Graph and designer references handled by Unreal were refreshed. Dynamic string lookups and external assets are not verified. Structural refresh may affect loaded dependent Blueprints. Compile and inspect references before saving; no full compile or save was requested."), *OldName, *Target->GetName(), *Resolved.ObjectPath) + (BindWidget ? TEXT("") : FTurboMCPChildNames::Limit());
}

namespace
{
FString RemoveDesignerWidget(const FString& Asset, const FString& Widget, bool bApply)
{
    if (!IsInGameThread() || !GEditor || !GEditor->CanTransact() ||
        GEditor->IsPlaySessionInProgress() || TurboMCPTransactionGuard::IsForeignTransactionActive())
        return TEXT("error: Widget removal requires an idle editor outside PIE and transactions. Nothing changed.");
    FTurboMCPAssetResolver::FResolved Resolved;
    const FString Error = FTurboMCPAssetResolver::Resolve(Asset, Resolved);
    if (!Error.IsEmpty()) return Error;
    UWidgetBlueprint* Blueprint = LoadObject<UWidgetBlueprint>(nullptr, *Resolved.ObjectPath);
    if (!Blueprint || !Blueprint->WidgetTree)
        return TEXT("error: Asset must be a Widget Blueprint with a widget tree. Nothing changed.");
    UWidget* Target = Blueprint->WidgetTree->FindWidget(FName(*Widget.TrimStartAndEnd()));
    if (!Target)
        return TEXT("error: Widget was not found. Use ReadTurboMCPWidgetTree for its exact designer object name. Nothing changed.");
    TSet<FName> Names;
    TArray<FString> RemovedNames;
    // The engine visitor enumerates descendants only; include the selected root.
    Names.Add(Target->GetFName());
    RemovedNames.Add(Target->GetName());
    UWidgetTree::ForWidgetAndChildren(Target, [&](UWidget* Item)
    {
        Names.Add(Item->GetFName());
        RemovedNames.Add(Item->GetName());
    });
    RemovedNames.Sort();
    TArray<FString> Blockers;
    for (const FName Name : Names)
        if (FBlueprintEditorUtils::IsVariableUsed(Blueprint, Name))
            Blockers.Add(FString::Printf(TEXT("graph reference to %s"), *Name.ToString()));
    // GUID-based engine lookup can miss stale/uncompiled widget variables. Scan
    // explicit local references by name as well, including bound widget events.
    TArray<UEdGraph*> Graphs;
    Blueprint->GetAllGraphs(Graphs);
    for (UEdGraph* Graph : Graphs)
        if (Graph)
            for (UEdGraphNode* Node : Graph->Nodes)
            {
                const UK2Node_Variable* Variable = Cast<UK2Node_Variable>(Node);
                const UK2Node_ComponentBoundEvent* Event = Cast<UK2Node_ComponentBoundEvent>(Node);
                const UK2Node_CallFunctionOnMember* MemberCall = Cast<UK2Node_CallFunctionOnMember>(Node);
                if ((MemberCall && MemberCall->MemberVariableToCallOn.IsSelfContext() && Names.Contains(MemberCall->MemberVariableToCallOn.GetMemberName())) ||
                    (Variable && Variable->VariableReference.IsSelfContext() && Names.Contains(Variable->VariableReference.GetMemberName())) ||
                    (Event && Names.Contains(Event->GetComponentPropertyName())))
                    Blockers.Add(FString::Printf(TEXT("graph node %s references this subtree"), *TurboMCPNodeId::MakeForNode(Node, true)));
            }
    // Refuse designer references as well: the stock delete operation can remove
    // some bindings silently, which is inappropriate for a reference-checked tool.
    for (const FDelegateEditorBinding& Binding : Blueprint->Bindings)
    {
        // The first segment of a source path is a member of the user widget itself, for example Title in Title.Text.
        const TArray<FEditorPropertyPathSegment>& Source = Binding.SourcePath.Segments;
        if (Names.Contains(FName(*Binding.ObjectName)))
            Blockers.Add(FString::Printf(TEXT("designer binding on %s"), *Binding.ObjectName));
        else if (!Source.IsEmpty() && Names.Contains(Source[0].GetMemberName()))
            Blockers.Add(FString::Printf(TEXT("designer binding of %s.%s reads %s"), *Binding.ObjectName, *Binding.PropertyName.ToString(), *Source[0].GetMemberName().ToString()));
    }
    for (const UWidgetAnimation* Animation : Blueprint->Animations)
        if (Animation)
            for (const FWidgetAnimationBinding& Binding : Animation->AnimationBindings)
                if (Names.Contains(Binding.WidgetName))
                    Blockers.Add(FString::Printf(TEXT("animation %s uses %s"), *Animation->GetName(), *Binding.WidgetName.ToString()));
    Blueprint->WidgetTree->ForEachWidget([&](UWidget* Item)
    {
        if (Names.Contains(Item->GetFName()) || !Item->Navigation) return;
        for (const FWidgetNavigationData* Rule : { &Item->Navigation->Up, &Item->Navigation->Down,
            &Item->Navigation->Left, &Item->Navigation->Right, &Item->Navigation->Next, &Item->Navigation->Previous })
            if (Rule->Rule == EUINavigationRule::Explicit && Names.Contains(Rule->WidgetToFocus))
                Blockers.Add(FString::Printf(TEXT("explicit navigation from %s to %s"), *Item->GetName(), *Rule->WidgetToFocus.ToString()));
    });
    for (const FName Name : Names)
    {
        bool bOptional = false;
        const FObjectPropertyBase* BindWidget = FindBindWidgetProperty(Blueprint, Name, bOptional);
        // A widget with a wrong class already fails the compile, so the caller can remove it.
        const UWidget* Item = BindWidget && !bOptional ? Blueprint->WidgetTree->FindWidget(Name) : nullptr;
        if (Item && Item->IsA(BindWidget->PropertyClass))
            Blockers.Add(FString::Printf(TEXT("%s has a required BindWidget property %s. To change its class, use EditTurboMCPWidgetClassReplace. To use another widget, rename this widget first"),
                *BindWidget->GetOwnerClass()->GetName(), *Name.ToString()));
    }
    if (!Blockers.IsEmpty())
    {
        Blockers.Sort();
        return TurboMCPRefuse(ETurboMCPRefusal::UnsafeScope, FString::Printf(TEXT("unchanged: Widget removal refused. Resolve these references before retrying:\n%s\nNothing was removed. Checks cover this Blueprint, not external assets or dynamic string lookups."), *FString::Join(Blockers, TEXT("\n"))));
    }
    const UUserWidget* Defaults = Blueprint->GeneratedClass ? Cast<UUserWidget>(Blueprint->GeneratedClass->GetDefaultObject(false)) : nullptr;
    const FName DesiredFocus = Defaults ? Defaults->GetDesiredFocusWidgetName() : NAME_None;
    const FString Focus = !DesiredFocus.IsNone() && Names.Contains(DesiredFocus)
        ? FString::Printf(TEXT("\ndesired focus: %s is the desired focus widget. The removal clears this class default, and one undo restores it."), *DesiredFocus.ToString()) : FString();
    const FString Scope = FString::Printf(TEXT("asset: %s\nwidgets (%d): %s"), *Resolved.ObjectPath, RemovedNames.Num(), *FString::Join(RemovedNames, TEXT(", "))) + Focus + TEXT("\nChecks cover graph references, designer bindings, animation bindings and explicit widget navigation in this Blueprint. External assets, dynamic string lookups and custom reference systems are not verified.");
    if (!bApply)
        return TEXT("preview: Remove the named widget and its descendants. No changes made.\n") + Scope + TEXT("\nEdit replans from current state. Removing the root leaves an empty designer tree. Compile and inspect the result before saving.");
    // The engine owns the tree detachment and the structural refresh. Its transaction nests in this one, so
    // EditTurboMCPAssetUndo accepts the step. All reference checks above run before that destructive operation.
    const FScopedTransaction Transaction(TurboMCPTransactionGuard::TransactionContext, NSLOCTEXT("TurboMCP", "WidgetRemove", "Remove designer widget"), nullptr);
    FText Failure;
    if (!UWidgetBlueprintEditorSubsystem::RemoveWidget(Blueprint, Target, Failure))
        return TEXT("error: Unreal did not confirm widget removal: ") + Failure.ToString() + TEXT(". Inspect the tree before retrying; no save was requested.");
    for (const FName Name : Names)
        if (Blueprint->WidgetTree->FindWidget(Name))
            return TurboMCPFail(ETurboMCPRefusal::VerifyFailed, TEXT("partial: A requested widget remains after removal. Inspect ReadTurboMCPWidgetTree before retrying. No save was requested."), ETurboMCPResultRollback::NotSupported);
    return TEXT("edited: Removed the widget subtree.\n") + Scope + TEXT("\nStructural refresh requested; loaded dependent Blueprints may be affected. No full compile or save was requested. Compile and inspect the result before saving.");
}
}

FString UTurboMCPPreviewToolset::PreviewTurboMCPWidgetRemove(const FString& Asset, const FString& Widget)
{
    return RemoveDesignerWidget(Asset, Widget, false);
}

FString UTurboMCPEditToolset::EditTurboMCPWidgetRemove(const FString& Asset, const FString& Widget)
{
    return RemoveDesignerWidget(Asset, Widget, true);
}

namespace
{
/** One requested slot field: a reflected path and its Unreal property text. */
struct FSlotFieldRequest
{
    FString Path;
    FString Value;
};

// Defined after the widget property helpers further down in this file.
FString ParseSlotFields(const FString& Json, TArray<FSlotFieldRequest>& OutRequests);
FString CheckSlotFields(UObject* Slot, const TArray<FSlotFieldRequest>& Requests, TArray<FString>& OutLines);
FString ApplySlotFields(UObject* Slot, const TArray<FSlotFieldRequest>& Requests, TArray<FString>& OutLines);
FString DescribeSlotFields(UObject* Slot);

FString AddDesignerWidget(const FString& Asset, const FString& Parent, const FString& WidgetClass,
    const FString& Name, const FString& SlotFieldsJSON, bool bApply)
{
    if (!IsInGameThread() || !GEditor || !GEditor->CanTransact() || GEditor->IsPlaySessionInProgress() || TurboMCPTransactionGuard::IsForeignTransactionActive())
        return TEXT("error: Widget add requires an idle editor outside PIE and transactions. Nothing changed.");
    const FString NewName = Name.TrimStartAndEnd();
    if (NewName.IsEmpty() || NewName.Len() > 100 || !(FChar::IsAlpha(NewName[0]) || NewName[0] == TCHAR('_')))
        return TEXT("error: Name must be an identifier of 1 to 100 letters, digits or underscores, starting with a letter or underscore. Nothing changed.");
    for (TCHAR Character : NewName)
        if (!(FChar::IsAlnum(Character) || Character == TCHAR('_')))
            return TEXT("error: Name must contain only letters, digits or underscores. Nothing changed.");
    FTurboMCPAssetResolver::FResolved Resolved;
    FString Error = FTurboMCPAssetResolver::Resolve(Asset, Resolved);
    if (!Error.IsEmpty()) return Error;
    UWidgetBlueprint* Blueprint = LoadObject<UWidgetBlueprint>(nullptr, *Resolved.ObjectPath);
    if (!Blueprint || !Blueprint->WidgetTree)
        return TEXT("error: Asset must be a Widget Blueprint with a widget tree. Nothing changed.");
    UWidget* ParentWidget = Blueprint->WidgetTree->FindWidget(FName(*Parent.TrimStartAndEnd()));
    if (!ParentWidget)
        return TEXT("error: Parent must name an existing designer panel. Use ReadTurboMCPWidgetTree. Empty does not select the root. Nothing changed.");
    FText Failure;
    if (!UWidgetBlueprintEditorSubsystem::CanAddToParent(Blueprint, ParentWidget, Failure))
        return TEXT("error: Parent cannot accept a child: ") + Failure.ToString() + TEXT(" Nothing changed.");
    FKismetNameValidator Validator(Blueprint);
    bool bOptional = false;
    const FObjectPropertyBase* BindWidget = FindBindWidgetProperty(Blueprint, FName(*NewName), bOptional);
    // The validator reports an inherited BindWidget property as a used name, but the widget must have this name.
    if ((!BindWidget && Validator.IsValid(NewName) != EValidatorResult::Ok) ||
        IsTreeNameUsed(Blueprint->WidgetTree, FName(*NewName)))
        return TEXT("error: Name conflicts with a widget, Blueprint member, reserved name or tree object. Choose an unused identifier. Nothing changed.");
    UClass* Class = nullptr;
    const FString ClassInput = WidgetClass.TrimStartAndEnd();
    if (ClassInput.StartsWith(TEXT("/Script/")))
        Class = LoadObject<UClass>(nullptr, *ClassInput);
    else
    {
        FTurboMCPAssetResolver::FResolved ClassAsset;
        Error = FTurboMCPAssetResolver::Resolve(ClassInput, ClassAsset);
        if (!Error.IsEmpty()) return Error;
        UWidgetBlueprint* Source = LoadObject<UWidgetBlueprint>(nullptr, *ClassAsset.ObjectPath);
        if (!Source || !Source->GeneratedClass || (Source->Status != BS_UpToDate && Source->Status != BS_UpToDateWithWarnings))
            return TEXT("error: WidgetClass must be a compiled Widget Blueprint or a native /Script/Module.Class widget class. Compile the source widget first. Nothing changed.");
        Class = Source->GeneratedClass;
    }
    if (!Class || !Class->IsChildOf(UWidget::StaticClass()) || Class->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists))
        return TEXT("error: WidgetClass must be a concrete, current widget class. Nothing changed.");
    if (BindWidget && !Class->IsChildOf(BindWidget->PropertyClass)) return RefuseBindWidgetClass(BindWidget, Class);
    const bool bNewVariable = !BindWidget && Class->GetDefaultObject<UWidget>()->bIsVariable;
    if (bNewVariable)
        if (const FString Refusal = FTurboMCPChildNames::ChangeRefusal(*Blueprint, {FName(*NewName)}, FTurboMCPChildNames::ECause::Widget); !Refusal.IsEmpty()) return Refusal;
    // Traverse class ancestry and designer dependencies before constructing anything.
    // This also catches an indirect dependency back to the destination Blueprint.
    TArray<UClass*> Pending { Class };
    TSet<UClass*> Visited;
    while (!Pending.IsEmpty())
    {
        UClass* Current = Pending.Pop();
        if (!Current || Visited.Contains(Current)) continue;
        Visited.Add(Current);
        if (Current->ClassGeneratedBy == Blueprint)
            return TEXT("error: Adding this class would create a circular widget dependency. Nothing changed.");
        Pending.Add(Current->GetSuperClass());
        if (UWidgetBlueprint* Dependency = Cast<UWidgetBlueprint>(Current->ClassGeneratedBy))
            if (Dependency->WidgetTree)
                Dependency->WidgetTree->ForEachWidget([&](UWidget* Item) { Pending.Add(Item->GetClass()); });
    }
    // The panel creates the new slot from this class, so its default object stands in for the slot
    // during validation. All slot fields are checked before any widget is constructed.
    const UPanelWidget* Panel = Cast<UPanelWidget>(ParentWidget);
    UClass* SlotClass = Panel ? Panel->GetSlotClass() : nullptr;
    if (!SlotClass || !SlotClass->IsChildOf(UPanelSlot::StaticClass()))
        return TEXT("error: Parent panel reports no slot class. Nothing changed.");
    TArray<FSlotFieldRequest> SlotRequests;
    TArray<FString> PlannedLines;
    Error = ParseSlotFields(SlotFieldsJSON, SlotRequests);
    if (Error.IsEmpty())
        Error = CheckSlotFields(SlotClass->GetDefaultObject(), SlotRequests, PlannedLines);
    if (!Error.IsEmpty())
        return TEXT("error: ") + Error + TEXT(" Nothing changed.");
    const FString Details = FString::Printf(TEXT("asset: %s\nparent: %s\nwidget: %s\nclass: %s\nslot class: %s"), *Resolved.ObjectPath, *ParentWidget->GetName(), *NewName, *Class->GetPathName(), *SlotClass->GetPathName());
    if (!bApply)
    {
        const FString SlotPlan = SlotRequests.IsEmpty()
            ? FString(TEXT("\nClass defaults and a new default parent slot will be used. Pass SlotFieldsJSON to set slot fields in the same edit."))
            : FString::Printf(TEXT("\nslot fields (%d), class default -> requested:\n"), SlotRequests.Num()) + FString::Join(PlannedLines, TEXT("\n"));
        return TEXT("preview: Append one widget to the named parent. No widget constructed or added.\n") + Details + SlotPlan + TEXT("\nEdit replans from current state.");
    }
    // The stock palette path creates a designer template, not a live PIE widget.
    // Native constructors/palette hooks may run before the transaction below begins.
    ReleaseWidgetName(Blueprint->WidgetTree, FName(*NewName));
    UWidget* Created = Blueprint->WidgetTree->ConstructWidget<UWidget>(Class, FName(*NewName));
    if (Created) Created->CreatedFromPalette();
    if (!Created)
        return TEXT("error: Unreal did not create the designer widget. No child was attached; no save was requested.");
    if (Created->GetFName() != FName(*NewName))
    {
        Created->Rename(nullptr, GetTransientPackage(), REN_DontCreateRedirectors | REN_NonTransactional);
        return TEXT("error: Unreal changed the requested name. The unattached template was discarded; no child was attached or saved.");
    }
    // One outer transaction: the stock add operation nests inside it, so one undo removes the widget
    // together with its slot field values.
    const FScopedTransaction Transaction(TurboMCPTransactionGuard::TransactionContext, NSLOCTEXT("TurboMCP", "WidgetAdd", "Add designer widget"), nullptr);
    if (!UWidgetBlueprintEditorSubsystem::AddWidget(Blueprint, Created, ParentWidget, -1, Failure))
        return TEXT("error: Unreal did not confirm widget attachment: ") + Failure.ToString() + TEXT(" Inspect the tree before retrying; no save was requested.");
    if (Blueprint->WidgetTree->FindWidget(FName(*NewName)) != Created || Created->GetParent() != ParentWidget)
        return TurboMCPFail(ETurboMCPRefusal::VerifyFailed, TEXT("partial: Widget attachment could not be verified. Inspect ReadTurboMCPWidgetTree before retrying. No save was requested."), ETurboMCPResultRollback::NotSupported);
    UPanelSlot* NewSlot = Created->Slot;
    if (!NewSlot || NewSlot->GetClass() != SlotClass)
        return TurboMCPFail(ETurboMCPRefusal::VerifyFailed, TEXT("partial: Widget was added, but its slot class differs from the planned class ") + SlotClass->GetPathName()
            + TEXT(". No slot field was set. One undo removes the widget. Inspect ReadTurboMCPWidgetTree before retrying. No save was requested."), ETurboMCPResultRollback::NotSupported);
    FString SlotResult;
    if (!SlotRequests.IsEmpty())
    {
        TArray<FString> AppliedLines;
        Error = ApplySlotFields(NewSlot, SlotRequests, AppliedLines);
        if (!Error.IsEmpty())
        {
            // A widget with half its slot fields must not stay: undo the owned outer transaction.
            const FString SlotState = DescribeSlotFields(NewSlot);
            const bool bUndone = FTurboMCPRollback::EndAndUndoActiveTransaction();
            if (bUndone && Blueprint->WidgetTree->FindWidget(FName(*NewName)) == nullptr)
                return TEXT("error: Slot fields were not all applied: ") + Error
                    + TEXT("\nThe owned undo removed the widget and its slot changes; rollback=complete. No save was requested.\n") + Details;
            return TurboMCPFail(ETurboMCPRefusal::VerifyFailed, TEXT("partial: Widget was added, but its slot fields were not all applied: ") + Error
                + TEXT("\nThe rollback ") + (bUndone ? TEXT("did not remove the widget") : TEXT("could not run"))
                + TEXT("; rollback=failed. Inspect ReadTurboMCPWidgetTree before retrying. No save was requested.\n") + Details
                + TEXT("\nslot after add:\n") + SlotState, ETurboMCPResultRollback::Failed);
        }
        FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);
        SlotResult = FString::Printf(TEXT("\nslot fields set (%d), read back after editor notification:\n"), SlotRequests.Num()) + FString::Join(AppliedLines, TEXT("\n"));
    }
    else
        SlotResult = TEXT("\nClass defaults and default slot layout were used.");
    return TEXT("edited: Added one widget.\n") + Details + SlotResult + TEXT("\nslot after add:\n") + DescribeSlotFields(NewSlot)
        + TEXT("\nOne undo removes the widget and its slot values. Structural refresh requested; loaded dependent Blueprints may be affected. Native constructors and palette hooks may run. No full compile or save was requested. Read the tree and compile before saving. Change slot fields later with EditTurboMCPWidgetProperty, Target=slot.")
        + (bNewVariable ? FTurboMCPChildNames::Limit() : TEXT(""));
}
}

FString UTurboMCPPreviewToolset::PreviewTurboMCPWidgetAdd(const FString& Asset, const FString& Parent, const FString& WidgetClass, const FString& Name, const FString& SlotFieldsJSON)
{
    return AddDesignerWidget(Asset, Parent, WidgetClass, Name, SlotFieldsJSON, false);
}

FString UTurboMCPEditToolset::EditTurboMCPWidgetAdd(const FString& Asset, const FString& Parent, const FString& WidgetClass, const FString& Name, const FString& SlotFieldsJSON)
{
    return AddDesignerWidget(Asset, Parent, WidgetClass, Name, SlotFieldsJSON, true);
}

namespace
{
// Whole-struct text imports remain limited to simple values. Reference fields
// must be addressed explicitly so imports cannot replace object ownership.
bool IsWidgetValueType(const FProperty* Property, int32 Depth = 0)
{
    if (!Property || Property->ArrayDim != 1 || Depth > 12) return false;
    if (const FStructProperty* Struct = CastField<FStructProperty>(Property))
    {
        for (TFieldIterator<FProperty> It(Struct->Struct); It; ++It)
            if (!IsWidgetValueType(*It, Depth + 1)) return false;
        return true;
    }
    return CastField<FNumericProperty>(Property) || CastField<FBoolProperty>(Property) ||
        CastField<FEnumProperty>(Property) || CastField<FStrProperty>(Property) || CastField<FNameProperty>(Property);
}

bool IsSafeWidgetField(const FProperty* Property)
{
    if (!Property || Property->ArrayDim != 1 || !Property->HasAnyPropertyFlags(CPF_Edit) ||
        Property->HasAnyPropertyFlags(CPF_EditConst | CPF_DisableEditOnTemplate | CPF_Transient | CPF_EditorOnly |
            CPF_InstancedReference | CPF_ContainsInstancedReference | CPF_ExportObject)) return false;
    const FName Name = Property->GetFName();
    return Name != TEXT("bIsVariable") && Name != TEXT("Slot") && Name != TEXT("Parent") &&
        Name != TEXT("WidgetTree") && Name != TEXT("Navigation");
}

bool IsWidgetReferenceType(const FProperty* Property)
{
    // Hard asset references only. Soft, weak, interface and instanced pointers
    // have different lifetime/ownership rules and are not imported here.
    return CastField<FObjectProperty>(Property) != nullptr;
}

bool IsEditableWidgetValue(const FProperty* Property)
{
    return IsSafeWidgetField(Property) && (IsWidgetValueType(Property) || IsWidgetReferenceType(Property));
}

struct FWidgetFieldPath
{
    FProperty* Root = nullptr;
    FProperty* Leaf = nullptr;
    TArray<FProperty*> Children;
    void* Live = nullptr;
};

bool ResolveWidgetFieldPath(UObject* Object, const FString& Requested, FWidgetFieldPath& Result)
{
    TArray<FString> Parts;
    Requested.ParseIntoArray(Parts, TEXT("."), false);
    if (Parts.IsEmpty() || Parts.Num() > 12 || Requested.StartsWith(TEXT(".")) ||
        Requested.EndsWith(TEXT(".")) || Requested.Contains(TEXT(".."))) return false;
    UStruct* Type = Object->GetClass();
    void* Container = Object;
    for (int32 Index = 0; Index < Parts.Num(); ++Index)
    {
        FProperty* Field = FindFProperty<FProperty>(Type, *Parts[Index]);
        if (!IsSafeWidgetField(Field) || Field->GetName() != Parts[Index]) return false;
        if (!Result.Root) Result.Root = Field;
        Result.Leaf = Field;
        if (Index + 1 == Parts.Num())
        {
            if (!IsEditableWidgetValue(Field)) return false;
            Result.Live = Field->ContainerPtrToValuePtr<void>(Container);
        }
        else
        {
            const FStructProperty* Struct = CastField<FStructProperty>(Field);
            if (!Struct) return false;
            Result.Children.Add(Field);
            Container = Field->ContainerPtrToValuePtr<void>(Container);
            Type = Struct->Struct;
        }
    }
    return Result.Live != nullptr;
}

void* WidgetLeafInCopy(const FWidgetFieldPath& Path, void* RootCopy)
{
    void* Container = RootCopy;
    for (int32 Index = 1; Index < Path.Children.Num(); ++Index)
        Container = Path.Children[Index]->ContainerPtrToValuePtr<void>(Container);
    return Path.Children.IsEmpty() ? RootCopy : Path.Leaf->ContainerPtrToValuePtr<void>(Container);
}

FString ExportWidgetField(const FProperty* Property, const void* Value, UObject* Object)
{
    if (const FObjectProperty* Reference = CastField<FObjectProperty>(Property))
    {
        UObject* Target = Reference->GetObjectPropertyValue(Value);
        return Target ? Target->GetPathName() : TEXT("None");
    }
    return TurboMCPDataAssetValues::ExportValue(Property, Value, Object);
}

void ListWidgetFields(UStruct* Type, void* Container, const FString& Prefix, UObject* Object,
    TArray<FString>& Lines, int32 Depth = 0)
{
    if (Depth > 5 || Lines.Num() >= 160) return;
    for (TFieldIterator<FProperty> It(Type); It && Lines.Num() < 160; ++It)
    {
        FProperty* Field = *It;
        if (!IsSafeWidgetField(Field)) continue;
        const FString Path = Prefix.IsEmpty() ? Field->GetName() : Prefix + TEXT(".") + Field->GetName();
        void* Value = Field->ContainerPtrToValuePtr<void>(Container);
        if (IsEditableWidgetValue(Field))
            Lines.Add(FString::Printf(TEXT("%s [%s] = %s"), *Path, *Field->GetCPPType(),
                *ExportWidgetField(Field, Value, Object)));
        if (const FStructProperty* Struct = CastField<FStructProperty>(Field))
            if (!IsWidgetValueType(Field)) ListWidgetFields(Struct->Struct, Value, Path, Object, Lines, Depth + 1);
    }
}

FString ValidateWidgetReference(const FObjectProperty* Property, const FString& Input, UObject*& Resolved)
{
    const FString Path = Input.TrimStartAndEnd();
    if (Path == TEXT("None"))
        // The NoClear specifier sets the flag. Some engine properties have the metadata only.
        return Property->HasAnyPropertyFlags(CPF_NoClear) || Property->HasMetaData(TEXT("NoClear")) ? TEXT("This reference cannot be cleared.") : FString();
    if (!TurboMCPNameLength::Fits(Path)) return TEXT("The reference path is too long: ") + TurboMCPNameLength::Limit() + TEXT(".");
    if (!FPackageName::IsValidObjectPath(Path) || Path.Contains(TEXT(":")) ||
        !Path.StartsWith(TEXT("/"))) return TEXT("Use an exact Unreal object or generated-class path, or None.");
    if (!Path.StartsWith(TEXT("/Script/")))
    {
        const FString RegistryPath = Path.EndsWith(TEXT("_C")) ? Path.LeftChop(2) : Path;
        IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
        const FAssetData Data = Registry.GetAssetByObjectPath(FSoftObjectPath(RegistryPath));
        if (!Data.IsValid()) return TEXT("The referenced asset is missing from the Asset Registry. Nothing changed.");
        if (Data.AssetClassPath == UObjectRedirector::StaticClass()->GetClassPathName() ||
            Data.AssetClassPath == UWorld::StaticClass()->GetClassPathName())
            return TEXT("Redirectors and maps cannot be widget property references. Nothing changed.");
    }
    // LOAD_NoRedirects keeps a stale path from silently selecting another asset.
    Resolved = StaticLoadObject(UObject::StaticClass(), nullptr, *Path, nullptr, LOAD_NoRedirects);
    if (!Resolved || Resolved->IsA<UObjectRedirector>() || Resolved->IsA<UWorld>())
        return TEXT("The exact object or class path could not be loaded safely. Nothing changed.");
    if (!Resolved->IsA<UClass>() && !Resolved->IsAsset())
        return TEXT("Reference must name an asset or class, not an editor object or subobject. Nothing changed.");
    if (!Resolved->IsA(Property->PropertyClass))
        return FString::Printf(TEXT("Reference has class %s; expected %s. Nothing changed."),
            *Resolved->GetClass()->GetPathName(), *Property->PropertyClass->GetPathName());
    if (const FClassProperty* ClassField = CastField<FClassProperty>(Property))
    {
        const UClass* Class = Cast<UClass>(Resolved);
        if (!Class || !Class->IsChildOf(ClassField->MetaClass))
            return TEXT("Generated class is not a subclass of this field's required class. Nothing changed.");
    }
    auto MatchesClass = [Resolved](const FString& Name)
    {
        UClass* Constraint = LoadObject<UClass>(nullptr, *Name);
        if (!Constraint) return false;
        const UClass* Candidate = Cast<UClass>(Resolved);
        return Resolved->IsA(Constraint) || (Candidate &&
            (Candidate->IsChildOf(Constraint) || Candidate->ImplementsInterface(Constraint)));
    };
    const FString Allowed = Property->GetMetaData(TEXT("AllowedClasses"));
    if (!Allowed.IsEmpty())
    {
        TArray<FString> Classes; Allowed.ParseIntoArray(Classes, TEXT(","), true);
        bool bAllowed = false;
        for (FString Name : Classes) if (MatchesClass(Name.TrimStartAndEnd())) bAllowed = true;
        if (!bAllowed) return TEXT("Reference does not meet this field's AllowedClasses constraint. Nothing changed.");
    }
    const FString Disallowed = Property->GetMetaData(TEXT("DisallowedClasses"));
    if (!Disallowed.IsEmpty())
    {
        TArray<FString> Classes; Disallowed.ParseIntoArray(Classes, TEXT(","), true);
        for (FString Name : Classes) if (MatchesClass(Name.TrimStartAndEnd()))
            return TEXT("Reference matches this field's DisallowedClasses constraint. Nothing changed.");
    }
    const FString MustImplement = Property->GetMetaData(TEXT("MustImplement"));
    if (!MustImplement.IsEmpty())
    {
        UClass* Interface = LoadObject<UClass>(nullptr, *MustImplement);
        const UClass* Candidate = Cast<UClass>(Resolved);
        if (!Interface || !Candidate || !Candidate->ImplementsInterface(Interface))
            return TEXT("Class does not implement the interface required by this field. Nothing changed.");
    }
    return FString();
}

FString WidgetPropertyOperation(const FString& Asset, const FString& Widget, const FString& Target,
    const FString& PropertyName, const FString* Input, bool bApply)
{
    if (!IsInGameThread() || !GEditor || (Input && (!GEditor->CanTransact() || GEditor->IsPlaySessionInProgress() || TurboMCPTransactionGuard::IsForeignTransactionActive())))
        return TEXT("error: Property writes and previews require an idle editor outside PIE and transactions. Nothing changed.");
    FTurboMCPAssetResolver::FResolved Resolved;
    const FString Error = FTurboMCPAssetResolver::Resolve(Asset, Resolved);
    if (!Error.IsEmpty()) return Error;
    UWidgetBlueprint* Blueprint = LoadObject<UWidgetBlueprint>(nullptr, *Resolved.ObjectPath);
    if (!Blueprint || !Blueprint->WidgetTree) return TEXT("error: Asset must be a Widget Blueprint with a widget tree.");
    UWidget* Item = Blueprint->WidgetTree->FindWidget(FName(*Widget.TrimStartAndEnd()));
    if (!Item) return TEXT("error: Widget not found. Use ReadTurboMCPWidgetTree for its exact designer object name.");
    const FString TargetName = Target.TrimStartAndEnd().ToLower();
    if (TargetName != TEXT("widget") && TargetName != TEXT("slot")) return TEXT("error: Target must be widget or slot.");
    UObject* Object = TargetName == TEXT("slot") ? static_cast<UObject*>(Item->Slot.Get()) : Item;
    if (!Object) return TEXT("error: This widget has no parent slot. Select Target=widget or choose a child widget.");
    const FString Requested = PropertyName.TrimStartAndEnd();
    if (Requested.IsEmpty() && Input) return TEXT("error: Property is required for a write. Read properties first; empty never means all properties.");
    if (Requested.Equals(TEXT("Navigation"), ESearchCase::IgnoreCase))
    {
        if (Input) return TEXT("error: Navigation is read-only here. Preview/EditTurboMCPWidgetProperty cannot change Designer navigation. Nothing changed.");
        if (TargetName != TEXT("widget")) return TEXT("error: Navigation belongs to Target=widget, not its parent slot.");
        return TEXT("read: Designer navigation; stored rules, not observed runtime focus.\n")
            + FString::Printf(TEXT("asset: %s\nwidget: %s\ntarget: widget\n"), *Resolved.ObjectPath, *Item->GetName())
            + FTurboMCPWidgetTreeSync::ReadDesignerNavigation(Item);
    }
    const FString Identity = FString::Printf(TEXT("asset: %s\nwidget: %s\ntarget: %s\nclass: %s"), *Resolved.ObjectPath, *Item->GetName(), *TargetName, *Object->GetClass()->GetPathName());
    if (Requested.IsEmpty())
    {
        TArray<FString> Lines;
        ListWidgetFields(Object->GetClass(), Object, TEXT(""), Object, Lines);
        Lines.Sort();
        return TEXT("read: Supported editable widget properties.\n") + Identity + TEXT("\n") + FString::Join(Lines, TEXT("\n")) + TEXT("\nReference fields show exact paths or None when unset. Nested paths descend structs only; containers, ownership fields, delegates and localized text are omitted. At most 160 fields are listed. Property=Navigation on Target=widget is read-only. Values use Unreal property text, not JSON; this is not a full object export.");
    }
    FWidgetFieldPath Field;
    if (!ResolveWidgetFieldPath(Object, Requested, Field))
        return FString::Printf(TEXT("error: Property path %s is missing on %s, not editable or outside supported value/reference types. Paths may descend structs only. Read with an empty Property to list supported paths. Nothing changed."), *Requested, *Object->GetClass()->GetPathName());
    FProperty* Property = Field.Leaf;
    void* Live = Field.Live;
    const FString Before = ExportWidgetField(Property, Live, Object);
    const FString Header = Identity + FString::Printf(TEXT("\nproperty: %s\ntype: %s"), *Requested, *Property->GetCPPType());
    if (!Input) return TEXT("read: Widget property.\n") + Header + TEXT("\nvalue: ") + Before;
    if (Input->Len() > 65536) return TEXT("error: Value exceeds 65536 characters. Nothing changed.");
    // Copy the entire top-level property. A nested field edit cannot discard
    // sibling brush/slot settings, and preview never touches the live object.
    void* Temporary = FMemory::Malloc(Field.Root->GetSize(), Field.Root->GetMinAlignment());
    Field.Root->InitializeValue(Temporary);
    ON_SCOPE_EXIT { Field.Root->DestroyValue(Temporary); FMemory::Free(Temporary); };
    void* RootLive = Field.Root->ContainerPtrToValuePtr<void>(Object);
    Field.Root->CopyCompleteValue(Temporary, RootLive);
    void* ProposedValue = WidgetLeafInCopy(Field, Temporary);
    const bool bReference = IsWidgetReferenceType(Property);
    if (bReference)
    {
        UObject* Reference = nullptr;
        const FString Validation = ValidateWidgetReference(CastFieldChecked<FObjectProperty>(Property), *Input, Reference);
        if (!Validation.IsEmpty()) return TEXT("error: ") + Validation;
        CastFieldChecked<FObjectProperty>(Property)->SetObjectPropertyValue(ProposedValue, Reference);
    }
    else
    {
        // The engine import skips an unknown struct field, for example "(Lef=4)", without a message.
        // ImportValue refuses that field, so a typo cannot report a value that was not set.
        FString ImportError;
        if (!TurboMCPDataAssetValues::ImportValue(Property, *Input, ProposedValue, Object, ImportError))
            return TEXT("error: Value is invalid, incomplete or non-finite. Nothing changed. Read the current value for its Unreal text format. ") + ImportError;
    }
    const FString Proposed = ExportWidgetField(Property, ProposedValue, Object);
    const FString LoadNote = bReference ? TEXT(" Exact reference validation can load the named asset and run native load hooks; no asset was saved.\n") : TEXT("");
    if (!bApply) return TEXT("preview: Widget property only; nothing changed.\n") + Header + TEXT("\nbefore: ") + Before + TEXT("\nafter: ") + Proposed + TEXT("\n") + LoadNote + TEXT("Edit revalidates against current state. Compile/save are separate.");
    if (TurboMCPDataAssetValues::SameValue(Property, Live, ProposedValue))
    {
        const FString CaseNote = TurboMCPDataAssetValues::LetterCaseNote(Property, Live, ProposedValue);
        return TEXT("unchanged: Property already has the requested value.") + (CaseNote.IsEmpty() ? FString() : TEXT(" ") + CaseNote) + TEXT("\n") + Header + TEXT("\nvalue: ") + Before;
    }
    const FScopedTransaction Transaction(TurboMCPTransactionGuard::TransactionContext, NSLOCTEXT("TurboMCP", "WidgetProperty", "Set widget property"), nullptr);
    Blueprint->Modify();
    Object->SetFlags(RF_Transactional);
    Object->Modify();
    Object->PreEditChange(Field.Root);
    Field.Root->CopyCompleteValue(RootLive, Temporary);
    FPropertyChangedEvent Changed(Field.Root, EPropertyChangeType::ValueSet);
    Object->PostEditChangeProperty(Changed);
    FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);
    FWidgetFieldPath Readback;
    if (!ResolveWidgetFieldPath(Object, Requested, Readback))
        return TEXT("edited: Property was changed, but its path was unavailable after native editor notifications. Re-read the widget before another edit. No compile or save was requested.");
    const FString After = ExportWidgetField(Readback.Leaf, Readback.Live, Object);
    return TEXT("edited: Widget property updated in memory; current value read back after editor notification.\n") + Header + TEXT("\nbefore: ") + Before + TEXT("\nafter: ") + After + TEXT("\n") + LoadNote + TEXT("Native property-change hooks may run. Inspect rendered behavior separately. No compile or save was requested.");
}
}

FString UTurboMCPReadToolset::ReadTurboMCPWidgetProperty(const FString& Asset, const FString& Widget, const FString& Target, const FString& Property)
{
    return WidgetPropertyOperation(Asset, Widget, Target, Property, nullptr, false);
}
FString UTurboMCPPreviewToolset::PreviewTurboMCPWidgetProperty(const FString& Asset, const FString& Widget, const FString& Target, const FString& Property, const FString& Value)
{
    return WidgetPropertyOperation(Asset, Widget, Target, Property, &Value, false);
}
FString UTurboMCPEditToolset::EditTurboMCPWidgetProperty(const FString& Asset, const FString& Widget, const FString& Target, const FString& Property, const FString& Value)
{
    return WidgetPropertyOperation(Asset, Widget, Target, Property, &Value, true);
}

namespace
{
constexpr int32 MaxSlotFields = 32;

/** One slot field resolved and imported into a private copy of its top-level property. */
struct FStagedSlotValue
{
    FWidgetFieldPath Field;
    void* RootCopy = nullptr;
    FString Before;
    FString Proposed;

    FStagedSlotValue() = default;
    FStagedSlotValue(const FStagedSlotValue&) = delete;
    FStagedSlotValue& operator=(const FStagedSlotValue&) = delete;
    ~FStagedSlotValue()
    {
        if (RootCopy)
        {
            Field.Root->DestroyValue(RootCopy);
            FMemory::Free(RootCopy);
        }
    }
};

FString SupportedSlotPaths(UObject* Slot)
{
    TArray<FString> Lines;
    ListWidgetFields(Slot->GetClass(), Slot, TEXT(""), Slot, Lines);
    TArray<FString> Paths;
    Paths.Reserve(Lines.Num());
    for (const FString& Line : Lines)
    {
        FString Path;
        if (Line.Split(TEXT(" ["), &Path, nullptr))
            Paths.Add(MoveTemp(Path));
    }
    Paths.Sort();
    return FString::Join(Paths, TEXT(", "));
}

// Slot fields accept values only. A reference field would need asset loads and ownership checks that
// EditTurboMCPWidgetProperty already performs one field at a time.
FString StageSlotValue(UObject* Slot, const FSlotFieldRequest& Request, FStagedSlotValue& Out)
{
    if (!ResolveWidgetFieldPath(Slot, Request.Path, Out.Field) || !IsWidgetValueType(Out.Field.Leaf))
        return FString::Printf(TEXT("Slot field %s is not an editable value field of %s. Field names are case-sensitive. Supported fields: %s."),
            *Request.Path, *Slot->GetClass()->GetPathName(), *SupportedSlotPaths(Slot));
    Out.Before = ExportWidgetField(Out.Field.Leaf, Out.Field.Live, Slot);
    Out.RootCopy = FMemory::Malloc(Out.Field.Root->GetSize(), Out.Field.Root->GetMinAlignment());
    Out.Field.Root->InitializeValue(Out.RootCopy);
    Out.Field.Root->CopyCompleteValue(Out.RootCopy, Out.Field.Root->ContainerPtrToValuePtr<void>(Slot));
    void* Proposed = WidgetLeafInCopy(Out.Field, Out.RootCopy);
    // The engine import skips an unknown struct field, for example "(Lef=4)", without a message.
    // ImportValue refuses that field, so a typo cannot report a slot value that was not set.
    FString ImportError;
    if (!TurboMCPDataAssetValues::ImportValue(Out.Field.Leaf, Request.Value, Proposed, Slot, ImportError))
        return FString::Printf(TEXT("Slot field %s has an invalid, incomplete or non-finite value: %s. Use Unreal property text; ReadTurboMCPWidgetProperty with Target=slot shows the format. %s"),
            *Request.Path, *Request.Value, *ImportError);
    Out.Proposed = ExportWidgetField(Out.Field.Leaf, Proposed, Slot);
    return FString();
}

FString ParseSlotFields(const FString& Json, TArray<FSlotFieldRequest>& OutRequests)
{
    const FString Input = Json.TrimStartAndEnd();
    if (Input.IsEmpty())
        return FString();
    TSharedPtr<FJsonObject> Object;
    if (Input.Len() > 65536 || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Input), Object) || !Object.IsValid())
        return TEXT("SlotFieldsJSON must be a JSON object of at most 65536 characters, for example {\"HorizontalAlignment\":\"HAlign_Fill\"}.");
    if (Object->Values.Num() > MaxSlotFields)
        return FString::Printf(TEXT("SlotFieldsJSON names %d fields; the limit is %d."), Object->Values.Num(), MaxSlotFields);
    OutRequests.Reserve(Object->Values.Num());
    for (const auto& Item : Object->Values)
    {
        const FString Path(*Item.Key);
        FString Value;
        if (Path.IsEmpty() || !Item.Value.IsValid() || Item.Value->Type == EJson::Object || Item.Value->Type == EJson::Array
            || !Item.Value->TryGetString(Value))
            return FString::Printf(TEXT("Slot field %s needs a string in Unreal property text, for example \"HAlign_Fill\" or \"(Left=4,Top=4,Right=4,Bottom=4)\"."), *Path);
        OutRequests.Add(FSlotFieldRequest{Path, Value});
    }
    // A field and one of its own sub-fields would make the result depend on the write order.
    for (const FSlotFieldRequest& Outer : OutRequests)
        for (const FSlotFieldRequest& Inner : OutRequests)
            if (&Outer != &Inner && Inner.Path.StartsWith(Outer.Path + TEXT("."), ESearchCase::CaseSensitive))
                return FString::Printf(TEXT("Slot fields %s and %s overlap. Name each value once."), *Outer.Path, *Inner.Path);
    return FString();
}

FString CheckSlotFields(UObject* Slot, const TArray<FSlotFieldRequest>& Requests, TArray<FString>& OutLines)
{
    for (const FSlotFieldRequest& Request : Requests)
    {
        FStagedSlotValue Staged;
        const FString Error = StageSlotValue(Slot, Request, Staged);
        if (!Error.IsEmpty())
            return Error;
        OutLines.Add(FString::Printf(TEXT("%s: %s -> %s"), *Request.Path, *Staged.Before, *Staged.Proposed));
    }
    return FString();
}

FString ApplySlotFields(UObject* Slot, const TArray<FSlotFieldRequest>& Requests, TArray<FString>& OutLines)
{
    TArray<FString> Planned;
    FString Error = CheckSlotFields(Slot, Requests, Planned);
    if (!Error.IsEmpty())
        return Error;
    Slot->SetFlags(RF_Transactional);
    Slot->Modify();
    TArray<FString> Expected;
    Expected.Reserve(Requests.Num());
    for (const FSlotFieldRequest& Request : Requests)
    {
        // Stage again from the current value: two fields can share one top-level struct, and an
        // earlier stage would overwrite the sibling value written just before.
        FStagedSlotValue Staged;
        Error = StageSlotValue(Slot, Request, Staged);
        if (!Error.IsEmpty())
            return Error;
        Slot->PreEditChange(Staged.Field.Root);
        Staged.Field.Root->CopyCompleteValue(Staged.Field.Root->ContainerPtrToValuePtr<void>(Slot), Staged.RootCopy);
        FPropertyChangedEvent Changed(Staged.Field.Root, EPropertyChangeType::ValueSet);
        Slot->PostEditChangeProperty(Changed);
        Expected.Add(Staged.Proposed);
    }
    TArray<FString> Mismatches;
    for (int32 Index = 0; Index < Requests.Num(); ++Index)
    {
        FWidgetFieldPath Readback;
        const FString Actual = ResolveWidgetFieldPath(Slot, Requests[Index].Path, Readback)
            ? ExportWidgetField(Readback.Leaf, Readback.Live, Slot) : FString(TEXT("<unavailable>"));
        OutLines.Add(FString::Printf(TEXT("%s = %s"), *Requests[Index].Path, *Actual));
        if (!Actual.Equals(Expected[Index], ESearchCase::CaseSensitive))
            Mismatches.Add(FString::Printf(TEXT("%s requested %s, read back %s"), *Requests[Index].Path, *Expected[Index], *Actual));
    }
    return Mismatches.IsEmpty() ? FString() : TEXT("read-back differs: ") + FString::Join(Mismatches, TEXT("; "));
}

FString DescribeSlotFields(UObject* Slot)
{
    TArray<FString> Lines;
    ListWidgetFields(Slot->GetClass(), Slot, TEXT(""), Slot, Lines);
    Lines.Sort();
    return FString::Join(Lines, TEXT("\n"));
}
}
