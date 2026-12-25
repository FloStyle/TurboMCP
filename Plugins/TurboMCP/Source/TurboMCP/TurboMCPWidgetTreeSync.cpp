// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPWidgetTreeSync.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetNavigation.h"
#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "Blueprint/WidgetTree.h"
#include "Components/NamedSlotInterface.h"
#include "Components/PanelSlot.h"
#include "Components/PanelWidget.h"
#include "Components/Widget.h"
#include "Components/Button.h"
#include "EdGraph/EdGraph.h"
#include "Engine/Blueprint.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"
#include "WidgetBlueprint.h"
#include "UObject/UnrealType.h"

#include "TurboMCPAssetResolver.h"

namespace
{
    // Inspect reflected Common UI context without a hard CommonUI dependency.
    // These comments are inspection metadata, never widget write-back input.
    FString CommonButtonContext(UObject* Object, const FString& Label)
    {
        if (!Object) return FString();
        bool IsCommonButton = false;
        for (const UClass* Class = Object->GetClass(); Class; Class = Class->GetSuperClass())
            if (Class->GetPathName() == TEXT("/Script/CommonUI.CommonButtonBase")) IsCommonButton = true;
        if (!IsCommonButton) return FString();
        FString Out = TEXT("\n; Common Button context: ") + Label + TEXT("; class=") + Object->GetClass()->GetPathName();
        const FClassProperty* Property = FindFProperty<FClassProperty>(Object->GetClass(), TEXT("Style"));
        UClass* Style = Property ? Cast<UClass>(Property->GetObjectPropertyValue_InContainer(Object)) : nullptr;
        Out += TEXT("\n; Style=") + (Style ? Style->GetPathName() : FString(TEXT("None (no assigned style class)")));
        Out += TEXT("\n; Style values and runtime overrides are not included. Inspect the style asset before changing appearance.");
        for (const TCHAR* Name : {TEXT("BP_OnHovered"), TEXT("BP_OnUnhovered")})
            if (UFunction* Function = Object->GetClass()->FindFunctionByName(Name))
                Out += FString::Printf(TEXT("\n; inherited event: %s; owner=%s; override in the button Blueprint, not a parent delegate binding."), Name, *Function->GetOuterUClass()->GetPathName());
        return Out;
    }

	/**
	 * A short visibility name, matching what the existing reader prints so the two tools agree.
	 *
	 * A SECOND SPELLING OF THE SAME ENUM WOULD BE A SECOND DIALECT, and the reader is the thing an agent
	 * compares against, so this restates the mapping rather than inventing one. The values are the engine's
	 * own enumerators (`ESlateVisibility`), spelled the way the details panel shows them.
	 */
	FString VisibilityName(ESlateVisibility InVisibility)
	{
		switch (InVisibility)
		{
		case ESlateVisibility::Visible:              return TEXT("Visible");
		case ESlateVisibility::Collapsed:            return TEXT("Collapsed");
		case ESlateVisibility::Hidden:               return TEXT("Hidden");
		case ESlateVisibility::HitTestInvisible:     return TEXT("HitTestInvisible");
		case ESlateVisibility::SelfHitTestInvisible: return TEXT("SelfHitTestInvisible");
		default:                                     return TEXT("Visible");
		}
	}

	/** The class name in the form the dialect's rule 8.2.5 asks for: the concrete class, not a base. */
	FString ClassNameOf(const UWidget* InWidget)
	{
		return InWidget != nullptr && InWidget->GetClass() != nullptr
			? InWidget->GetClass()->GetName()
			: FString();
	}

	/**
	 * The slot's own assignments, read BY REFLECTION because `UPanelSlot` exposes no getter.
	 *
	 * `Padding` IS THE ONE THE READER ALREADY PRINTS, so it is the one this writes, and the value is emitted
	 * ONLY WHEN IT IS NOT ZERO - the same rule the reader follows, because a line of zeroes on every widget
	 * is noise and an agent reading two tools must see the same shape in both.
	 *
	 * The walk is limited to `Padding`. ReadTurboMCPWidgetProperty lists every slot field.
	 */
	void SlotAssignments(const UWidget* InWidget, TArray<TurboMCPWidgetTreeText::FAssignment>& OutSlot)
	{
		if (InWidget == nullptr || InWidget->Slot == nullptr)
		{
			return;
		}

		UPanelSlot* Slot = InWidget->Slot;
		if (FStructProperty* PadProperty = FindFProperty<FStructProperty>(Slot->GetClass(), TEXT("Padding")))
		{
			if (const FMargin* Pad = PadProperty->ContainerPtrToValuePtr<FMargin>(Slot))
			{
				const bool bAnyPadding = Pad->Left != 0.0f
					|| Pad->Top != 0.0f
					|| Pad->Right != 0.0f
					|| Pad->Bottom != 0.0f;
				if (bAnyPadding)
				{
					TurboMCPWidgetTreeText::FAssignment Assignment;
					Assignment.Name = TEXT("padding");
					Assignment.Value = FString::Printf(TEXT("%.9g,%.9g,%.9g,%.9g"),
						Pad->Left, Pad->Top, Pad->Right, Pad->Bottom);
					OutSlot.Add(MoveTemp(Assignment));
				}
			}
		}
	}

	/**
	 * The widget's own assignments, limited to what the reader prints, for the same reason.
	 *
	 * `Visibility` is printed only when it is not the default, to keep the text short.
	 */
	void WidgetAssignments(const UWidget* InWidget, TArray<TurboMCPWidgetTreeText::FAssignment>& OutProperties)
	{
		if (InWidget == nullptr)
		{
			return;
		}

		const ESlateVisibility Visibility = InWidget->GetVisibility();
		if (Visibility != ESlateVisibility::Visible)
		{
			TurboMCPWidgetTreeText::FAssignment Assignment;
			Assignment.Name = TEXT("Visibility");
			Assignment.Value = VisibilityName(Visibility);
			OutProperties.Add(MoveTemp(Assignment));
		}
	}

	/** Joins a parent path and a name the way the dialect derives paths: `/` between segments. */
	FString JoinPath(const FString& InParentPath, const FString& InName)
	{
		return InParentPath.IsEmpty() ? InName : InParentPath + TEXT("/") + InName;
	}

	/** The package of the Widget Blueprint whose tree holds the widget, or empty when InTree holds it. */
	FString OwnerOf(const UWidget* InWidget, const UWidgetTree* InTree)
	{
		const UWidgetTree* Holder = InWidget->GetTypedOuter<UWidgetTree>();
		const UUserWidget* Host = Holder != nullptr && Holder != InTree ? Holder->GetTypedOuter<UUserWidget>() : nullptr;
		if (Host == nullptr)
		{
			return FString();
		}
		// A child class without its own tree uses the tree of its parent class.
		const UWidgetBlueprintGeneratedClass* Class = Cast<UWidgetBlueprintGeneratedClass>(Host->GetClass());
		const UClass* Owner = Class != nullptr ? Class->FindWidgetTreeOwningClass() : nullptr;
		return (Owner != nullptr ? Owner : Host->GetClass())->GetOutermost()->GetName();
	}

	/**
	 * THE WALK, AND THE REASON THIS FILE EXISTS.
	 *
	 * Children are taken through `UPanelWidget::GetChildrenCount` and `GetChildAt`
	 * (`Components/PanelWidget.h:28,36`) IN INDEX ORDER, because THAT INDEX IS THE SLOT ORDER and slot order
	 * is the tree's draw order - dialect rule 8.2.3. The widget tree's own flat `AllWidgets` array is not
	 * used here on purpose: it is the flattening that loses the fact this dialect was invented to carry.
	 */
	void WalkWidget(const UWidget* InWidget,
		const UWidgetTree* InTree,
		const FString& InParentPath,
		TSet<const UWidget*>& InOutVisited,
		TurboMCPWidgetTreeText::FNode& OutNode)
	{
		OutNode = TurboMCPWidgetTreeText::FNode();
		if (InWidget == nullptr || InOutVisited.Contains(InWidget))
		{
			return;
		}
		InOutVisited.Add(InWidget);

		OutNode.Name = InWidget->GetFName().ToString();
		OutNode.ClassName = ClassNameOf(InWidget);
		OutNode.bIsVariable = InWidget->bIsVariable;
		OutNode.Owner = OwnerOf(InWidget, InTree);

		OutNode.Path = JoinPath(InParentPath, OutNode.Name);

		SlotAssignments(InWidget, OutNode.Slot);
		WidgetAssignments(InWidget, OutNode.Properties);

		// A placed user widget has a separate WidgetTree and may expose content through
		// INamedSlotInterface. Treat both as descendants of the placed widget. The visited
		// set prevents a named slot that is also reachable through its panel from appearing
		// twice, and prevents malformed cyclic ownership from recursing forever.
		TArray<const UWidget*> Children;
		if (const UPanelWidget* Panel = Cast<UPanelWidget>(InWidget))
		{
			const int32 ChildCount = Panel->GetChildrenCount();
			for (int32 Index = 0; Index < ChildCount; ++Index)
			{
				if (const UWidget* Child = Panel->GetChildAt(Index))
				{
					Children.Add(Child);
				}
			}
		}

		if (const UUserWidget* UserWidget = Cast<UUserWidget>(InWidget))
		{
			if (UserWidget->WidgetTree != nullptr && UserWidget->WidgetTree->RootWidget != nullptr)
			{
				Children.Add(UserWidget->WidgetTree->RootWidget);
			}
		}

		if (const INamedSlotInterface* NamedSlots = Cast<INamedSlotInterface>(InWidget))
		{
			TArray<FName> SlotNames;
			NamedSlots->GetSlotNames(SlotNames);
			for (const FName SlotName : SlotNames)
			{
				if (const UWidget* Content = NamedSlots->GetContentForSlot(SlotName))
				{
					Children.Add(Content);
				}
			}
		}

		for (const UWidget* Child : Children)
		{
			if (InOutVisited.Contains(Child))
			{
				continue;
			}
			TurboMCPWidgetTreeText::FNode ChildNode;
			WalkWidget(Child, InTree, OutNode.Path, InOutVisited, ChildNode);
			if (!ChildNode.Name.IsEmpty())
			{
				OutNode.Children.Add(MoveTemp(ChildNode));
			}
		}
	}

	/**
	 * Loads and validates the target, so every entry point refuses the same way.
	 *
	 * `FTurboMCPAssetResolver::Resolve` RETURNS AN ERROR STRING rather than a bool - empty means success and
	 * a non-empty string is already a complete error line for an agent
	 * (`TurboMCPAssetResolver.h:64-67`). Reading the header settles that; assuming the bool shape did not,
	 * and it cost one build.
	 */
	UBaseWidgetBlueprint* LoadWidgetBlueprint(const FString& InAsset, FString& OutError)
	{
		FTurboMCPAssetResolver::FResolved Resolved;
		const FString ResolveError = FTurboMCPAssetResolver::Resolve(InAsset, Resolved);
		if (!ResolveError.IsEmpty())
		{
			OutError = ResolveError;
			return nullptr;
		}

		// The resolver yields an object path; `LoadObject` wants the whole thing, which is what `FResolved`
		// carries. The package half is not needed here because a Widget Blueprint is addressed by object.
		UObject* Loaded = LoadObject<UObject>(nullptr, *Resolved.ObjectPath);
		if (Loaded == nullptr)
		{
			OutError = FString::Printf(TEXT("%s resolved but could not be loaded."), *InAsset);
			return nullptr;
		}

		UBaseWidgetBlueprint* WidgetBlueprint = Cast<UBaseWidgetBlueprint>(Loaded);
		if (WidgetBlueprint == nullptr)
		{
			// NAMED RATHER THAN SILENTLY EMPTY. A blueprint that is not a Widget Blueprint has no widget
			// tree at all, which is a different answer from a Widget Blueprint with an empty tree.
			OutError = FString::Printf(
				TEXT("%s is a %s, not a Widget Blueprint, so it has no widget tree."),
				*Resolved.ObjectPath, *Loaded->GetClass()->GetName());
			return nullptr;
		}

		return WidgetBlueprint;
	}
}

bool FTurboMCPWidgetTreeSync::Walk(UBaseWidgetBlueprint* InWidgetBlueprint,
	TurboMCPWidgetTreeText::FTree& OutTree, FString& OutError)
{
	OutError.Empty();
	OutTree = TurboMCPWidgetTreeText::FTree();

	if (InWidgetBlueprint == nullptr)
	{
		OutError = TEXT("no widget blueprint was given");
		return false;
	}

	UWidgetTree* Tree = InWidgetBlueprint->WidgetTree;
	if (Tree == nullptr)
	{
		// A Widget Blueprint with no tree is a FACT rather than an error, and `bHasTree` stays false so a
		// caller can tell "no tree" from "an empty tree" - the same distinction the reader makes.
		return true;
	}

	TSet<const UWidget*> Visited;
	if (Tree->RootWidget != nullptr)
	{
		WalkWidget(Tree->RootWidget, Tree, FString(), Visited, OutTree.Root);
		OutTree.bHasTree = !OutTree.Root.Name.IsEmpty();
	}

	// The tree itself holds the content that this asset puts in the named slots of its parent class.
	TArray<FName> SlotNames;
	Tree->GetSlotNames(SlotNames);
	for (const FName SlotName : SlotNames)
	{
		const UWidget* Content = Tree->GetContentForSlot(SlotName);
		if (Content == nullptr || Visited.Contains(Content))
		{
			continue;
		}
		TurboMCPWidgetTreeText::FNamedSlot& NamedSlot = OutTree.NamedSlots.AddDefaulted_GetRef();
		NamedSlot.Name = SlotName.ToString();
		WalkWidget(Content, Tree, FString(), Visited, NamedSlot.Content);
	}
	return true;
}

FString FTurboMCPWidgetTreeSync::Read(const FString& Asset)
{
	if (Asset.TrimStartAndEnd().IsEmpty())
	{
		return TEXT("error: no asset given. Pass the Widget Blueprint to read, ")
			TEXT("for example /Game/Tests/Kit/TA07_Card");
	}

	FString Error;
	UBaseWidgetBlueprint* WidgetBlueprint = LoadWidgetBlueprint(Asset, Error);
	if (WidgetBlueprint == nullptr)
	{
		return FString::Printf(TEXT("error: %s"), *Error);
	}

	TurboMCPWidgetTreeText::FTree Tree;
	if (!Walk(WidgetBlueprint, Tree, Error))
	{
		return FString::Printf(TEXT("error: %s"), *Error);
	}

	if (!Tree.bHasTree && Tree.NamedSlots.IsEmpty())
	{
		// SAID RATHER THAN RENDERED AS NOTHING, because an empty answer and an absent tree are the two
		// things this project's `P1` rule exists to keep apart.
		return FString::Printf(
			TEXT("read: %s\n; This Widget Blueprint has no root widget to display. This does not describe its graphs or animations."),
			*Asset);
	}

	FString Context;
	if (WidgetBlueprint->GeneratedClass)
		Context += CommonButtonContext(WidgetBlueprint->GeneratedClass->GetDefaultObject(), TEXT("compiled class defaults; not a live instance"));
	if (WidgetBlueprint->WidgetTree)
		WidgetBlueprint->WidgetTree->ForEachWidget([&](UWidget* Widget)
		{
			Context += CommonButtonContext(Widget, Widget->GetPathName());
			const FString DesignerContext = ReadDesignerContext(Widget);
			if (!DesignerContext.IsEmpty())
				Context += TEXT("\n; Designer context: ") + Widget->GetPathName()
					+ TEXT("; ") + DesignerContext.Replace(TEXT("\n"), TEXT("\n; "));
		});
	return TurboMCPWidgetTreeText::Render(Tree, 0)
		+ TEXT("\n; Coverage: hierarchy, names, classes, paths, variable flags, non-default visibility and selected slot padding.\n")
		+ TEXT("; An entry with :owned-by is an inner widget of a placed user widget. It is read-only here: edit it in the named Widget Blueprint.\n")
		+ TEXT("; This is not a complete widget export: other properties, bindings and animations are not included.\n")
		+ TEXT("; Do not use this text as a lossless backup or assume replacement preserves omitted data.") + Context;
}

FString FTurboMCPWidgetTreeSync::ReadDesignerNavigation(const UWidget* Widget)
{
    if (!Widget) return TEXT("navigation: widget unavailable");
    if (!Widget->Navigation) return TEXT("navigation: absent (engine defaults apply)");

    const UWidgetNavigation* Navigation = Widget->Navigation;
    const UEnum* RuleEnum = StaticEnum<EUINavigationRule>();
    struct FDirection
    {
        const TCHAR* Name;
        const FWidgetNavigationData* Data;
    };
    const FDirection Directions[] = {
        { TEXT("Up"), &Navigation->Up }, { TEXT("Down"), &Navigation->Down },
        { TEXT("Left"), &Navigation->Left }, { TEXT("Right"), &Navigation->Right },
        { TEXT("Next"), &Navigation->Next }, { TEXT("Previous"), &Navigation->Previous }
    };
    FString Result = TEXT("navigation: stored Designer rules (not runtime focus)");
    for (const FDirection& Direction : Directions)
    {
        const FWidgetNavigationData& Data = *Direction.Data;
        const FString Rule = RuleEnum ? RuleEnum->GetNameStringByValue(static_cast<int64>(Data.Rule)) : TEXT("Unknown");
        Result += FString::Printf(TEXT("\n%s: %s"), Direction.Name, *Rule);
        if (!Data.WidgetToFocus.IsNone())
        {
            const TCHAR* NameKind = Data.Rule == EUINavigationRule::Explicit ? TEXT("target")
                : (Data.Rule == EUINavigationRule::Custom || Data.Rule == EUINavigationRule::CustomBoundary)
                    ? TEXT("function") : TEXT("stored name");
            Result += FString::Printf(TEXT("; %s=%s"), NameKind, *Data.WidgetToFocus.ToString());
        }
    }
    return Result;
}

FString FTurboMCPWidgetTreeSync::ReadDesignerContext(const UWidget* Widget)
{
    if (!Widget) return FString();
    FString Result;
    if (const UButton* Button = Cast<UButton>(Widget))
        Result = FString::Printf(TEXT("focusable (Designer): %s"), Button->GetIsFocusable() ? TEXT("true") : TEXT("false"));
    else if (const UUserWidget* UserWidget = Cast<UUserWidget>(Widget))
        Result = FString::Printf(TEXT("focusable (Designer): %s"), UserWidget->IsFocusable() ? TEXT("true") : TEXT("false"));

    auto AddFact = [&Result](const FString& Fact)
    {
        if (!Result.IsEmpty()) Result += TEXT("\n");
        Result += Fact;
    };
    if (Widget->GetClipping() != EWidgetClipping::Inherit)
    {
        const UEnum* ClippingEnum = StaticEnum<EWidgetClipping>();
        AddFact(TEXT("clipping: ") + (ClippingEnum
            ? ClippingEnum->GetNameStringByValue(static_cast<int64>(Widget->GetClipping())) : TEXT("Unknown")));
    }
    const FWidgetTransform& Transform = Widget->GetRenderTransform();
    if (!Transform.IsIdentity())
        AddFact(FString::Printf(TEXT("render transform: translation=%s; scale=%s; shear=%s; angle=%.3f"),
            *Transform.Translation.ToString(), *Transform.Scale.ToString(),
            *Transform.Shear.ToString(), Transform.Angle));
    if (Widget->Navigation)
    {
        // The property reader supplies all six rules. Keep the tree scannable by
        // showing only exceptions to Escape while preserving explicit names.
        const UWidgetNavigation* Navigation = Widget->Navigation;
        const UEnum* RuleEnum = StaticEnum<EUINavigationRule>();
        FString Summary;
        const TPair<const TCHAR*, const FWidgetNavigationData*> Directions[] = {
            { TEXT("Up"), &Navigation->Up }, { TEXT("Down"), &Navigation->Down },
            { TEXT("Left"), &Navigation->Left }, { TEXT("Right"), &Navigation->Right },
            { TEXT("Next"), &Navigation->Next }, { TEXT("Previous"), &Navigation->Previous }
        };
        for (const auto& Direction : Directions)
        {
            if (Direction.Value->Rule == EUINavigationRule::Escape && Direction.Value->WidgetToFocus.IsNone()) continue;
            if (!Summary.IsEmpty()) Summary += TEXT("; ");
            Summary += FString(Direction.Key) + TEXT("=") + (RuleEnum
                ? RuleEnum->GetNameStringByValue(static_cast<int64>(Direction.Value->Rule)) : TEXT("Unknown"));
            if (!Direction.Value->WidgetToFocus.IsNone())
                Summary += TEXT("(") + Direction.Value->WidgetToFocus.ToString() + TEXT(")");
        }
        if (!Summary.IsEmpty()) AddFact(TEXT("navigation (Designer): ") + Summary);
    }
    return Result;
}
