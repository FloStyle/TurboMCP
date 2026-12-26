// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPNameLength.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Animation/WidgetAnimation.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/ComboBoxString.h"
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetTreeEditLoadTest,
	"TurboMCP.WidgetTreeEdit.ScanLoadsCompiled", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPWidgetTreeEditLoadTest::RunTest(const FString& Parameters)
{
	// A scan tool loads the asset for the whole session. The next play session uses that object.
	// So the load must compile the asset: a scan must never pass LOAD_DisableCompileOnLoad.
	for (const bool bInventory : {true, false})
	{
		const FString Case = bInventory ? TEXT("inventory: ") : TEXT("node search: ");
		const FString Name = TEXT("WBP_ScanLoad_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
		const FString Folder = TEXT("/Game/Tests/") + Name;
		const FString PackagePath = Folder / Name;
		const FString ObjectPath = PackagePath + TEXT(".") + Name;
		const FString Filename = FPackageName::LongPackageNameToFilename(PackagePath, FPackageName::GetAssetPackageExtension());
		{
			UPackage* Package = CreatePackage(*PackagePath);
			UWidgetBlueprint* BP = UWidgetBlueprintEditorSubsystem::CreateWidgetBlueprint(Package, *Name, BPTYPE_Normal, UUserWidget::StaticClass(),
				UVerticalBox::StaticClass(), TEXT("WidgetTreeEditTest"), false);
			if (!TestNotNull(Case + TEXT("widget fixture"), BP)) return false;
			UEdGraph* Function = FBlueprintEditorUtils::CreateNewGraph(BP, TEXT("ScanLoadFunction"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
			FBlueprintEditorUtils::AddFunctionGraph<UClass>(BP, Function, true, nullptr);
			FKismetEditorUtilities::CompileBlueprint(BP);
			FAssetRegistryModule::AssetCreated(BP);
			FSavePackageArgs Args;
			Args.TopLevelFlags = RF_Public | RF_Standalone;
			Args.SaveFlags = SAVE_NoError;
			if (!TestTrue(Case + TEXT("fixture saved"), UPackage::SavePackage(Package, BP, *Filename, Args))) return false;
			UPackageTools::FUnloadPackageParams Unload({Package});
			Unload.bUnloadDirtyPackages = true;
			Unload.bResetTransBuffer = true; // This test runs only in the disposable editor of the runner.
			if (!TestTrue(Case + TEXT("fixture unloads"), UPackageTools::UnloadPackages(Unload))) return false;
			// The scans skip an asset without dependency data. The registry reads this data from the saved file.
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get().ScanModifiedAssetFiles({Filename});
		}
		ON_SCOPE_EXIT
		{
			if (UWidgetBlueprint* Loaded = FindObject<UWidgetBlueprint>(nullptr, *ObjectPath))
			{
				UPackageTools::FUnloadPackageParams Unload({Loaded->GetPackage()});
				Unload.bUnloadDirtyPackages = true;
				Unload.bResetTransBuffer = true;
				UPackageTools::UnloadPackages(Unload);
			}
			IFileManager::Get().Delete(*Filename, false, true);
			IFileManager::Get().DeleteDirectory(*FPaths::GetPath(Filename));
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get().ScanModifiedAssetFiles({Filename});
		};
		TestNull(Case + TEXT("the asset is not loaded before the scan"), FindObject<UWidgetBlueprint>(nullptr, *ObjectPath));
		const FString Answer = bInventory
			? UTurboMCPReadToolset::ReadTurboMCPWidgetInventory(TEXT("{\"class\":\"/Script/UMG.VerticalBox\"}"), Folder)
			: UTurboMCPReadToolset::ReadTurboMCPNodeFind(Folder, TEXT("ScanLoadFunction"), TEXT(""));
		const UWidgetBlueprint* Loaded = FindObject<UWidgetBlueprint>(nullptr, *ObjectPath);
		if (!TestNotNull(Case + TEXT("the scan loaded the asset: ") + Answer, Loaded)) return false;
		TestTrue(Case + TEXT("the scan gives a result for the asset"), Answer.Contains(Name));
		TestTrue(Case + TEXT("the loaded asset is compiled"), Loaded->Status == BS_UpToDate || Loaded->Status == BS_UpToDateWithWarnings);
		const UFunction* Function = Loaded->GeneratedClass ? Loaded->GeneratedClass->FindFunctionByName(TEXT("ScanLoadFunction")) : nullptr;
		TestTrue(Case + TEXT("the function has bytecode, so it runs in the next play session"), Function != nullptr && Function->Script.Num() > 0);
	}
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetTreeEditStyleTest,
	"TurboMCP.WidgetTreeEdit.StyleChildren", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPWidgetTreeEditStyleTest::RunTest(const FString& Parameters)
{
	// CommonUI is enabled in TestProject. It is not a dependency of the plugin.
	FModuleManager::Get().LoadModule(TEXT("CommonUI"));
	UClass* StyleClass = LoadClass<UObject>(nullptr, TEXT("/Script/CommonUI.CommonButtonStyle"));
	if (!TestNotNull(TEXT("Style class"), StyleClass)) return false;
	UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/StyleChildren_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	ON_SCOPE_EXIT
	{
		Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
	};
	auto MakeStyle = [&](UClass* Parent, const TCHAR* Name)
	{
		UBlueprint* Style = FKismetEditorUtilities::CreateBlueprint(Parent, Package, Name, BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("StyleChildrenTest"));
		FKismetEditorUtilities::CompileBlueprint(Style);
		return Style;
	};
	UBlueprint* Base = MakeStyle(StyleClass, TEXT("BS_Base"));
	FEdGraphPinType StringType;
	StringType.PinCategory = UEdGraphSchema_K2::PC_String;
	FBlueprintEditorUtils::AddMemberVariable(Base, TEXT("Label"), StringType, TEXT("Regular"));
	FKismetEditorUtilities::CompileBlueprint(Base);
	UBlueprint* Child = MakeStyle(Base->GeneratedClass, TEXT("BS_Child"));
	UBlueprint* Grandchild = MakeStyle(Child->GeneratedClass, TEXT("BS_Grandchild"));
	UBlueprint* Own = MakeStyle(Base->GeneratedClass, TEXT("BS_Own"));
	auto Edit = [&](UBlueprint* Style, const TCHAR* Property, const TCHAR* Value)
	{
		const FString Answer = UTurboMCPEditToolset::EditTurboMCPCommonButtonStyle(Style->GetPathName(), Property, Value);
		TestTrue(Style->GetName() + TEXT(" edit accepted: ") + Answer, Answer.StartsWith(TEXT("edited:")));
		return Answer;
	};
	auto Has = [&](UBlueprint* Style, const TCHAR* Property, const TCHAR* Text)
	{
		return UTurboMCPReadToolset::ReadTurboMCPCommonButtonStyle(Style->GetPathName(), Property).Contains(Text);
	};

	// A change of letter case only is a change.
	Edit(Base, TEXT("Label"), TEXT("REGULAR"));
	TestTrue(TEXT("The style has the new letter case"), UTurboMCPReadToolset::ReadTurboMCPCommonButtonStyle(Base->GetPathName(), TEXT("Label")).Contains(TEXT("value: REGULAR"), ESearchCase::CaseSensitive));
	GEditor->UndoTransaction();
	TestTrue(TEXT("One undo restores the letter case of a string"), UTurboMCPReadToolset::ReadTurboMCPCommonButtonStyle(Base->GetPathName(), TEXT("Label")).Contains(TEXT("value: Regular"), ESearchCase::CaseSensitive));
	Edit(Base, TEXT("Label"), TEXT("REGULAR"));
	TestTrue(TEXT("The same style value is unchanged"), UTurboMCPEditToolset::EditTurboMCPCommonButtonStyle(Base->GetPathName(), TEXT("Label"), TEXT("REGULAR")).StartsWith(TEXT("unchanged:")));

	Edit(Own, TEXT("ButtonPadding"), TEXT("(Left=3,Top=3,Right=3,Bottom=3)"));
	const FString Answer = Edit(Base, TEXT("ButtonPadding"), TEXT("(Left=12,Top=8,Right=12,Bottom=8)"));
	TestTrue(TEXT("The base has the new value"), Has(Base, TEXT("ButtonPadding"), TEXT("Left=12")));
	TestTrue(TEXT("A loaded child has the new value"), Has(Child, TEXT("ButtonPadding"), TEXT("Left=12")));
	TestTrue(TEXT("A loaded grandchild has the new value"), Has(Grandchild, TEXT("ButtonPadding"), TEXT("Left=12")));
	TestTrue(TEXT("A child keeps its own value"), Has(Own, TEXT("ButtonPadding"), TEXT("Left=3")));
	TestTrue(TEXT("The answer gives the count: ") + Answer, Answer.Contains(TEXT("loaded child styles that inherit this value: 2")));
	GEditor->UndoTransaction();
	TestFalse(TEXT("One undo restores the base"), Has(Base, TEXT("ButtonPadding"), TEXT("Left=12")));
	TestFalse(TEXT("One undo restores the child"), Has(Child, TEXT("ButtonPadding"), TEXT("Left=12")));
	TestFalse(TEXT("One undo restores the grandchild"), Has(Grandchild, TEXT("ButtonPadding"), TEXT("Left=12")));

	// The child overrides one field of the brush. It must keep that field and receive the other field.
	Edit(Own, TEXT("NormalHovered.ImageSize.X"), TEXT("77"));
	Edit(Base, TEXT("NormalHovered.TintColor.SpecifiedColor"), TEXT("(R=0.2,G=0.4,B=0.8,A=1)"));
	TestTrue(TEXT("The child receives the inherited field of a changed struct"), Has(Own, TEXT("NormalHovered.TintColor.SpecifiedColor"), TEXT("B=0.800000")));
	TestTrue(TEXT("The child keeps its own field of that struct"), Has(Own, TEXT("NormalHovered.ImageSize.X"), TEXT("value: 77")));
	TestFalse(TEXT("The own field does not reach the base"), Has(Base, TEXT("NormalHovered.ImageSize.X"), TEXT("value: 77")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetTreeEditStyleTextTest,
	"TurboMCP.WidgetTreeEdit.StyleText", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPWidgetTreeEditStyleTextTest::RunTest(const FString& Parameters)
{
	FModuleManager::Get().LoadModule(TEXT("CommonUI"));
	UClass* StyleClass = LoadClass<UObject>(nullptr, TEXT("/Script/CommonUI.CommonButtonStyle"));
	if (!TestNotNull(TEXT("Style class"), StyleClass)) return false;
	UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/StyleText_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	ON_SCOPE_EXIT
	{
		Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
	};
	UBlueprint* Style = FKismetEditorUtilities::CreateBlueprint(StyleClass, Package, TEXT("BS_Text"), BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("StyleTextTest"));
	FEdGraphPinType PinType;
	PinType.PinCategory = UEdGraphSchema_K2::PC_String;
	FBlueprintEditorUtils::AddMemberVariable(Style, TEXT("Label"), PinType, TEXT("Regular"));
	PinType.PinCategory = UEdGraphSchema_K2::PC_Name;
	FBlueprintEditorUtils::AddMemberVariable(Style, TEXT("Kind"), PinType, TEXT("Plain"));
	FKismetEditorUtilities::CompileBlueprint(Style);
	const FString Asset = Style->GetPathName();
	auto Edit = [&Asset](const TCHAR* Property, const FString& Value) { return UTurboMCPEditToolset::EditTurboMCPCommonButtonStyle(Asset, Property, Value); };
	auto Value = [&Asset](const TCHAR* Property)
	{
		FString Text;
		UTurboMCPReadToolset::ReadTurboMCPCommonButtonStyle(Asset, Property).Split(TEXT("\nvalue: "), nullptr, &Text);
		return Text;
	};

	// The engine importer gives no message for these members, and the other members get their values.
	const FString Before = Value(TEXT("ButtonPadding"));
	for (const TCHAR* Bad : {TEXT("(Lef=5,Top=6)"), TEXT("(Left=wide,Top=6)"), TEXT("(Left=,Top=6)")})
	{
		const FString Answer = Edit(TEXT("ButtonPadding"), Bad);
		TestTrue(FString::Printf(TEXT("%s is refused: %s"), Bad, *Answer), Answer.StartsWith(TEXT("error:")) && Answer.Contains(TEXT("Nothing changed.")));
	}
	TestTrue(TEXT("The answer names the unknown member"), Edit(TEXT("ButtonPadding"), TEXT("(Lef=5)")).Contains(TEXT("no field Lef")));
	TestEqual(TEXT("A refusal keeps the value"), Value(TEXT("ButtonPadding")), Before);
	TestTrue(TEXT("A partial value is accepted"), Edit(TEXT("ButtonPadding"), TEXT("(Left=5)")).StartsWith(TEXT("edited:")));

	const FString Upper = Edit(TEXT("Label"), TEXT("REGULAR"));
	TestTrue(TEXT("A change of letter case only is a change: ") + Upper, Upper.StartsWith(TEXT("edited:")));
	TestTrue(TEXT("The style has the new letter case"), Value(TEXT("Label")).StartsWith(TEXT("REGULAR"), ESearchCase::CaseSensitive));
	TestTrue(TEXT("The same value is unchanged"), Edit(TEXT("Label"), TEXT("REGULAR")).StartsWith(TEXT("unchanged:")));

	// The engine stops the editor for a name of 1024 characters or more.
	const FString Long = Edit(TEXT("Kind"), FString::ChrN(1100, TEXT('a')));
	TestTrue(TEXT("A long name is refused: ") + Long.Left(400), Long.StartsWith(TEXT("error:")) && Long.Contains(TEXT("a name or a path has at most")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetTreeEditBindWidgetTest,
	"TurboMCP.WidgetTreeEdit.BindWidgetName", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPWidgetTreeEditBindWidgetTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetTreeEditTest;
	const FBlueprintableFixture Blueprintable;
	const FString Text = TEXT("/Script/UMG.TextBlock");
	{
		FFixture Fixture(UTurboMCPWidgetTreeEditFixture::StaticClass());
		if (!TestNotNull(TEXT("Widget fixture"), Fixture.BP)) return false;
		const FString Root = Fixture.Root->GetName();
		const FString Wrong = UTurboMCPEditToolset::EditTurboMCPWidgetAdd(Fixture.Asset, Root, TEXT("/Script/UMG.Button"), TEXT("Title"));
		TestTrue(TEXT("A wrong class is refused with the needed class: ") + Wrong, Wrong.StartsWith(TEXT("unchanged:")) && Wrong.Contains(Text));
		TestNull(TEXT("The refusal adds nothing"), Fixture.Find(TEXT("Title")));
		const FString Member = UTurboMCPEditToolset::EditTurboMCPWidgetAdd(Fixture.Asset, Root, Text, TEXT("Required"));
		TestTrue(TEXT("Another member name is still refused: ") + Member, Member.StartsWith(TEXT("error: Name conflicts")));
		const FString Added = UTurboMCPEditToolset::EditTurboMCPWidgetAdd(Fixture.Asset, Root, Text, TEXT("Title"));
		TestTrue(TEXT("The BindWidget name is accepted: ") + Added, Added.StartsWith(TEXT("edited:")));
		Fixture.Compile();
		TestTrue(TEXT("The bound widget compiles"), Fixture.IsCompiled());
	}
	FFixture Fixture(UTurboMCPWidgetTreeEditFixture::StaticClass());
	if (!TestNotNull(TEXT("Rename fixture"), Fixture.BP)) return false;
	Fixture.Place<UTextBlock>(TEXT("Label"), true);
	Fixture.Place<UButton>(TEXT("Buy"), true);
	const FString Wrong = UTurboMCPEditToolset::EditTurboMCPWidgetRename(Fixture.Asset, TEXT("Buy"), TEXT("Title"));
	TestTrue(TEXT("A rename of a wrong class is refused with the needed class: ") + Wrong, Wrong.StartsWith(TEXT("unchanged:")) && Wrong.Contains(Text));
	const FString Renamed = UTurboMCPEditToolset::EditTurboMCPWidgetRename(Fixture.Asset, TEXT("Label"), TEXT("Title"));
	TestTrue(TEXT("A rename to the BindWidget name is accepted: ") + Renamed, Renamed.StartsWith(TEXT("edited:")));
	TestNotNull(TEXT("The tree has the new name"), Fixture.Find(TEXT("Title")));
	Fixture.Compile();
	TestTrue(TEXT("The renamed widget compiles"), Fixture.IsCompiled());
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetTreeEditAddAgainTest,
	"TurboMCP.WidgetTreeEdit.AddAfterUndo", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPWidgetTreeEditAddAgainTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetTreeEditTest;
	FFixture Fixture;
	if (!TestNotNull(TEXT("Widget fixture"), Fixture.BP)) return false;
	Fixture.Place<UTextBlock>(TEXT("Label"), true);
	Fixture.Compile();
	const FString Text = TEXT("/Script/UMG.TextBlock");
	auto Add = [&](const TCHAR* Class) { return UTurboMCPEditToolset::EditTurboMCPWidgetAdd(Fixture.Asset, Fixture.Root->GetName(), Class, TEXT("Title")); };
	auto AddAndUndo = [&]()
	{
		const FString Added = Add(*Text);
		TestTrue(TEXT("The add succeeds: ") + Added, Added.StartsWith(TEXT("edited:")));
		const FString Undone = Fixture.Undo();
		TestTrue(TEXT("The undo succeeds: ") + Undone, Undone.StartsWith(TEXT("changed:")) && Fixture.Find(TEXT("Title")) == nullptr);
	};
	AddAndUndo();
	const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPWidgetAdd(Fixture.Asset, Fixture.Root->GetName(), Text, TEXT("Title"));
	TestTrue(TEXT("The preview reports a free name: ") + Preview, Preview.StartsWith(TEXT("preview:")));
	const FString Again = Add(TEXT("/Script/UMG.Button"));
	TestTrue(TEXT("The second add succeeds: ") + Again, Again.StartsWith(TEXT("edited:")));
	TestTrue(TEXT("The second add has its own class"), Cast<UButton>(Fixture.Find(TEXT("Title"))) != nullptr);
	TestTrue(TEXT("The name is used now"), Add(*Text).StartsWith(TEXT("error: Name conflicts")));
	const FString Undone = Fixture.Undo();
	TestTrue(TEXT("The second add is undone: ") + Undone, Undone.StartsWith(TEXT("changed:")));
	// A rename onto the name of the detached object is a fatal engine error without the release of the name.
	const FString Renamed = UTurboMCPEditToolset::EditTurboMCPWidgetRename(Fixture.Asset, TEXT("Label"), TEXT("Title"));
	TestTrue(TEXT("The rename to the free name succeeds: ") + Renamed, Renamed.StartsWith(TEXT("edited:")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetTreeEditRemoveTest,
	"TurboMCP.WidgetTreeEdit.Remove", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPWidgetTreeEditRemoveTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetTreeEditTest;
	const FBlueprintableFixture Blueprintable;
	FFixture Fixture(UTurboMCPWidgetTreeEditFixture::StaticClass());
	if (!TestNotNull(TEXT("Widget fixture"), Fixture.BP)) return false;
	Fixture.Place<UTextBlock>(TEXT("Title"), true);
	Fixture.Place<UTextBlock>(TEXT("Source"), true);
	Fixture.Place<UTextBlock>(TEXT("Called"), true);
	UBorder* Box = Fixture.Place<UBorder>(TEXT("Box"), true);
	UTextBlock* Inner = Fixture.BP->WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("Inner"));
	Fixture.BP->WidgetVariableNameToGuidMap.Add(Inner->GetFName(), FGuid::NewGuid());
	Box->AddChild(Inner);
	Fixture.Compile();
	if (!TestTrue(TEXT("The fixture compiles"), Fixture.IsCompiled())) return false;

	auto Refuses = [&](const TCHAR* Widget, const TCHAR* Reason)
	{
		const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPWidgetRemove(Fixture.Asset, Widget);
		TestTrue(FString::Printf(TEXT("The removal of %s is refused: %s"), Widget, *Preview), Preview.StartsWith(TEXT("unchanged:")) && Preview.Contains(Reason));
	};
	Refuses(TEXT("Title"), TEXT("required BindWidget property Title"));

	FDelegateEditorBinding& Binding = Fixture.BP->Bindings.AddDefaulted_GetRef();
	Binding.ObjectName = TEXT("Title");
	Binding.PropertyName = TEXT("Text");
	Binding.Kind = EBindingKind::Property;
	Binding.SourcePath = FEditorPropertyPath({Fixture.BP->SkeletonGeneratedClass->FindPropertyByName(TEXT("Source")),
		UTextBlock::StaticClass()->FindPropertyByName(TEXT("Text"))});
	Refuses(TEXT("Source"), TEXT("designer binding of Title.Text reads Source"));
	Fixture.BP->Bindings.Reset();

	AddMemberCall(Fixture.BP, TEXT("Called"), UTextBlock::StaticClass()->FindFunctionByName(TEXT("SetText")));
	Refuses(TEXT("Called"), TEXT("references this subtree"));

	UUserWidget* Defaults = Fixture.BP->GeneratedClass->GetDefaultObject<UUserWidget>();
	Defaults->SetDesiredFocusWidget(FName(TEXT("Inner")));
	const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPWidgetRemove(Fixture.Asset, TEXT("Box"));
	TestTrue(TEXT("The preview reports the desired focus: ") + Preview, Preview.StartsWith(TEXT("preview:")) && Preview.Contains(TEXT("desired focus: Inner")));
	const FString Removed = UTurboMCPEditToolset::EditTurboMCPWidgetRemove(Fixture.Asset, TEXT("Box"));
	TestTrue(TEXT("The removal succeeds: ") + Removed, Removed.StartsWith(TEXT("edited:")));
	TestTrue(TEXT("The subtree is gone"), Fixture.Find(TEXT("Box")) == nullptr && Fixture.Find(TEXT("Inner")) == nullptr);
	const FString Undone = Fixture.Undo();
	TestTrue(TEXT("The asset undo accepts the removal: ") + Undone, Undone.StartsWith(TEXT("changed:")));
	TestTrue(TEXT("The undo restores the subtree"), Fixture.Find(TEXT("Box")) == Box && Fixture.Find(TEXT("Inner")) == Inner && Inner->GetParent() == Box);
	TestEqual(TEXT("The undo restores the desired focus"),
		Fixture.BP->GeneratedClass->GetDefaultObject<UUserWidget>()->GetDesiredFocusWidgetName(), FName(TEXT("Inner")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetTreeEditFlagsTest,
	"TurboMCP.WidgetTreeEdit.FlagsAndBindings", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPWidgetTreeEditFlagsTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetTreeEditTest;
	FFixture Fixture;
	if (!TestNotNull(TEXT("Widget fixture"), Fixture.BP)) return false;
	UTextBlock* First = Fixture.Place<UTextBlock>(TEXT("First"), false);
	UTextBlock* Second = Fixture.Place<UTextBlock>(TEXT("Second"), false);
	UButton* Buy = Fixture.Place<UButton>(TEXT("Buy"), true);
	FDelegateEditorBinding& Missing = Fixture.BP->Bindings.AddDefaulted_GetRef();
	Missing.ObjectName = TEXT("Gone");
	Missing.PropertyName = TEXT("Text");
	FDelegateEditorBinding& Unbindable = Fixture.BP->Bindings.AddDefaulted_GetRef();
	Unbindable.ObjectName = TEXT("First");
	Unbindable.PropertyName = TEXT("NotADelegate");
	auto EditFlags = [&](const TCHAR* Widgets, bool bVariable) { return UTurboMCPEditToolset::EditTurboMCPWidgetsAsVars(Fixture.Asset, Widgets, bVariable); };
	auto EditBindings = [&]() { return UTurboMCPEditToolset::EditTurboMCPWidgetRetarget(Fixture.Asset); };
	auto CheckRefused = [&](const TCHAR* When)
	{
		const FString Flags = EditFlags(TEXT("First,Second"), true);
		TestTrue(FString::Printf(TEXT("%s, the flag edit is refused: %s"), When, *Flags), Flags.StartsWith(TEXT("unchanged:")) && !First->bIsVariable);
		const FString Bindings = EditBindings();
		TestTrue(FString::Printf(TEXT("%s, the binding edit is refused: %s"), When, *Bindings), Bindings.StartsWith(TEXT("unchanged:")) && Fixture.BP->Bindings.Num() == 2);
	};
	{
		// A queued play request counts as a play session. The cancel below runs before the editor starts it.
		GEditor->RequestPlaySession(FRequestPlaySessionParams());
		TestTrue(TEXT("A play session is in progress"), GEditor->IsPlaySessionInProgress());
		CheckRefused(TEXT("During play"));
		GEditor->CancelRequestPlaySession();
		TestFalse(TEXT("The play request is cancelled"), GEditor->IsPlaySessionInProgress());
	}
	{
		FScopedTransaction Foreign(NSLOCTEXT("TurboMCPTest", "Foreign", "Edit of another tool"));
		CheckRefused(TEXT("In a foreign transaction"));
		Foreign.Cancel();
	}

	int32 Changes = 0;
	const FDelegateHandle Handle = Fixture.BP->OnChanged().AddLambda([&Changes](UBlueprint*) { ++Changes; });
	const FString Set = EditFlags(TEXT("First,Second"), true);
	Fixture.BP->OnChanged().Remove(Handle);
	TestTrue(TEXT("The flag edit succeeds: ") + Set, Set.StartsWith(TEXT("changed:")) && First->bIsVariable && Second->bIsVariable);
	TestEqual(TEXT("Two flags cause one Blueprint change"), Changes, 1);
	TestNotNull(TEXT("The skeleton has the new variable"), Fixture.BP->SkeletonGeneratedClass->FindPropertyByName(TEXT("Second")));
	FString Undone = Fixture.Undo();
	TestTrue(TEXT("The asset undo accepts the flag edit: ") + Undone, Undone.StartsWith(TEXT("changed:")));
	TestTrue(TEXT("One undo restores both flags"), !First->bIsVariable && !Second->bIsVariable);

	Fixture.BP->Status = BS_UpToDate;
	const FString Removed = EditBindings();
	TestTrue(TEXT("The binding edit succeeds: ") + Removed, Removed.StartsWith(TEXT("changed:")) && Fixture.BP->Bindings.IsEmpty());
	TestTrue(TEXT("A missing widget has its own reason"), Removed.Contains(TEXT("Gone.Text, because the widget does not exist")));
	TestTrue(TEXT("A missing delegate has its own reason"), Removed.Contains(TEXT("First.NotADelegate, because the widget's current class")));
	TestTrue(TEXT("The Blueprint needs a compile"), Fixture.BP->Status == BS_Dirty);
	Undone = Fixture.Undo();
	TestTrue(TEXT("The asset undo accepts the binding edit: ") + Undone, Undone.StartsWith(TEXT("changed:")));
	TestEqual(TEXT("One undo restores the bindings"), Fixture.BP->Bindings.Num(), 2);

	Fixture.BP->Bindings.Reset();
	Fixture.Compile();
	const FString Event = UTurboMCPEditToolset::EditTurboMCPWidgetEvent(Fixture.Asset, Fixture.BP->UbergraphPages[0]->GetName(), TEXT("Buy"), TEXT("OnClicked"));
	TestTrue(TEXT("Bound event fixture: ") + Event, Event.StartsWith(TEXT("changed")));
	const FString Off = EditFlags(TEXT("Buy"), false);
	TestTrue(TEXT("A widget with a designer event keeps its variable: ") + Off, Off.StartsWith(TEXT("unchanged:")) && Buy->bIsVariable);
	TestTrue(TEXT("The refusal names the event"), Off.Contains(TEXT("designer event OnClicked")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetTreeEditNoClearTest,
	"TurboMCP.WidgetTreeEdit.NoClear", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPWidgetTreeEditNoClearTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetTreeEditTest;
	const FBlueprintableFixture Blueprintable;
	FFixture Source(UTurboMCPWidgetTreeEditFixture::StaticClass());
	FFixture Fixture;
	if (!TestNotNull(TEXT("Source fixture"), Source.BP) || !TestNotNull(TEXT("Widget fixture"), Fixture.BP)) return false;
	Source.Place<UTextBlock>(TEXT("Title"), true);
	Source.Compile();
	UTurboMCPWidgetTreeEditFixture* Card = Fixture.Place<UTurboMCPWidgetTreeEditFixture>(TEXT("Card"), true, Source.BP->GeneratedClass);
	if (!TestNotNull(TEXT("Placed widget"), Card)) return false;
	UObject* Value = Source.BP;
	Card->Required = Value;
	const FString Cleared = UTurboMCPEditToolset::EditTurboMCPWidgetProperty(Fixture.Asset, TEXT("Card"), TEXT("widget"), TEXT("Required"), TEXT("None"));
	TestTrue(TEXT("The clear is refused: ") + Cleared, Cleared.Contains(TEXT("cannot be cleared")));
	TestTrue(TEXT("The value stays"), Card->Required == Value);
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetTreeEditValueCaseTest,
	"TurboMCP.WidgetTreeEdit.ValueCase", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPWidgetTreeEditValueCaseTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetTreeEditTest;
	FFixture Fixture(UUserWidget::StaticClass(), UTurboMCPWidgetTreeEditPanel::StaticClass());
	if (!TestNotNull(TEXT("Widget fixture"), Fixture.BP) || !TestNotNull(TEXT("Panel fixture"), Fixture.Root)) return false;
	auto Add = [&Fixture](const TCHAR* Name, const TCHAR* Fields)
	{
		return UTurboMCPEditToolset::EditTurboMCPWidgetAdd(Fixture.Asset, Fixture.Root->GetName(), TEXT("/Script/UMG.TextBlock"), Name, Fields);
	};
	const FString Added = Add(TEXT("Title"), TEXT("{\"Label\":\"LOUD\"}"));
	TestTrue(TEXT("The slot keeps this value: ") + Added, Added.StartsWith(TEXT("edited:")));
	const FString Changed = Add(TEXT("Second"), TEXT("{\"Label\":\"Quiet\"}"));
	TestTrue(TEXT("The answer reports the other letter case: ") + Changed, Changed.StartsWith(TEXT("error:"))
		&& Changed.Contains(TEXT("Label requested Quiet, read back QUIET"), ESearchCase::CaseSensitive));
	TestNull(TEXT("The failed add leaves no widget"), Fixture.Find(TEXT("Second")));
	// A soft path is not a value field here, so these tools have no note about a missing asset.
	const FString Soft = Add(TEXT("Third"), TEXT("{\"Icon\":\"/Game/Typo.Typo\"}"));
	TestTrue(TEXT("A soft path is refused: ") + Soft, Soft.StartsWith(TEXT("error:")) && Soft.Contains(TEXT("Icon is not an editable value field")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetTreeEditLetterCaseTest,
	"TurboMCP.WidgetTreeEdit.LetterCase", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPWidgetTreeEditLetterCaseTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetTreeEditTest;
	FFixture Fixture;
	if (!TestNotNull(TEXT("Widget fixture"), Fixture.BP)) return false;
	UTextBlock* Title = Fixture.Place<UTextBlock>(TEXT("Title"), true);
	auto Typeface = [&]() { return Title->GetFont().TypefaceFontName.ToString(); };
	auto Set = [&](const TCHAR* Value)
	{
		return UTurboMCPEditToolset::EditTurboMCPWidgetProperty(Fixture.Asset, TEXT("Title"), TEXT("widget"), TEXT("Font.TypefaceFontName"), Value);
	};
	Set(TEXT("Regular"));
	TestTrue(TEXT("The first value is set"), Typeface().Equals(TEXT("Regular"), ESearchCase::CaseSensitive));
	// The undo cannot restore the letter case of a name, so the tool must not write it and must give the reason.
	const FString Upper = Set(TEXT("REGULAR"));
	TestTrue(TEXT("A new letter case of a name is not written: ") + Upper, Upper.StartsWith(TEXT("unchanged:")) && Upper.Contains(TEXT("Only the letter case differs")));
	TestTrue(TEXT("The name keeps its letter case"), Typeface().Equals(TEXT("Regular"), ESearchCase::CaseSensitive));
	const FString Same = Set(TEXT("Regular"));
	TestTrue(TEXT("The same value is unchanged: ") + Same, Same.StartsWith(TEXT("unchanged:")) && !Same.Contains(TEXT("letter case")));
	// An FName stops the editor when its text is longer than the engine limit.
	const FString Long = Set(*FString::ChrN(TurboMCPNameLength::MaxLength + 1, TEXT('a')));
	TestTrue(TEXT("A name that is too long is refused: ") + Long.Left(200), Long.Contains(TurboMCPNameLength::Limit()) && Typeface() == TEXT("Regular"));

	// The undo record holds the characters of a string, so a new letter case of a string is a change.
	Fixture.Place<UComboBoxString>(TEXT("Choice"), true);
	auto SetOption = [&](const TCHAR* Value)
	{
		return UTurboMCPEditToolset::EditTurboMCPWidgetProperty(Fixture.Asset, TEXT("Choice"), TEXT("widget"), TEXT("SelectedOption"), Value);
	};
	auto HasOption = [&](const TCHAR* Value)
	{
		return UTurboMCPReadToolset::ReadTurboMCPWidgetProperty(Fixture.Asset, TEXT("Choice"), TEXT("widget"), TEXT("SelectedOption")).Contains(FString(TEXT("value: ")) + Value, ESearchCase::CaseSensitive);
	};
	SetOption(TEXT("Regular"));
	const FString NewCase = SetOption(TEXT("REGULAR"));
	TestTrue(TEXT("A new letter case of a string is a change: ") + NewCase, NewCase.StartsWith(TEXT("edited:")) && HasOption(TEXT("REGULAR")));
	const FString Undone = Fixture.Undo();
	TestTrue(TEXT("One undo restores the letter case of a string: ") + Undone, HasOption(TEXT("Regular")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetTreeEditAbstractTest,
	"TurboMCP.WidgetTreeEdit.AbstractPreview", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPWidgetTreeEditAbstractTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetTreeEditTest;
	FFixture Fixture;
	if (!TestNotNull(TEXT("Widget fixture"), Fixture.BP)) return false;
	Fixture.BP->bGenerateAbstractClass = true;
	Fixture.Compile();
	// An engine ensure in this call is an error of this test.
	const FString Answer = UTurboMCPLookToolset::LookTurboMCPWidgetPreview(Fixture.Asset, TEXT(""), TEXT(""), TEXT("640x240"), TEXT("allow"));
	TestTrue(TEXT("The abstract widget is refused with the reason: ") + Answer, Answer.StartsWith(TEXT("error:")) && Answer.Contains(TEXT("is abstract")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetTreeEditNamedSlotTest,
	"TurboMCP.WidgetTreeEdit.InheritedNamedSlot", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPWidgetTreeEditNamedSlotTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetTreeEditTest;
	FFixture Parent;
	if (!TestNotNull(TEXT("Parent fixture"), Parent.BP)) return false;
	Parent.Place<UTextBlock>(TEXT("ParentLabel"), true);
	Parent.Place<UNamedSlot>(TEXT("Content"), true);
	Parent.Compile();
	FFixture Child(Parent.BP->GeneratedClass, nullptr);
	if (!TestNotNull(TEXT("Child fixture"), Child.BP)) return false;
	TestNull(TEXT("The child has no own root"), Child.BP->WidgetTree->RootWidget.Get());
	UTextBlock* Filled = Child.BP->WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("Filled"));
	Child.BP->WidgetTree->SetContentForSlot(TEXT("Content"), Filled);
	const FString Answer = UTurboMCPReadToolset::ReadTurboMCPWidgetTree(Child.Asset);
	TestTrue(TEXT("The read lists the slot content: ") + Answer, Answer.Contains(TEXT("(named-slot Content\n(widget Filled :class TextBlock :path Filled")));

	FFixture Host;
	if (!TestNotNull(TEXT("Host fixture"), Host.BP)) return false;
	// Only an initialized instance has the inner widgets, and the engine does not initialize one in an archetype
	// tree. A new tree has this flag until the first load (UWidgetBlueprint::PostLoad), so clear it as a load does.
	Host.BP->WidgetTree->ClearFlags(RF_ArchetypeObject);
	UUserWidget* Card = Host.BP->WidgetTree->ConstructWidget<UUserWidget>(Parent.BP->GeneratedClass.Get(), TEXT("Card"));
	if (!TestNotNull(TEXT("Placed user widget"), Card)) return false;
	Host.Root->AddChildToVerticalBox(Card);
	const FString Tree = UTurboMCPReadToolset::ReadTurboMCPWidgetTree(Host.Asset);
	const FString Owner = TEXT(" :owned-by ") + Parent.Package->GetName();
	TArray<FString> Lines;
	Tree.ParseIntoArrayLines(Lines);
	for (const FString& Line : Lines)
	{
		if (Line.Contains(TEXT("(widget Card "))) TestFalse(TEXT("The placed widget is editable here: ") + Line, Line.Contains(TEXT(":owned-by")));
		if (Line.Contains(TEXT("(widget ParentLabel "))) TestTrue(TEXT("The inner widget names its owner: ") + Line, Line.Contains(Owner));
	}
	TestTrue(TEXT("The read lists the inner widget: ") + Tree, Tree.Contains(TEXT("(widget ParentLabel ")));
	return !HasAnyErrors();
}
#endif
