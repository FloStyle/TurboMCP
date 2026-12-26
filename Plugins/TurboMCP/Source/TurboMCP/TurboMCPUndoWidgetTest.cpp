// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPUndoTestFixture.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "K2Node_FunctionEntry.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "UObject/UnrealType.h"
#include "WidgetBlueprint.h"
#include "WidgetBlueprintEditorSubsystem.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPUndoWidgetTest, "TurboMCP.Undo.Widgets",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPUndoWidgetTest::RunTest(const FString& Parameters)
{
	using FTools = UTurboMCPEditToolset;
	FTurboMCPUndoTestFixture Fixture(*this);
	auto NewWidget = [&](const TCHAR* Name)
	{
		UWidgetBlueprint* const Result = UWidgetBlueprintEditorSubsystem::CreateWidgetBlueprint(Fixture.NewPackage(Name), Name, BPTYPE_Normal,
			UUserWidget::StaticClass(), UCanvasPanel::StaticClass(), TEXT("TurboMCPUndoTest"), false);
		if (TestNotNull(Name, Result)) Fixture.Own(Result);
		return Result;
	};
	auto Place = [](UWidgetBlueprint* Blueprint, UPanelWidget* Parent, UClass* Class, const TCHAR* Name)
	{
		UWidget* const Widget = Blueprint->WidgetTree->ConstructWidget<UWidget>(Class, Name);
		Parent->AddChild(Widget);
		// The 5.9 widget compiler requires a variable GUID for every widget that an editor operation adds.
		Blueprint->OnVariableAdded(Widget->GetFName());
		return Widget;
	};

	UWidgetBlueprint* const Source = NewWidget(TEXT("WBP_UndoSource"));
	UWidgetBlueprint* const Target = NewWidget(TEXT("WBP_UndoTarget"));
	if (!Source || !Target) return false;
	UPanelWidget* const SourceRoot = Cast<UPanelWidget>(Source->WidgetTree->RootWidget);
	UPanelWidget* const TargetRoot = Cast<UPanelWidget>(Target->WidgetTree->RootWidget);
	if (!TestTrue(TEXT("The fixtures have panel roots"), SourceRoot && TargetRoot)) return false;
	UPanelWidget* const Panel = Cast<UPanelWidget>(Place(Source, SourceRoot, UVerticalBox::StaticClass(), TEXT("Panel")));
	Cast<UTextBlock>(Place(Source, Panel, UTextBlock::StaticClass(), TEXT("Title")))->SetText(INVTEXT("Title text"));
	Place(Source, Panel, UTextBlock::StaticClass(), TEXT("Body"));
	Place(Target, TargetRoot, UTextBlock::StaticClass(), TEXT("Label"));
	const FEdGraphPinType Integer = FTurboMCPUndoTestFixture::Type(UEdGraphSchema_K2::PC_Int);
	FBlueprintEditorUtils::AddMemberVariable(Target, TEXT("Count"), Integer, TEXT("1"));
	FBlueprintEditorUtils::AddMemberVariable(Target, TEXT("Limit"), Integer, TEXT("2"));
	FKismetEditorUtilities::CompileBlueprint(Source);
	FKismetEditorUtilities::CompileBlueprint(Target);
	if (!TestTrue(TEXT("The fixtures compile"), Source->Status != BS_Error && Target->Status != BS_Error)) return false;

	const FString From = Source->GetPathName(), To = Target->GetPathName();
	const FTurboMCPUndoTestFixture::FCapture Both = FTurboMCPUndoTestFixture::SourceOf({Source, Target});
	Fixture.Prove(TEXT("WidgetProperty widget"), Both, [&] { return FTools::EditTurboMCPWidgetProperty(To, TEXT("Label"), TEXT("widget"), TEXT("Visibility"), TEXT("Hidden")); }, To);
	Fixture.Prove(TEXT("WidgetProperty slot"), Both, [&] { return FTools::EditTurboMCPWidgetProperty(To, TEXT("Label"), TEXT("slot"), TEXT("LayoutData"),
		TEXT("(Offsets=(Left=10,Top=20,Right=300,Bottom=40),Anchors=(Minimum=(X=0,Y=0),Maximum=(X=0,Y=0)),Alignment=(X=0,Y=0))")); }, To);
	Fixture.Prove(TEXT("PropertyValues widget"), Both, [&] { return FTools::EditTurboMCPPropertyValues(To, TEXT("Label"), {TEXT("RenderOpacity=0.5"), TEXT("Text=INVTEXT(\"New text\")")}); }, To);

	const FTurboMCPUndoTestFixture::FCapture Defaults = FTurboMCPUndoTestFixture::TextOf([Target]
	{
		FString Result;
		const UObject* const Object = Target->GeneratedClass->GetDefaultObject();
		for (const TCHAR* const Name : {TEXT("Count"), TEXT("Limit")})
		{
			Result += FString::Printf(TEXT("%s=%d;"), Name, FindFProperty<FIntProperty>(Target->GeneratedClass, Name)->GetPropertyValue_InContainer(Object));
		}
		return Result;
	});
	Fixture.Prove(TEXT("PropertyValues class defaults"), Defaults, [&] { return FTools::EditTurboMCPPropertyValues(To, FString(), {TEXT("Count=5"), TEXT("Limit=6")}); }, To);

	const FString Parent = TargetRoot->GetName();
	Fixture.ProveWithFailure(TEXT("WidgetSubtreeCopy"), Both, [&] { return FTools::EditTurboMCPWidgetSubtreeCopy(From, TEXT("Panel"), To, Parent); }, To);
	const FString Copied = FTools::EditTurboMCPWidgetSubtreeCopy(From, TEXT("Panel"), To, Parent);
	TestTrue(TEXT("The names are in use for the second copy: ") + Copied, Copied.StartsWith(TEXT("edited")));
	Fixture.ProveWithFailure(TEXT("WidgetSubtreeCopy with new names"), Both, [&] { return FTools::EditTurboMCPWidgetSubtreeCopy(From, TEXT("Panel"), To, Parent, true); }, To);

	FKismetEditorUtilities::CompileBlueprint(Target);
	TestTrue(TEXT("The target compiles after the undo steps"), Target->Status != BS_Error);
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPUndoChildWidgetTest, "TurboMCP.Undo.ChildWidgets",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// A widget that becomes a variable changes a member of a loaded child with the same name.
bool FTurboMCPUndoChildWidgetTest::RunTest(const FString& Parameters)
{
	using FTools = UTurboMCPEditToolset;
	using FPreviews = UTurboMCPPreviewToolset;
	FTurboMCPUndoTestFixture Fixture(*this);
	auto NewWidget = [&](const TCHAR* Name, UClass* Class)
	{
		UWidgetBlueprint* const Result = UWidgetBlueprintEditorSubsystem::CreateWidgetBlueprint(Fixture.NewPackage(Name), Name, BPTYPE_Normal,
			Class, UCanvasPanel::StaticClass(), TEXT("TurboMCPUndoTest"), false);
		if (TestNotNull(Name, Result)) Fixture.Own(Result);
		return Result;
	};
	auto Place = [](UWidgetBlueprint* Blueprint, UClass* Class, const TCHAR* Name)
	{
		UWidget* const Widget = Blueprint->WidgetTree->ConstructWidget<UWidget>(Class, Name);
		CastChecked<UPanelWidget>(Blueprint->WidgetTree->RootWidget)->AddChild(Widget);
		Blueprint->OnVariableAdded(Widget->GetFName());
		return Widget;
	};
	UWidgetBlueprint* const Source = NewWidget(TEXT("WBP_ChildSource"), UUserWidget::StaticClass());
	UWidgetBlueprint* const Owner = NewWidget(TEXT("WBP_ChildOwner"), UUserWidget::StaticClass());
	if (!Source || !Owner) return false;
	Place(Source, UButton::StaticClass(), TEXT("Title"));
	UWidget* const Caption = Place(Owner, UTextBlock::StaticClass(), TEXT("Caption"));
	const FString From = Source->GetPathName(), Asset = Owner->GetPathName(), Root = Owner->WidgetTree->RootWidget->GetName();
	FTools::EditTurboMCPFunctionAdd(Asset, TEXT("ReadCaption"), FString(), TEXT("ReturnValue:text"));
	TArray<UK2Node_FunctionEntry*> Entries;
	FBlueprintEditorUtils::GetAllNodesOfClass(Owner, Entries);
	for (UK2Node_FunctionEntry* const Entry : Entries) Entry->AddExtraFlags(FUNC_BlueprintPure | FUNC_Const);
	for (UBlueprint* const Blueprint : {Source, Owner}) FKismetEditorUtilities::CompileBlueprint(Blueprint);

	UWidgetBlueprint* const Child = NewWidget(TEXT("WBP_ChildOfOwner"), Owner->GeneratedClass);
	if (!Child) return false;
	const FEdGraphPinType Integer = FTurboMCPUndoTestFixture::Type(UEdGraphSchema_K2::PC_Int);
	FBlueprintEditorUtils::AddMemberVariable(Child, TEXT("Title"), Integer);
	FBlueprintEditorUtils::AddMemberVariable(Child, TEXT("Caption"), Integer);
	Place(Child, UButton::StaticClass(), TEXT("Action"));
	FKismetEditorUtilities::CompileBlueprint(Child);
	if (!TestTrue(TEXT("The fixtures compile"), Owner->Status != BS_Error && Child->Status != BS_Error)) return false;

	const FTurboMCPUndoTestFixture::FCompare Before = FTurboMCPUndoTestFixture::SourceOf({Owner, Child})();
	const int32 Steps = Fixture.Steps();
	auto Refuses = [&](const TCHAR* Tool, const TCHAR* Member, const FString& Answer)
	{
		AddInfo(Answer);
		TestTrue(FString(Tool) + TEXT(" names the child and the member"), Answer.StartsWith(TEXT("unchanged: "))
			&& Answer.Contains(FString::Printf(TEXT("child conflict: %s in %s"), Member, *Child->GetPathName())));
		TestEqual(FString(Tool) + TEXT(" changes neither Blueprint"), Before(), FString());
		TestEqual(FString(Tool) + TEXT(" makes no undo step"), Fixture.Steps(), Steps);
	};
	const FString Button = TEXT("/Script/UMG.Button");
	Refuses(TEXT("WidgetAdd preview"), TEXT("Title"), FPreviews::PreviewTurboMCPWidgetAdd(Asset, Root, Button, TEXT("Title")));
	Refuses(TEXT("WidgetAdd"), TEXT("Title"), FTools::EditTurboMCPWidgetAdd(Asset, Root, Button, TEXT("Title")));
	Refuses(TEXT("WidgetAdd with the name of a widget"), TEXT("Action"), FTools::EditTurboMCPWidgetAdd(Asset, Root, Button, TEXT("Action")));
	Refuses(TEXT("WidgetSubtreeCopy preview"), TEXT("Title"), FPreviews::PreviewTurboMCPWidgetSubtreeCopy(From, TEXT("Title"), Asset, Root));
	Refuses(TEXT("WidgetSubtreeCopy"), TEXT("Title"), FTools::EditTurboMCPWidgetSubtreeCopy(From, TEXT("Title"), Asset, Root));
	Refuses(TEXT("WidgetRename"), TEXT("Title"), FTools::EditTurboMCPWidgetRename(Asset, TEXT("Caption"), TEXT("Title")));
	Refuses(TEXT("WidgetsAsVars"), TEXT("Caption"), FTools::EditTurboMCPWidgetsAsVars(Asset, TEXT("Caption"), true));
	Refuses(TEXT("WidgetBindAdd"), TEXT("Caption"), FTools::EditTurboMCPWidgetBindAdd(Asset, TEXT("Caption"), TEXT("Text"), TEXT("ReadCaption")));
	// A text block is not a variable, so the class of the parent gets no property.
	const FString Text = FPreviews::PreviewTurboMCPWidgetAdd(Asset, Root, TEXT("/Script/UMG.TextBlock"), TEXT("Title"));
	TestTrue(TEXT("A widget that is not a variable is accepted: ") + Text, Text.StartsWith(TEXT("preview:")));

	// The edit without the check changes the child. The case of the widget Action is not run, because the engine compiler has an ensure for it.
	AddExpectedMessagePlain(TEXT("conflicting name"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 0);
	Caption->bIsVariable = true;
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Owner);
	FKismetEditorUtilities::CompileBlueprint(Owner);
	FKismetEditorUtilities::CompileBlueprint(Child);
	TestEqual(TEXT("The compile renames the variable of the child"), FBlueprintEditorUtils::FindNewVariableIndex(Child, TEXT("Caption")), static_cast<int32>(INDEX_NONE));
	return !HasAnyErrors();
}
#endif
