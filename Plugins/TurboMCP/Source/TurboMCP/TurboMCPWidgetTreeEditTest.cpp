// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Animation/WidgetAnimation.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/NamedSlot.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "HAL/FileManager.h"
#include "K2Node_CallFunctionOnMember.h"
#include "K2Node_ComponentBoundEvent.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/AutomationTest.h"
#include "Misc/PackageName.h"
#include "Misc/ScopeExit.h"
#include "Modules/ModuleManager.h"
#include "MovieScene.h"
#include "MovieScenePossessable.h"
#include "PackageTools.h"
#include "PlayInEditorDataTypes.h"
#include "ScopedTransaction.h"
#include "TurboMCPWidgetTreeEditFixture.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "WidgetBlueprint.h"
#include "WidgetBlueprintEditorSubsystem.h"

namespace TurboMCPWidgetTreeEditTest
{
	/** Makes the native fixture class a valid Blueprint parent for the life of this object. */
	struct FBlueprintableFixture
	{
		FBlueprintableFixture() { UTurboMCPWidgetTreeEditFixture::StaticClass()->SetMetaData(TEXT("IsBlueprintBase"), TEXT("true")); }
		~FBlueprintableFixture() { UTurboMCPWidgetTreeEditFixture::StaticClass()->SetMetaData(TEXT("IsBlueprintBase"), TEXT("false")); }
	};

	/** A disposable, unsaved Widget Blueprint with a vertical box root. The destructor discards it. */
	struct FFixture
	{
		UPackage* Package = nullptr;
		UWidgetBlueprint* BP = nullptr;
		UVerticalBox* Root = nullptr;
		FString Asset;

		explicit FFixture(UClass* ParentClass = UUserWidget::StaticClass(), TSubclassOf<UWidget> RootClass = UVerticalBox::StaticClass())
		{
			const FString Name = TEXT("WBP_TreeEdit_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
			Package = CreatePackage(*(TEXT("/Game/Tests/") + Name));
			BP = UWidgetBlueprintEditorSubsystem::CreateWidgetBlueprint(Package, *Name, BPTYPE_Normal, ParentClass, RootClass, TEXT("WidgetTreeEditTest"), false);
			if (BP == nullptr) return;
			Root = Cast<UVerticalBox>(BP->WidgetTree->RootWidget);
			Asset = BP->GetPathName();
			if (BP->UbergraphPages.IsEmpty())
				FBlueprintEditorUtils::AddUbergraphPage(BP, FBlueprintEditorUtils::CreateNewGraph(BP, TEXT("EventGraph"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass()));
		}
		FFixture(const FFixture&) = delete;
		FFixture& operator=(const FFixture&) = delete;
		~FFixture()
		{
			if (BP != nullptr)
			{
				BP->ClearFlags(RF_Public | RF_Standalone);
				BP->MarkAsGarbage();
			}
			Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
			Package->MarkAsGarbage();
		}

		template <typename WidgetT>
		WidgetT* Place(const TCHAR* Name, bool bVariable, UClass* Class = WidgetT::StaticClass())
		{
			WidgetT* Widget = Cast<WidgetT>(BP->WidgetTree->ConstructWidget<UWidget>(Class, Name));
			Widget->bIsVariable = bVariable;
			BP->WidgetVariableNameToGuidMap.Add(Widget->GetFName(), FGuid::NewGuid());
			Root->AddChildToVerticalBox(Widget);
			return Widget;
		}

		UWidget* Find(const TCHAR* Name) const { return BP->WidgetTree->FindWidget(FName(Name)); }
		void Compile() { FKismetEditorUtilities::CompileBlueprint(BP); }
		bool IsCompiled() const { return BP->Status == BS_UpToDate || BP->Status == BS_UpToDateWithWarnings; }

		/** Undoes the latest step with the tool, not with the editor. */
		FString Undo() const
		{
			const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPAssetUndo(Asset);
			FString Confirm;
			return Preview.Split(TEXT("Confirm="), nullptr, &Confirm) ? UTurboMCPEditToolset::EditTurboMCPAssetUndo(Asset, Confirm) : Preview;
		}
	};

	/** Adds a call of a function of a widget, with the widget in the node itself. */
	UK2Node_CallFunctionOnMember* AddMemberCall(UWidgetBlueprint* BP, FName Widget, UFunction* Function)
	{
		UEdGraph* Graph = BP->UbergraphPages[0];
		UK2Node_CallFunctionOnMember* Node = NewObject<UK2Node_CallFunctionOnMember>(Graph, NAME_None, RF_Transactional);
		Node->MemberVariableToCallOn.SetSelfMember(Widget);
		Node->SetFromFunction(Function);
		Graph->AddNode(Node, false, false);
		Node->CreateNewGuid();
		Node->AllocateDefaultPins();
		return Node;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetTreeEditRenameTest,
	"TurboMCP.WidgetTreeEdit.RenameAnimation", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPWidgetTreeEditRenameTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetTreeEditTest;
	FFixture Fixture;
	if (!TestNotNull(TEXT("Widget fixture"), Fixture.BP)) return false;
	UTextBlock* Title = Fixture.Place<UTextBlock>(TEXT("Title"), true);
	UWidgetAnimation* Animation = NewObject<UWidgetAnimation>(Fixture.BP, TEXT("Intro"));
	Animation->MovieScene = NewObject<UMovieScene>(Animation, TEXT("Intro"));
	// The engine loop stops at a slot binding, so the slot binding comes first.
	for (UObject* Animated : {static_cast<UObject*>(Title->Slot.Get()), static_cast<UObject*>(Title)})
	{
		FWidgetAnimationBinding& Binding = Animation->AnimationBindings.AddDefaulted_GetRef();
		Binding.WidgetName = Title->GetFName();
		Binding.SlotWidgetName = Animated == Title ? NAME_None : Animated->GetFName();
		Binding.AnimationGuid = Animation->MovieScene->AddPossessable(Animated->GetName(), Animated->GetClass());
		Binding.bIsRootWidget = false;
	}
	Fixture.BP->Animations.Add(Animation);
	Fixture.BP->WidgetVariableNameToGuidMap.Add(Animation->GetFName(), FGuid::NewGuid());
	Fixture.Compile();
	auto CheckNames = [&](const TCHAR* When, const TCHAR* Name)
	{
		TestNotNull(FString::Printf(TEXT("%s: the tree has %s"), When, Name), Fixture.Find(Name));
		TestEqual(FString::Printf(TEXT("%s: the slot binding"), When), Animation->AnimationBindings[0].WidgetName, FName(Name));
		TestEqual(FString::Printf(TEXT("%s: the widget binding"), When), Animation->AnimationBindings[1].WidgetName, FName(Name));
		const FMovieScenePossessable* Possessable = Animation->MovieScene->FindPossessable(Animation->AnimationBindings[1].AnimationGuid);
		TestEqual(FString::Printf(TEXT("%s: the track name"), When), Possessable ? Possessable->GetName() : FString(), FString(Name));
	};
	CheckNames(TEXT("Before"), TEXT("Title"));
	const FString Renamed = UTurboMCPEditToolset::EditTurboMCPWidgetRename(Fixture.Asset, TEXT("Title"), TEXT("Heading"));
	TestTrue(TEXT("Rename succeeds: ") + Renamed, Renamed.StartsWith(TEXT("edited:")));
	CheckNames(TEXT("After the rename"), TEXT("Heading"));
	Fixture.Compile();
	TestTrue(TEXT("The renamed animation compiles"), Fixture.IsCompiled());
	const FString Undone = Fixture.Undo();
	TestTrue(TEXT("The asset undo accepts the rename: ") + Undone, Undone.StartsWith(TEXT("changed:")));
	CheckNames(TEXT("After the undo"), TEXT("Title"));
	return !HasAnyErrors();
}
#endif
