// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPUndoTestFixture.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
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
#endif
