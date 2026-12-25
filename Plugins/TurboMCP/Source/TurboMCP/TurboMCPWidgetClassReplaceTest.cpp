// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Animation/MovieSceneMarginTrack.h"
#include "Animation/WidgetAnimation.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetNavigation.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/BorderSlot.h"
#include "Components/Button.h"
#include "Components/DynamicEntryBox.h"
#include "Components/EditableText.h"
#include "Components/ExpandableArea.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/ListView.h"
#include "Components/NamedSlot.h"
#include "Components/RichTextBlock.h"
#include "Components/SizeBox.h"
#include "Components/Spacer.h"
#include "Components/TextBlock.h"
#include "Components/TileView.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "K2Node_AddDelegate.h"
#include "K2Node_CallFunction.h"
#include "K2Node_ComponentBoundEvent.h"
#include "K2Node_CreateDelegate.h"
#include "K2Node_VariableGet.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Modules/ModuleManager.h"
#include "MovieScene.h"
#include "Tracks/MovieSceneColorTrack.h"
#include "Tracks/MovieSceneEventTrack.h"
#include "Tracks/MovieSceneFloatTrack.h"
#include "TurboMCPEngineCompat.h"
#include "TurboMCPTransactionGuard.h"
#include "TurboMCPWidgetClassReplace.h"
#include "TurboMCPWidgetOps.h"
#include "UObject/Package.h"
#include "WidgetBlueprint.h"
#include "WidgetBlueprintExtension.h"
#if TURBOMCP_UE59_OR_LATER
#include "Dom/JsonObject.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "ToolsetRegistry/ToolCallContext.h"
#include "ToolsetRegistry/ToolsetRegistry.h"
#include "UObject/StrongObjectPtr.h"
#endif

// One synthetic fixture: a leaf under a panel with a non-default slot and siblings, a compatible member call,
// an unmatched authored value and an unmatched bound event.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetClassReplaceTest,
	"TurboMCP.Widget.ClassReplace", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

namespace TurboMCPWidgetClassReplaceTest
{
	FString TokenOf(const FString& Preview)
	{
		FString Token;
		if (Preview.Split(TEXT("\nconfirm: "), nullptr, &Token)) Token = Token.Left(32);
		return Token;
	}

	bool HasCode(const FString& Answer, const TCHAR* Code)
	{
		return Answer.Contains(FString::Printf(TEXT("\"code\": \"%s\""), Code));
	}

	TArray<FString> ChildNames(const UPanelWidget* Panel)
	{
		TArray<FString> Names;
		for (int32 Index = 0; Panel && Index < Panel->GetChildrenCount(); ++Index) Names.Add(Panel->GetChildAt(Index)->GetName());
		return Names;
	}

#if TURBOMCP_UE59_OR_LATER
	/** Calls one edit tool through the registry with a capture buffer, as the 5.9 AI Assistant does. */
	FString CallInCapture(const FString& Tool, const TMap<FString, FString>& Arguments, UTransactor* Capture, bool& bError)
	{
		const TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
		for (const TPair<FString, FString>& Argument : Arguments) Object->SetStringField(Argument.Key, Argument.Value);
		FString Json;
		const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Json);
		FJsonSerializer::Serialize(Object, Writer);
		UE::ToolsetRegistry::FToolCallContext Context;
		Context.ToolCallId = TEXT("turbomcp-widget-class-replace-test");
		Context.CaptureBuffer = Capture;
		UE::ToolsetRegistry::FToolsetRegistry* Registry = UE::ToolsetRegistry::FToolsetRegistry::Get();
		bError = true;
		if (Registry == nullptr) return TEXT("no toolset registry");
		TFuture<TValueOrError<FString, FString>> Future = Registry->ExecuteTool(
			UE::ToolsetRegistry::FToolDescriptor{TEXT("TurboMCP.TurboMCPEditToolset"), Tool}, Json, MoveTemp(Context));
		if (!Future.IsReady()) return TEXT("the registry call did not complete in the calling frame");
		TValueOrError<FString, FString> Result = Future.Get();
		bError = Result.HasError();
		return bError ? Result.GetError() : Result.GetValue();
	}

	/** A capture buffer like the one that a 5.9 host puts in the call context. */
	TStrongObjectPtr<UTransBuffer> MakeCaptureBuffer()
	{
		TStrongObjectPtr<UTransBuffer> Capture(NewObject<UTransBuffer>(GetTransientPackage()));
		Capture->Initialize(1 * 1024 * 1024);
		return Capture;
	}

	/** Undoes the latest capture step. Graph pins ask GEditor->Trans during an undo, so the capture is installed for it. */
	bool HostUndo(UTransBuffer* Capture)
	{
		TGuardValue<TObjectPtr<UTransactor>> Installed(GEditor->Trans, Capture);
		return Capture->Undo(false);
	}
#endif

	/** The movie scene of a new animation, and the guid of its one animated object. */
	struct FAnimated
	{
		UMovieScene* MovieScene = nullptr;
		FGuid Guid;
	};

	/** A disposable, unsaved Widget Blueprint with a vertical box root. The destructor discards it. */
	struct FFixture
	{
		UPackage* Package = nullptr;
		UWidgetBlueprint* BP = nullptr;
		UVerticalBox* Root = nullptr;
		FString Asset;

		explicit FFixture(UClass* ParentClass = UUserWidget::StaticClass())
		{
			Package = CreatePackage(*(TEXT("/Game/Tests/WidgetClassReplace_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
			BP = TurboMCPWidgetOps::CreateWidgetBlueprint(Package, *(TEXT("WBP_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)), BPTYPE_Normal,
				ParentClass, UVerticalBox::StaticClass(), TEXT("WidgetClassReplaceTest"), false);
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
			TurboMCPWidgetClassReplace::bFailNextEditForTest = false;
			TurboMCPWidgetClassReplace::bFailNextEditMidwayForTest = false;
			if (BP != nullptr)
			{
				BP->ClearFlags(RF_Public | RF_Standalone);
				BP->MarkAsGarbage();
			}
			Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
			Package->MarkAsGarbage();
		}

		/** Creates a designer widget outside the tree. The widget compiler expects a guid for each one. */
		template <typename WidgetT>
		WidgetT* Make(const TCHAR* Name, bool bVariable, UClass* Class = WidgetT::StaticClass())
		{
			WidgetT* Widget = Cast<WidgetT>(BP->WidgetTree->ConstructWidget<UWidget>(Class, Name));
			Widget->bIsVariable = bVariable;
			BP->WidgetVariableNameToGuidMap.Add(Widget->GetFName(), FGuid::NewGuid());
			return Widget;
		}

		template <typename WidgetT>
		WidgetT* Place(const TCHAR* Name, bool bVariable, UClass* Class = WidgetT::StaticClass())
		{
			WidgetT* Widget = Make<WidgetT>(Name, bVariable, Class);
			Root->AddChildToVerticalBox(Widget);
			return Widget;
		}

		/** Adds a node to the event graph. Setup runs before the pins exist. */
		template <typename NodeT, typename SetupT>
		NodeT* AddNode(SetupT&& Setup)
		{
			UEdGraph* Graph = BP->UbergraphPages[0];
			NodeT* Node = NewObject<NodeT>(Graph, NAME_None, RF_Transactional);
			Setup(Node);
			Graph->AddNode(Node, false, false);
			Node->CreateNewGuid();
			Node->AllocateDefaultPins();
			return Node;
		}

		/** Adds a getter of a widget variable and gives its value pin. */
		UEdGraphPin* AddGetter(const TCHAR* Widget)
		{
			return AddNode<UK2Node_VariableGet>([Widget](UK2Node_VariableGet* Node) { Node->VariableReference.SetSelfMember(Widget); })->GetValuePin();
		}

		/** Adds an animation of a widget, or of its slot. */
		FAnimated Animate(const TCHAR* Name, UWidget* Widget, UPanelSlot* Slot = nullptr)
		{
			UWidgetAnimation* Animation = NewObject<UWidgetAnimation>(BP, Name, RF_Transactional);
			Animation->MovieScene = NewObject<UMovieScene>(Animation, Name, RF_Transactional);
			FWidgetAnimationBinding& Binding = Animation->AnimationBindings.AddDefaulted_GetRef();
			Binding.WidgetName = Widget->GetFName();
			Binding.SlotWidgetName = Slot ? Slot->GetFName() : NAME_None;
			Binding.AnimationGuid = Animation->MovieScene->AddPossessable(Widget->GetName(), Slot ? Slot->GetClass() : Widget->GetClass());
			Binding.bIsRootWidget = false;
			BP->Animations.Add(Animation);
			BP->WidgetVariableNameToGuidMap.Add(Animation->GetFName(), FGuid::NewGuid());
			return {Animation->MovieScene, Binding.AnimationGuid};
		}

		UWidget* Find(const TCHAR* Name) const { return BP->WidgetTree->FindWidget(FName(Name)); }
		void Compile() { FKismetEditorUtilities::CompileBlueprint(BP); }
		bool IsCompiled() const { return BP->Status == BS_UpToDate || BP->Status == BS_UpToDateWithWarnings; }

		FString Preview(const TCHAR* Widget, const FString& NewClass) const
		{
			return UTurboMCPPreviewToolset::PreviewTurboMCPWidgetClassReplace(Asset, Widget, NewClass);
		}

		/** Previews, then edits with the token. Gives the refusal when the preview has no token. */
		FString Edit(const TCHAR* Widget, const FString& NewClass) const
		{
			const FString Planned = Preview(Widget, NewClass);
			const FString Token = TokenOf(Planned);
			return Token.IsEmpty() ? Planned : UTurboMCPEditToolset::EditTurboMCPWidgetClassReplace(Asset, Widget, NewClass, Token);
		}

#if TURBOMCP_UE59_OR_LATER
		FString EditInCapture(const TCHAR* Widget, const FString& NewClass, UTransBuffer* Capture, bool& bError) const
		{
			return CallInCapture(TEXT("EditTurboMCPWidgetClassReplace"), {{TEXT("asset"), Asset}, {TEXT("widget"), Widget}, {TEXT("newClass"), NewClass},
				{TEXT("confirm"), TokenOf(Preview(Widget, NewClass))}}, Capture, bError);
		}
#endif
	};
}

bool FTurboMCPWidgetClassReplaceTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetClassReplaceTest;
	if (!TestNotNull(TEXT("Editor"), GEditor) || !TestFalse(TEXT("No transaction is open"), GEditor->IsTransactionActive())) return false;
	UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/WidgetClassReplace_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	UWidgetBlueprint* BP = TurboMCPWidgetOps::CreateWidgetBlueprint(Package, TEXT("WBP_ClassReplace"), BPTYPE_Normal,
		UUserWidget::StaticClass(), UVerticalBox::StaticClass(), TEXT("WidgetClassReplaceTest"), false);
	if (!TestNotNull(TEXT("Widget fixture"), BP)) return false;
	ON_SCOPE_EXIT
	{
		TurboMCPWidgetClassReplace::bFailNextEditForTest = false;
		BP->ClearFlags(RF_Public | RF_Standalone);
		BP->MarkAsGarbage();
		Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
		Package->MarkAsGarbage();
	};
	UWidgetTree* Tree = BP->WidgetTree;
	UVerticalBox* Root = Cast<UVerticalBox>(Tree->RootWidget);
	if (!TestNotNull(TEXT("Vertical box root"), Root)) return false;
	auto Place = [&](UWidget* Widget, bool bVariable)
	{
		Widget->bIsVariable = bVariable;
		// The widget compiler expects a guid for each designer widget, not only for variables.
		BP->WidgetVariableNameToGuidMap.Add(Widget->GetFName(), FGuid::NewGuid());
		return Root->AddChildToVerticalBox(Widget);
	};
	UTextBlock* Header = Tree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("Header"));
	Header->SetColorAndOpacity(FSlateColor(FLinearColor(1.f, 0.f, 0.f)));
	Place(Header, false);
	UTextBlock* Title = Tree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("Title"));
	Title->SetText(FText::FromString(TEXT("Hello")));
	// An owned subobject: the edit must duplicate it into the new widget.
	Title->Navigation = NewObject<UWidgetNavigation>(Title, NAME_None, RF_Transactional);
	Title->Navigation->Down.Rule = EUINavigationRule::Explicit;
	Title->Navigation->Down.WidgetToFocus = TEXT("Buy");
	UVerticalBoxSlot* TitleSlot = Place(Title, true);
	TitleSlot->SetPadding(FMargin(4.f, 8.f, 12.f, 16.f));
	TitleSlot->SetHorizontalAlignment(HAlign_Center);
	USpacer* Footer = Tree->ConstructWidget<USpacer>(USpacer::StaticClass(), TEXT("Footer"));
	Place(Footer, false);
	UButton* Buy = Tree->ConstructWidget<UButton>(UButton::StaticClass(), TEXT("Buy"));
	Place(Buy, true);
	if (BP->UbergraphPages.IsEmpty())
	{
		UEdGraph* NewGraph = FBlueprintEditorUtils::CreateNewGraph(BP, TEXT("EventGraph"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
		FBlueprintEditorUtils::AddUbergraphPage(BP, NewGraph);
	}
	FKismetEditorUtilities::CompileBlueprint(BP);
	UEdGraph* Graph = BP->UbergraphPages[0];
	const FString Asset = BP->GetPathName();

	// A compatible member reference: Title -> SetText.
	UK2Node_VariableGet* Getter = NewObject<UK2Node_VariableGet>(Graph, NAME_None, RF_Transactional);
	Getter->VariableReference.SetSelfMember(TEXT("Title"));
	Graph->AddNode(Getter, false, false);
	Getter->CreateNewGuid();
	Getter->AllocateDefaultPins();
	UK2Node_CallFunction* SetText = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional);
	SetText->SetFromFunction(UTextBlock::StaticClass()->FindFunctionByName(TEXT("SetText")));
	Graph->AddNode(SetText, false, false);
	SetText->CreateNewGuid();
	SetText->AllocateDefaultPins();
	UEdGraphPin* Value = Getter->GetValuePin();
	UEdGraphPin* Self = SetText->FindPin(UEdGraphSchema_K2::PN_Self);
	if (!TestNotNull(TEXT("Getter value pin"), Value) || !TestNotNull(TEXT("SetText self pin"), Self)) return false;
	Value->MakeLinkTo(Self);
	const FGuid GetterGuid = Getter->NodeGuid;
	const FGuid SetTextGuid = SetText->NodeGuid;
	const FGuid SelfPinId = Self->PinId;
	// An unsupported event conversion: Buy.OnClicked has no counterpart on a CommonUI button.
	TestTrue(TEXT("Bound event fixture"), UTurboMCPEditToolset::EditTurboMCPWidgetEvent(Asset, Graph->GetName(), TEXT("Buy"), TEXT("OnClicked")).StartsWith(TEXT("changed")));
	FKismetEditorUtilities::CompileBlueprint(BP);
	TestTrue(TEXT("Fixture compiles"), BP->Status == BS_UpToDate || BP->Status == BS_UpToDateWithWarnings);
	const FGuid TitleGuid = BP->WidgetVariableNameToGuidMap.FindRef(TEXT("Title"));
	Package->SetDirtyFlag(false);

	const FString TreeBefore = UTurboMCPReadToolset::ReadTurboMCPWidgetTree(Asset);
	const int32 NodesBefore = Graph->Nodes.Num();
	const FString EditableText = TEXT("/Script/UMG.EditableText");

	// Refusals before any change.
	const FString Property = UTurboMCPPreviewToolset::PreviewTurboMCPWidgetClassReplace(Asset, TEXT("Header"), EditableText);
	AddInfo(Property);
	TestTrue(TEXT("An unmatched authored value refuses by name"), Property.StartsWith(TEXT("refused:")) && Property.Contains(TEXT("ColorAndOpacity"))
		&& HasCode(Property, TEXT("widget_class_incompatible")) && Property.Contains(TEXT("\"refusal\": \"unsupported_kind\"")));
	const FString Multi = UTurboMCPPreviewToolset::PreviewTurboMCPWidgetClassReplace(Asset, Root->GetName(), TEXT("/Script/UMG.Border"));
	AddInfo(Multi);
	TestTrue(TEXT("Several children into a one-child panel refuse"), Multi.StartsWith(TEXT("refused:")) && Multi.Contains(TEXT("holds one child only"))
		&& HasCode(Multi, TEXT("widget_replace_unsafe")) && Multi.Contains(TEXT("\"refusal\": \"unsafe_scope\"")));
	const FString Leaf = UTurboMCPEditToolset::EditTurboMCPWidgetClassReplace(Asset, Root->GetName(), TEXT("/Script/UMG.TextBlock"), TEXT("0"));
	TestTrue(TEXT("A panel with children into a non-panel refuses"), Leaf.StartsWith(TEXT("refused:")) && Leaf.Contains(TEXT("is not a panel")));
	TestTrue(TEXT("An abstract class refuses"), HasCode(UTurboMCPPreviewToolset::PreviewTurboMCPWidgetClassReplace(Asset, TEXT("Title"), TEXT("/Script/UMG.Widget")), TEXT("invalid_class")));
	TestTrue(TEXT("A missing widget refuses"), HasCode(UTurboMCPPreviewToolset::PreviewTurboMCPWidgetClassReplace(Asset, TEXT("Missing"), EditableText), TEXT("widget_not_found")));
	TestTrue(TEXT("The same class is unchanged"), UTurboMCPPreviewToolset::PreviewTurboMCPWidgetClassReplace(Asset, TEXT("Title"), TEXT("/Script/UMG.TextBlock")).StartsWith(TEXT("unchanged:")));
	FModuleManager::Get().LoadModule(TEXT("CommonUI"));
	if (UClass* CommonClass = LoadClass<UUserWidget>(nullptr, TEXT("/Script/CommonUI.CommonButtonBase")))
	{
		UWidgetBlueprint* Common = TurboMCPWidgetOps::CreateWidgetBlueprint(Package, TEXT("WBP_CommonReplace"), BPTYPE_Normal, CommonClass, nullptr, TEXT("WidgetClassReplaceTest"), false);
		if (TestNotNull(TEXT("CommonUI button fixture"), Common))
		{
			FKismetEditorUtilities::CompileBlueprint(Common);
			Package->SetDirtyFlag(false);
			const FString CommonPreview = UTurboMCPPreviewToolset::PreviewTurboMCPWidgetClassReplace(Asset, TEXT("Buy"), Common->GetPathName());
			AddInfo(CommonPreview);
			TestTrue(TEXT("A button and a CommonUI button are not interchangeable: the bound event refuses"), CommonPreview.StartsWith(TEXT("refused:"))
				&& CommonPreview.Contains(TEXT("bound event OnClicked")) && HasCode(CommonPreview, TEXT("widget_class_incompatible")));
		}
	}
	else
		AddError(TEXT("CommonUI is not loaded, so the CommonUI refusal case cannot run."));

	// The preview changes nothing.
	const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPWidgetClassReplace(Asset, TEXT("Title"), EditableText);
	AddInfo(Preview);
	const FString Token = TokenOf(Preview);
	TestTrue(TEXT("The preview plans the replacement"), Preview.StartsWith(TEXT("preview:")) && Preview.Contains(TEXT("\"outcome\": \"planned\"")));
	TestTrue(TEXT("The preview reports the copied value"), Preview.Contains(TEXT("property Text [FText]")) && Preview.Contains(TEXT("copied")));
	TestTrue(TEXT("The preview reports the kept slot and index"), Preview.Contains(TEXT("index 1 of 4")) && Preview.Contains(TEXT("VerticalBoxSlot, kept")));
	TestTrue(TEXT("The preview reports the converted member call"), Preview.Contains(TEXT("converted, calls EditableText.SetText")));
	TestEqual(TEXT("The token has 32 hex digits"), Token.Len(), 32);
	TestEqual(TEXT("The preview leaves the tree"), UTurboMCPReadToolset::ReadTurboMCPWidgetTree(Asset), TreeBefore);
	TestEqual(TEXT("The preview leaves the graph"), Graph->Nodes.Num(), NodesBefore);
	TestFalse(TEXT("The preview leaves the package clean"), Package->IsDirty());
	TestEqual(TEXT("A second preview gives the same token"), TokenOf(UTurboMCPPreviewToolset::PreviewTurboMCPWidgetClassReplace(Asset, TEXT("Title"), EditableText)), Token);

	// A stale confirmation refuses without a change.
	Title->SetText(FText::FromString(TEXT("Changed")));
	const FString Stale = UTurboMCPEditToolset::EditTurboMCPWidgetClassReplace(Asset, TEXT("Title"), EditableText, Token);
	AddInfo(Stale);
	TestTrue(TEXT("A stale token refuses"), Stale.StartsWith(TEXT("refused:")) && HasCode(Stale, TEXT("stale_preview")) && Stale.Contains(TEXT("\"refusal\": \"stale_state\"")));
	TestTrue(TEXT("The stale refusal keeps the widget"), Tree->FindWidget(TEXT("Title")) == Title);
	TestFalse(TEXT("The stale refusal leaves the package clean"), Package->IsDirty());
	Title->SetText(FText::FromString(TEXT("Hello")));
	Title->Navigation->Down.WidgetToFocus = TEXT("Header");
	TestTrue(TEXT("A changed value of an owned subobject makes the token stale"), HasCode(UTurboMCPEditToolset::EditTurboMCPWidgetClassReplace(Asset, TEXT("Title"), EditableText, Token), TEXT("stale_preview")));
	Title->Navigation->Down.WidgetToFocus = TEXT("Buy");
	TestTrue(TEXT("An empty token refuses"), HasCode(UTurboMCPEditToolset::EditTurboMCPWidgetClassReplace(Asset, TEXT("Title"), EditableText, TEXT("")), TEXT("invalid_request")));

	// Apply.
	const FString Edited = UTurboMCPEditToolset::EditTurboMCPWidgetClassReplace(Asset, TEXT("Title"), EditableText, Token);
	AddInfo(Edited);
	TestTrue(TEXT("The edit replaces the class"), Edited.StartsWith(TEXT("edited:")) && Edited.Contains(TEXT("\"outcome\": \"changed\"")) && Edited.Contains(TEXT("\"compile\": \"not_run\"")));
	UEditableText* Replaced = Cast<UEditableText>(Tree->FindWidget(TEXT("Title")));
	if (!TestNotNull(TEXT("The name now holds an EditableText"), Replaced)) return false;
	TestTrue(TEXT("The parent slot object stays"), Replaced->Slot == TitleSlot && TitleSlot->Content == Replaced);
	TestEqual(TEXT("The slot padding stays"), TitleSlot->GetPadding(), FMargin(4.f, 8.f, 12.f, 16.f));
	TestTrue(TEXT("The slot alignment stays"), TitleSlot->GetHorizontalAlignment() == HAlign_Center);
	TestEqual(TEXT("The sibling order stays"), ChildNames(Root), TArray<FString>{TEXT("Header"), TEXT("Title"), TEXT("Footer"), TEXT("Buy")});
	TestTrue(TEXT("The variable flag stays"), Replaced->bIsVariable);
	TestEqual(TEXT("The variable guid stays"), BP->WidgetVariableNameToGuidMap.FindRef(TEXT("Title")), TitleGuid);
	TestEqual(TEXT("The authored text is copied"), Replaced->GetText().ToString(), FString(TEXT("Hello")));
	TestTrue(TEXT("The navigation is a copy that the new widget owns"), Replaced->Navigation && Replaced->Navigation != Title->Navigation && Replaced->Navigation->GetOuter() == Replaced
		&& Replaced->Navigation->Down.Rule == EUINavigationRule::Explicit && Replaced->Navigation->Down.WidgetToFocus == TEXT("Buy"));
	TestTrue(TEXT("The old widget leaves the tree"), Title->GetOuter() == GetTransientPackage() && Title->Slot == nullptr);
	TestTrue(TEXT("The getter node stays"), Graph->Nodes.Contains(Getter) && Getter->NodeGuid == GetterGuid);
	TestTrue(TEXT("The member call stays and names the new class"), Graph->Nodes.Contains(SetText) && SetText->NodeGuid == SetTextGuid
		&& SetText->FunctionReference.GetMemberParentClass() == UEditableText::StaticClass());
	UEdGraphPin* SelfAfter = SetText->FindPin(UEdGraphSchema_K2::PN_Self);
	TestTrue(TEXT("The self pin keeps its id and its link"), SelfAfter && SelfAfter->PinId == SelfPinId && Getter->GetValuePin() && Getter->GetValuePin()->LinkedTo.Contains(SelfAfter));

	// Undo before the compile restores the old widget.
	TestTrue(TEXT("One undo runs"), GEditor->UndoTransaction());
	TestTrue(TEXT("The undo restores the old widget"), Tree->FindWidget(TEXT("Title")) == Title && Title->GetClass() == UTextBlock::StaticClass());
	TestTrue(TEXT("The undo restores the slot"), Root->GetChildAt(1) == Title && Title->Slot == TitleSlot && TitleSlot->Content == Title);
	TestTrue(TEXT("The undo restores the member call"), SetText->FunctionReference.GetMemberParentClass() == UTextBlock::StaticClass());
	TestEqual(TEXT("The undo keeps the guid"), BP->WidgetVariableNameToGuidMap.FindRef(TEXT("Title")), TitleGuid);
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);

	// A failed check runs the owned undo and restores the dirty flag, the converted call and the moved children.
	auto FailEdit = [&](const FString& Widget, const FString& NewClass)
	{
		Package->SetDirtyFlag(false);
		const FString Plan = UTurboMCPPreviewToolset::PreviewTurboMCPWidgetClassReplace(Asset, Widget, NewClass);
		TurboMCPWidgetClassReplace::bFailNextEditForTest = true;
		const FString Failed = UTurboMCPEditToolset::EditTurboMCPWidgetClassReplace(Asset, Widget, NewClass, TokenOf(Plan));
		AddInfo(Failed);
		TestTrue(Widget + TEXT(": the failed check reports a complete rollback"), Failed.StartsWith(TEXT("failed:")) && Failed.Contains(TEXT("\"rollback\": \"complete\""))
			&& Failed.Contains(TEXT("\"changed\": false")) && Failed.Contains(TEXT("failed verification: test failpoint.")));
		TestFalse(Widget + TEXT(": the rollback restores the clean package"), Package->IsDirty());
	};
	FailEdit(TEXT("Title"), EditableText);
	TestTrue(TEXT("The rollback restores the widget and its call"), Tree->FindWidget(TEXT("Title")) == Title && SetText->FunctionReference.GetMemberParentClass() == UTextBlock::StaticClass());
	FailEdit(Root->GetName(), TEXT("/Script/UMG.HorizontalBox"));
	TestTrue(TEXT("The rollback restores the root panel and its children"), Tree->RootWidget == Root && Title->Slot == TitleSlot
		&& ChildNames(Root) == TArray<FString>{TEXT("Header"), TEXT("Title"), TEXT("Footer"), TEXT("Buy")});

	// Apply again, then compile separately.
	const FString Again = UTurboMCPPreviewToolset::PreviewTurboMCPWidgetClassReplace(Asset, TEXT("Title"), EditableText);
	TestTrue(TEXT("The second edit applies"), UTurboMCPEditToolset::EditTurboMCPWidgetClassReplace(Asset, TEXT("Title"), EditableText, TokenOf(Again)).StartsWith(TEXT("edited:")));
	FKismetEditorUtilities::CompileBlueprint(BP);
	TestTrue(TEXT("The separate compile succeeds"), BP->Status == BS_UpToDate || BP->Status == BS_UpToDateWithWarnings);
	const FObjectProperty* Variable = FindFProperty<FObjectProperty>(BP->GeneratedClass, TEXT("Title"));
	TestTrue(TEXT("The compiled variable has the new class"), Variable && Variable->PropertyClass == UEditableText::StaticClass());

	const FString SizeBox = TEXT("/Script/UMG.SizeBox");

	// A panel root with a new slot class: the children move in order with their authored slot values.
	const FString RootName = Root->GetName();
	const FString PanelPreview = UTurboMCPPreviewToolset::PreviewTurboMCPWidgetClassReplace(Asset, RootName, TEXT("/Script/UMG.HorizontalBox"));
	AddInfo(PanelPreview);
	TestTrue(TEXT("The root panel preview plans the slot conversion"), PanelPreview.StartsWith(TEXT("preview:")) && PanelPreview.Contains(TEXT("VerticalBoxSlot -> HorizontalBoxSlot")));
	const FString PanelEdit = UTurboMCPEditToolset::EditTurboMCPWidgetClassReplace(Asset, RootName, TEXT("/Script/UMG.HorizontalBox"), TokenOf(PanelPreview));
	AddInfo(PanelEdit);
	UHorizontalBox* NewRoot = Cast<UHorizontalBox>(Tree->RootWidget);
	if (TestNotNull(TEXT("The root is a horizontal box"), NewRoot))
	{
		TestEqual(TEXT("The root keeps its name"), NewRoot->GetName(), RootName);
		TestEqual(TEXT("The children keep their order"), ChildNames(NewRoot), TArray<FString>{TEXT("Header"), TEXT("Title"), TEXT("Footer"), TEXT("Buy")});
		const UHorizontalBoxSlot* Moved = Cast<UHorizontalBoxSlot>(Tree->FindWidget(TEXT("Title"))->Slot);
		TestTrue(TEXT("The authored slot values move to the new slot class"), Moved && Moved->GetPadding() == FMargin(4.f, 8.f, 12.f, 16.f) && Moved->GetHorizontalAlignment() == HAlign_Center);
	}
	FKismetEditorUtilities::CompileBlueprint(BP);
	TestTrue(TEXT("The panel replacement compiles"), BP->Status == BS_UpToDate || BP->Status == BS_UpToDateWithWarnings);

	// A panel with the same slot class: the new slot is a copy of the old slot, with every value.
	if (NewRoot != nullptr && LoadClass<UWidget>(nullptr, TEXT("/Script/CommonUI.CommonBorder")) != nullptr)
	{
		UBorder* Frame = Tree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("Frame"));
		UTextBlock* Inner = Tree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("Inner"));
		for (UWidget* Widget : TArray<UWidget*>{Frame, Inner}) BP->WidgetVariableNameToGuidMap.Add(Widget->GetFName(), FGuid::NewGuid());
		NewRoot->AddChildToHorizontalBox(Frame);
		UBorderSlot* InnerSlot = Cast<UBorderSlot>(Frame->AddChild(Inner));
		if (TestNotNull(TEXT("Border slot fixture"), InnerSlot)) InnerSlot->SetPadding(FMargin(7.f));
		FKismetEditorUtilities::CompileBlueprint(BP);
		const FString FramePreview = UTurboMCPPreviewToolset::PreviewTurboMCPWidgetClassReplace(Asset, TEXT("Frame"), TEXT("/Script/CommonUI.CommonBorder"));
		AddInfo(FramePreview);
		TestTrue(TEXT("The same slot class keeps every slot value"), FramePreview.Contains(TEXT("BorderSlot -> BorderSlot, every value copied")));
		const FString FrameEdit = UTurboMCPEditToolset::EditTurboMCPWidgetClassReplace(Asset, TEXT("Frame"), TEXT("/Script/CommonUI.CommonBorder"), TokenOf(FramePreview));
		AddInfo(FrameEdit);
		TestTrue(TEXT("The same slot class edit applies"), FrameEdit.StartsWith(TEXT("edited:")));
		const UBorderSlot* Moved = Cast<UBorderSlot>(Inner->Slot);
		TestTrue(TEXT("The child gets a new slot of the same class with the old padding"), Moved && Moved != InnerSlot && Moved->GetPadding() == FMargin(7.f)
			&& Tree->FindWidget(TEXT("Frame"))->GetClass()->GetPathName() == TEXT("/Script/CommonUI.CommonBorder"));
	}
	else
		AddError(TEXT("CommonUI is not loaded, so the same slot class case cannot run."));

#if TURBOMCP_UE59_OR_LATER
	// Inside a 5.9 host undo capture the edit joins the capture, and one host undo restores the widget.
	{
		UWidget* FooterBefore = Tree->FindWidget(TEXT("Footer"));
		const FString CapturePreview = UTurboMCPPreviewToolset::PreviewTurboMCPWidgetClassReplace(Asset, TEXT("Footer"), SizeBox);
		TStrongObjectPtr<UTransBuffer> Capture(NewObject<UTransBuffer>(GetTransientPackage()));
		Capture->Initialize(1 * 1024 * 1024);
		bool bError = true;
		const FString Captured = CallInCapture(TEXT("EditTurboMCPWidgetClassReplace"),
			{{TEXT("asset"), Asset}, {TEXT("widget"), TEXT("Footer")}, {TEXT("newClass"), SizeBox}, {TEXT("confirm"), TokenOf(CapturePreview)}}, Capture.Get(), bError);
		AddInfo(Captured.Left(600));
		TestTrue(TEXT("The edit succeeds inside the host capture"), !bError && Captured.Contains(TEXT("edited:")));
		TestTrue(TEXT("The capture edit replaces the class"), Cast<USizeBox>(Tree->FindWidget(TEXT("Footer"))) != nullptr);
		TestEqual(TEXT("The capture holds one step"), Capture->GetQueueLength(), 1);
		{
			TGuardValue<TObjectPtr<UTransactor>> Installed(GEditor->Trans, Capture.Get());
			TestTrue(TEXT("One host undo runs"), Capture->Undo(false));
		}
		TestTrue(TEXT("The host undo restores the old widget"), Tree->FindWidget(TEXT("Footer")) == FooterBefore);
	}
#endif

	const FString Help = UTurboMCPReadToolset::ReadTurboMCPToolHelp(TEXT("TurboMCP.TurboMCPEditToolset"), TEXT("EditTurboMCPWidgetClassReplace"));
	TestTrue(TEXT("The help names the confirm token"), Help.Contains(TEXT("confirm token")) && Help.Contains(TEXT("stale")));
	return !HasAnyErrors();
}

// Two classes with different defaults of the variable flag: the new widget must take the flag of the old one.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetClassReplaceVariableFlagTest,
	"TurboMCP.Widget.ClassReplaceVariableFlag", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPWidgetClassReplaceVariableFlagTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetClassReplaceTest;
	FFixture Fixture;
	if (!TestNotNull(TEXT("Widget fixture"), Fixture.Root)) return false;
	UTextBlock* Plain = Fixture.Place<UTextBlock>(TEXT("Plain"), false);
	Plain->SetText(FText::FromString(TEXT("Hello")));
	Fixture.Place<UButton>(TEXT("Press"), true);
	UButton* Tap = Fixture.Place<UButton>(TEXT("Tap"), true);
	Fixture.Compile();
	TestFalse(TEXT("RichTextBlock has another default flag than the text block"), Plain->bIsVariable == GetDefault<URichTextBlock>()->bIsVariable);

	const FString PlainEdit = Fixture.Edit(TEXT("Plain"), TEXT("/Script/UMG.RichTextBlock"));
	AddInfo(PlainEdit);
	const URichTextBlock* Rich = Cast<URichTextBlock>(Fixture.Find(TEXT("Plain")));
	TestTrue(TEXT("A plain text block becomes a rich text block and stays no variable"), PlainEdit.StartsWith(TEXT("edited:")) && Rich && !Rich->bIsVariable
		&& Rich->GetText().ToString() == TEXT("Hello"));
	const FString PressEdit = Fixture.Edit(TEXT("Press"), TEXT("/Script/UMG.Border"));
	AddInfo(PressEdit);
	const UBorder* Border = Cast<UBorder>(Fixture.Find(TEXT("Press")));
	TestTrue(TEXT("A button variable becomes a border variable"), PressEdit.StartsWith(TEXT("edited:")) && Border && Border->bIsVariable);
	Fixture.Compile();
	TestTrue(TEXT("The replacements compile"), Fixture.IsCompiled());

#if TURBOMCP_UE59_OR_LATER
	const TStrongObjectPtr<UTransBuffer> Capture = MakeCaptureBuffer();
	bool bError = true;
	const FString Captured = Fixture.EditInCapture(TEXT("Tap"), TEXT("/Script/UMG.Border"), Capture.Get(), bError);
	AddInfo(Captured.Left(600));
	const UBorder* TapBorder = Cast<UBorder>(Fixture.Find(TEXT("Tap")));
	TestTrue(TEXT("The edit keeps the flag inside the host capture"), !bError && Captured.Contains(TEXT("edited:")) && TapBorder && TapBorder->bIsVariable);
	TestTrue(TEXT("One host undo runs"), HostUndo(Capture.Get()));
	TestTrue(TEXT("The host undo restores the button"), Fixture.Find(TEXT("Tap")) == Tap);
#endif
	return !HasAnyErrors();
}

// Graph references of the replaced widget: kept when the new class inherits the member, refused by name otherwise.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetClassReplaceGraphTest,
	"TurboMCP.Widget.ClassReplaceGraphReferences", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPWidgetClassReplaceGraphTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetClassReplaceTest;
	FFixture Fixture;
	if (!TestNotNull(TEXT("Widget fixture"), Fixture.Root)) return false;
	Fixture.Place<UTextBlock>(TEXT("Title"), true);
	Fixture.Place<UTextBlock>(TEXT("Header"), true);
	Fixture.Place<UTextBlock>(TEXT("Bound"), true);
	Fixture.Place<UButton>(TEXT("Press"), true);
	Fixture.Place<UButton>(TEXT("Buy"), true);
	Fixture.Compile();

	// One call with two targets: a conversion for one target would break the other.
	UK2Node_CallFunction* Shared = Fixture.AddNode<UK2Node_CallFunction>([](UK2Node_CallFunction* Node) { Node->SetFromFunction(UTextBlock::StaticClass()->FindFunctionByName(TEXT("SetText"))); });
	UEdGraphPin* Self = Shared->FindPinChecked(UEdGraphSchema_K2::PN_Self);
	Fixture.AddGetter(TEXT("Title"))->MakeLinkTo(Self);
	Fixture.AddGetter(TEXT("Header"))->MakeLinkTo(Self);
	const FString TwoTargets = Fixture.Preview(TEXT("Title"), TEXT("/Script/UMG.EditableText"));
	AddInfo(TwoTargets);
	TestTrue(TEXT("A call with two targets refuses"), TwoTargets.StartsWith(TEXT("refused:")) && TwoTargets.Contains(TEXT("the node has 2 targets"))
		&& HasCode(TwoTargets, TEXT("widget_class_incompatible")));
	Self->BreakAllPinLinks();
	Fixture.AddGetter(TEXT("Title"))->MakeLinkTo(Self);
	Fixture.AddGetter(TEXT("Title"))->MakeLinkTo(Self);
	const FString SameTarget = Fixture.Preview(TEXT("Title"), TEXT("/Script/UMG.EditableText"));
	TestTrue(TEXT("Two getters of the same widget are converted together"), SameTarget.StartsWith(TEXT("preview:")) && SameTarget.Contains(TEXT("converted, calls EditableText.SetText")));
	Self->BreakAllPinLinks();

	// A delegate node finds its function by name on the class of the linked widget.
	UK2Node_CreateDelegate* Create = Fixture.AddNode<UK2Node_CreateDelegate>([](UK2Node_CreateDelegate*) {});
	Fixture.AddGetter(TEXT("Bound"))->MakeLinkTo(Create->GetObjectInPin());
	Create->SetFunction(TEXT("SetText"));
	const FString LostFunction = Fixture.Preview(TEXT("Bound"), TEXT("/Script/UMG.EditableText"));
	AddInfo(LostFunction);
	TestTrue(TEXT("A delegate node with a function of the old class refuses"), LostFunction.StartsWith(TEXT("refused:")) && LostFunction.Contains(TEXT("the node binds SetText")));
	Create->SetFunction(TEXT("ForceLayoutPrepass"));
	const FString KeptFunction = Fixture.Preview(TEXT("Bound"), TEXT("/Script/UMG.EditableText"));
	TestTrue(TEXT("A delegate node with an inherited function is kept"), KeptFunction.StartsWith(TEXT("preview:")) && KeptFunction.Contains(TEXT("has the same function ForceLayoutPrepass")));

	// An event dispatcher node and a bound event of a button.
	UK2Node_AddDelegate* AddDelegate = Fixture.AddNode<UK2Node_AddDelegate>([](UK2Node_AddDelegate* Node)
	{
		Node->SetFromProperty(FindFProperty<FMulticastDelegateProperty>(UButton::StaticClass(), TEXT("OnClicked")), false, UButton::StaticClass());
	});
	Fixture.AddGetter(TEXT("Press"))->MakeLinkTo(AddDelegate->FindPinChecked(UEdGraphSchema_K2::PN_Self));
	const FString LostDelegate = Fixture.Preview(TEXT("Press"), TEXT("/Script/UMG.Border"));
	AddInfo(LostDelegate);
	TestTrue(TEXT("A bind node refuses when the new class has no such dispatcher"), LostDelegate.StartsWith(TEXT("refused:")) && LostDelegate.Contains(TEXT("OnClicked")));
	FModuleManager::Get().LoadModule(TEXT("CommonUI"));
	const FString CommonButton = TEXT("/Script/CommonUI.CommonButtonInternalBase");
	const FString KeptDelegate = Fixture.Preview(TEXT("Press"), CommonButton);
	AddInfo(KeptDelegate);
	TestTrue(TEXT("A bind node is kept when the new class inherits the dispatcher"), KeptDelegate.StartsWith(TEXT("preview:")));
	AddDelegate->DestroyNode();
	Create->DestroyNode();
	Shared->DestroyNode();

	TestTrue(TEXT("Bound event fixture"), UTurboMCPEditToolset::EditTurboMCPWidgetEvent(Fixture.Asset, Fixture.BP->UbergraphPages[0]->GetName(), TEXT("Buy"), TEXT("OnClicked")).StartsWith(TEXT("changed")));
	Fixture.Compile();
	const UK2Node_ComponentBoundEvent* Event = nullptr;
	for (const UEdGraphNode* Node : Fixture.BP->UbergraphPages[0]->Nodes)
		if (const UK2Node_ComponentBoundEvent* Bound = Cast<UK2Node_ComponentBoundEvent>(Node)) Event = Bound;
	const FString BuyEdit = Fixture.Edit(TEXT("Buy"), CommonButton);
	AddInfo(BuyEdit);
	TestTrue(TEXT("A bound event is kept when the new class inherits the dispatcher"), BuyEdit.StartsWith(TEXT("edited:")) && Event != nullptr
		&& Fixture.BP->UbergraphPages[0]->Nodes.Contains(Event) && Event->ComponentPropertyName == TEXT("Buy") && Event->DelegatePropertyName == TEXT("OnClicked"));
	Fixture.Compile();
	TestTrue(TEXT("The kept bound event compiles"), Fixture.IsCompiled());
	return !HasAnyErrors();
}

// Named slot content and the inner widgets of a placed user widget.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetClassReplaceNamedSlotTest,
	"TurboMCP.Widget.ClassReplaceNamedSlots", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPWidgetClassReplaceNamedSlotTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetClassReplaceTest;
	FFixture OldHost;
	FFixture NewHost;
	FFixture OtherHost;
	FFixture Fixture;
	if (!TestTrue(TEXT("Widget fixtures"), OldHost.Root && NewHost.Root && OtherHost.Root && Fixture.Root)) return false;
	OldHost.Place<UTextBlock>(TEXT("Caption"), true);
	OldHost.Place<UNamedSlot>(TEXT("Body"), true);
	NewHost.Place<UTextBlock>(TEXT("Caption"), true);
	NewHost.Place<UNamedSlot>(TEXT("Body"), true);
	OtherHost.Place<UNamedSlot>(TEXT("Side"), true);
	OldHost.Compile();
	NewHost.Compile();
	OtherHost.Compile();
	UUserWidget* Card = Fixture.Place<UUserWidget>(TEXT("Card"), true, OldHost.BP->GeneratedClass);
	UTextBlock* Content = Fixture.Make<UTextBlock>(TEXT("Content"), false);
	Content->SetText(FText::FromString(TEXT("In the slot")));
	Card->SetContentForSlot(TEXT("Body"), Content);
	UExpandableArea* Area = Fixture.Place<UExpandableArea>(TEXT("Area"), true);
	Area->SetContentForSlot(TEXT("Header"), Fixture.Make<UTextBlock>(TEXT("AreaHeader"), false));
	Fixture.Compile();
	TestTrue(TEXT("The fixture compiles"), Fixture.IsCompiled());

	// No matching slot: the refusal names the slot and the content.
	const FString Lost = Fixture.Preview(TEXT("Card"), OtherHost.Asset);
	AddInfo(Lost);
	TestTrue(TEXT("Content without a matching slot refuses by name"), Lost.StartsWith(TEXT("refused:")) && Lost.Contains(TEXT("named slot Body holds Content"))
		&& Lost.Contains(TEXT("has no named slot Body")) && HasCode(Lost, TEXT("widget_replace_unsafe")));
	const FString LostHeader = Fixture.Preview(TEXT("Area"), TEXT("/Script/UMG.Spacer"));
	TestTrue(TEXT("Content of a native host refuses by name"), LostHeader.StartsWith(TEXT("refused:")) && LostHeader.Contains(TEXT("named slot Header holds AreaHeader")));
	const FString InSlot = Fixture.Preview(TEXT("Content"), TEXT("/Script/UMG.EditableText"));
	TestTrue(TEXT("The content widget itself refuses and names its slot"), InSlot.StartsWith(TEXT("refused:")) && InSlot.Contains(TEXT("The slot is Body of Card")));
	const FString Declared = OldHost.Preview(TEXT("Body"), TEXT("/Script/UMG.Border"));
	TestTrue(TEXT("The slot declaration itself refuses"), Declared.StartsWith(TEXT("refused:")) && Declared.Contains(TEXT("the widget is the named slot Body")));

	// The content is part of the token.
	const FString Token = TokenOf(Fixture.Preview(TEXT("Card"), NewHost.Asset));
	Card->SetContentForSlot(TEXT("Body"), Fixture.Make<UTextBlock>(TEXT("Other"), false));
	TestTrue(TEXT("Another slot content makes the token stale"), HasCode(UTurboMCPEditToolset::EditTurboMCPWidgetClassReplace(Fixture.Asset, TEXT("Card"), NewHost.Asset, Token), TEXT("stale_preview")));
	Card->SetContentForSlot(TEXT("Body"), Content);
	// The compiler expects no guid of a widget that is outside the tree.
	Fixture.BP->WidgetVariableNameToGuidMap.Remove(TEXT("Other"));

	const FString Kept = Fixture.Edit(TEXT("Card"), NewHost.Asset);
	AddInfo(Kept);
	const UUserWidget* NewCard = Cast<UUserWidget>(Fixture.Find(TEXT("Card")));
	TestTrue(TEXT("The content moves to the same slot of the new class"), Kept.StartsWith(TEXT("edited:")) && NewCard && NewCard->GetClass() == NewHost.BP->GeneratedClass
		&& NewCard->GetContentForSlot(TEXT("Body")) == Content && Fixture.Find(TEXT("Content")) == Content);
	TestTrue(TEXT("One undo runs"), GEditor->UndoTransaction());
	TestTrue(TEXT("The undo restores the host and its content"), Fixture.Find(TEXT("Card")) == Card && Card->GetContentForSlot(TEXT("Body")) == Content);
	TestTrue(TEXT("The edit applies again"), Fixture.Edit(TEXT("Card"), NewHost.Asset).StartsWith(TEXT("edited:")));
	Fixture.Compile();
	NewCard = Cast<UUserWidget>(Fixture.Find(TEXT("Card")));
	TestTrue(TEXT("The compile keeps the content"), Fixture.IsCompiled() && NewCard && NewCard->GetContentForSlot(TEXT("Body")) == Content);

	// An initialized user widget points to the widgets of its own tree. These pointers are not authored values.
	auto PlaceLive = [&](const TCHAR* Name)
	{
		// The typed constructor initializes the widget, but not inside a tree that has the archetype flag.
		Fixture.BP->WidgetTree->ClearFlags(RF_ArchetypeObject);
		UUserWidget* Live = Fixture.BP->WidgetTree->ConstructWidget<UUserWidget>(OldHost.BP->GeneratedClass.Get(), Name);
		Live->bIsVariable = true;
		Fixture.BP->WidgetVariableNameToGuidMap.Add(Live->GetFName(), FGuid::NewGuid());
		Fixture.Root->AddChildToVerticalBox(Live);
		const FObjectProperty* Caption = FindFProperty<FObjectProperty>(Live->GetClass(), TEXT("Caption"));
		const bool bTemplate = Live->IsTemplate();
		AddInfo(FString::Printf(TEXT("%s: template %d, tree %s, caption property %d"), Name, bTemplate, *GetNameSafe(Live->WidgetTree), Caption != nullptr));
		TestTrue(TEXT("The fixture has a live inner widget"), Live->WidgetTree && Caption && Caption->GetObjectPropertyValue_InContainer(Live));
		return Live;
	};
	PlaceLive(TEXT("Live"));
	const FString LiveEdit = Fixture.Edit(TEXT("Live"), OtherHost.Asset);
	AddInfo(LiveEdit);
	UUserWidget* Filled = PlaceLive(TEXT("Filled"));
	Filled->SetContentForSlot(TEXT("Body"), Fixture.Make<UTextBlock>(TEXT("Inner"), false));
	const FString LiveSlot = Fixture.Preview(TEXT("Filled"), NewHost.Asset);
	TestTrue(TEXT("Slot content inside a live inner tree refuses by name"), LiveSlot.StartsWith(TEXT("refused:")) && LiveSlot.Contains(TEXT("named slot Body holds Inner"))
		&& LiveSlot.Contains(TEXT("live inner tree")));
	Fixture.Root->RemoveChild(Filled);
	Fixture.BP->WidgetVariableNameToGuidMap.Remove(TEXT("Filled"));
	Fixture.BP->WidgetVariableNameToGuidMap.Remove(TEXT("Inner"));
	TestTrue(TEXT("The inner widgets do not block a user widget"), LiveEdit.StartsWith(TEXT("edited:")) && Fixture.Find(TEXT("Live"))->GetClass() == OtherHost.BP->GeneratedClass);
	Fixture.Compile();
	TestTrue(TEXT("The replaced user widget compiles"), Fixture.IsCompiled());
	return !HasAnyErrors();
}

// Widget animations: the tracks of the replaced widget and of the slots of its children.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetClassReplaceAnimationTest,
	"TurboMCP.Widget.ClassReplaceAnimations", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPWidgetClassReplaceAnimationTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetClassReplaceTest;
	FFixture Fixture;
	if (!TestNotNull(TEXT("Widget fixture"), Fixture.Root)) return false;
	UTextBlock* Title = Fixture.Place<UTextBlock>(TEXT("Title"), true);
	Fixture.Place<UTextBlock>(TEXT("Tinted"), true);
	Fixture.Place<UTextBlock>(TEXT("Marked"), true);
	const FAnimated Fade = Fixture.Animate(TEXT("Fade"), Title);
	UMovieSceneFloatTrack* Opacity = Fade.MovieScene->AddTrack<UMovieSceneFloatTrack>(Fade.Guid);
	Opacity->SetPropertyNameAndPath(TEXT("RenderOpacity"), TEXT("RenderOpacity"));
	const FAnimated Tint = Fixture.Animate(TEXT("Tint"), Fixture.Find(TEXT("Tinted")));
	Tint.MovieScene->AddTrack<UMovieSceneColorTrack>(Tint.Guid)->SetPropertyNameAndPath(TEXT("ColorAndOpacity"), TEXT("ColorAndOpacity"));
	const FAnimated Mark = Fixture.Animate(TEXT("Mark"), Fixture.Find(TEXT("Marked")));
	Mark.MovieScene->AddTrack<UMovieSceneEventTrack>(Mark.Guid);
	Fixture.Compile();
	const FString EditableText = TEXT("/Script/UMG.EditableText");

	const FString NoProperty = Fixture.Preview(TEXT("Tinted"), EditableText);
	AddInfo(NoProperty);
	TestTrue(TEXT("A track without a matching property refuses with its animation"), NoProperty.StartsWith(TEXT("refused:")) && NoProperty.Contains(TEXT("animation Tint of the widget, track ColorAndOpacity"))
		&& HasCode(NoProperty, TEXT("widget_class_incompatible")));
	const FString UnknownTrack = Fixture.Preview(TEXT("Marked"), EditableText);
	TestTrue(TEXT("A track of an unchecked class refuses"), UnknownTrack.StartsWith(TEXT("refused:")) && UnknownTrack.Contains(TEXT("(MovieSceneEventTrack): this tool cannot check")));

	const FString Token = TokenOf(Fixture.Preview(TEXT("Title"), EditableText));
	Opacity->SetPropertyNameAndPath(TEXT("ToolTipText"), TEXT("ToolTipText"));
	TestTrue(TEXT("A changed track makes the token stale"), HasCode(UTurboMCPEditToolset::EditTurboMCPWidgetClassReplace(Fixture.Asset, TEXT("Title"), EditableText, Token), TEXT("stale_preview")));
	Opacity->SetPropertyNameAndPath(TEXT("RenderOpacity"), TEXT("RenderOpacity"));
	const FString Kept = Fixture.Edit(TEXT("Title"), EditableText);
	AddInfo(Kept);
	const FMovieScenePossessable* Animated = Fade.MovieScene->FindPossessable(Fade.Guid);
	TestTrue(TEXT("The edit keeps the track and updates the recorded class"), Kept.StartsWith(TEXT("edited:")) && Fade.MovieScene->FindBinding(Fade.Guid)->GetTracks().Contains(Opacity)
		&& Animated->GetLoadedPossessedObjectClass() == UEditableText::StaticClass());
	TestTrue(TEXT("One undo runs"), GEditor->UndoTransaction());
	Animated = Fade.MovieScene->FindPossessable(Fade.Guid);
	TestTrue(TEXT("The undo restores the recorded class"), Fixture.Find(TEXT("Title")) == Title && Animated->GetLoadedPossessedObjectClass() == UTextBlock::StaticClass());

	// An animation of a child slot depends on the slot class of the new panel.
	const FAnimated Slide = Fixture.Animate(TEXT("Slide"), Title, Title->Slot);
	Slide.MovieScene->AddTrack<UMovieSceneMarginTrack>(Slide.Guid)->SetPropertyNameAndPath(TEXT("Padding"), TEXT("Padding"));
	const FString LostSlot = Fixture.Preview(*Fixture.Root->GetName(), TEXT("/Script/UMG.CanvasPanel"));
	AddInfo(LostSlot);
	TestTrue(TEXT("An animated slot value without a match refuses"), LostSlot.StartsWith(TEXT("refused:")) && LostSlot.Contains(TEXT("animation Slide of the slot of child Title, track Padding")));
	const FString KeptSlot = Fixture.Edit(*Fixture.Root->GetName(), TEXT("/Script/UMG.HorizontalBox"));
	AddInfo(KeptSlot);
	TestTrue(TEXT("An animated slot value with a match is kept"), KeptSlot.StartsWith(TEXT("edited:")) && KeptSlot.Contains(TEXT("\"outcome\": \"changed\""))
		&& Slide.MovieScene->FindPossessable(Slide.Guid)->GetLoadedPossessedObjectClass() == UHorizontalBoxSlot::StaticClass());
	Fixture.Compile();
	TestTrue(TEXT("The animated widgets compile"), Fixture.IsCompiled());
	return !HasAnyErrors();
}

// A list has no structural equivalent outside the list views: the refusal names the losses and the safe steps.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetClassReplaceDataViewTest,
	"TurboMCP.Widget.ClassReplaceDataViews", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPWidgetClassReplaceDataViewTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetClassReplaceTest;
	FFixture Fixture;
	if (!TestNotNull(TEXT("Widget fixture"), Fixture.Root)) return false;
	Fixture.Compile();
	// No compile after this point: a list without an entry class does not compile, and the preview does not need one.
	Fixture.Place<UListView>(TEXT("Items"), true);
	Fixture.Place<UTileView>(TEXT("Tiles"), true);
	Fixture.Place<UDynamicEntryBox>(TEXT("Entries"), true);
	const FString EntryBox = TEXT("/Script/UMG.DynamicEntryBox");
	for (const TCHAR* Name : {TEXT("Items"), TEXT("Tiles")})
	{
		const FString Refused = Fixture.Preview(Name, EntryBox);
		AddInfo(Refused);
		TestTrue(FString(Name) + TEXT(": the refusal names each loss"), Refused.StartsWith(TEXT("refused:")) && HasCode(Refused, TEXT("widget_replace_unsafe"))
			&& Refused.Contains(TEXT("list items:")) && Refused.Contains(TEXT("selection and scroll position")) && Refused.Contains(TEXT("entry widgets (")));
		TestTrue(FString(Name) + TEXT(": the refusal gives the safe steps"), Refused.Contains(FString::Printf(TEXT("Safe steps: 1. Keep %s"), Name)) && Refused.Contains(TEXT("BP_CreateEntry")));
	}
	const FString Reverse = Fixture.Preview(TEXT("Entries"), TEXT("/Script/UMG.ListView"));
	TestTrue(TEXT("An entry box into a list refuses"), Reverse.StartsWith(TEXT("refused:")) && Reverse.Contains(TEXT("entry widgets: game code makes them")));
	const FString SameFamily = Fixture.Preview(TEXT("Items"), TEXT("/Script/UMG.TileView"));
	AddInfo(SameFamily);
	TestTrue(TEXT("A list into a tile view is planned"), SameFamily.StartsWith(TEXT("preview:")));
	return !HasAnyErrors();
}

// Designer property bindings, binding functions and the bindings of a viewmodel extension.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetClassReplaceBindingTest,
	"TurboMCP.Widget.ClassReplaceBindings", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPWidgetClassReplaceBindingTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetClassReplaceTest;
	FFixture Fixture;
	if (!TestNotNull(TEXT("Widget fixture"), Fixture.Root)) return false;
	Fixture.Place<UTextBlock>(TEXT("Title"), true);
	Fixture.Place<UTextBlock>(TEXT("Header"), true);
	Fixture.Place<UTextBlock>(TEXT("Mirror"), true);
	Fixture.Compile();
	const FString EditableText = TEXT("/Script/UMG.EditableText");
	auto Bind = [&Fixture](const TCHAR* Widget, const TCHAR* Property) -> FDelegateEditorBinding&
	{
		FDelegateEditorBinding& Binding = Fixture.BP->Bindings.AddDefaulted_GetRef();
		Binding.ObjectName = Widget;
		Binding.PropertyName = Property;
		Binding.Kind = EBindingKind::Function;
		return Binding;
	};

	// The binding function is found by name. The property decides: the new class must have the same bindable delegate.
	Bind(TEXT("Title"), TEXT("Text")).FunctionName = TEXT("GetTitleText");
	const FString Kept = Fixture.Preview(TEXT("Title"), EditableText);
	AddInfo(Kept);
	TestTrue(TEXT("A binding function is kept"), Kept.StartsWith(TEXT("preview:")) && Kept.Contains(TEXT("designer binding Text -> GetTitleText: kept")));
	Fixture.BP->Bindings.Last().Kind = EBindingKind::Property;
	TestTrue(TEXT("Another binding kind makes the token stale"), HasCode(UTurboMCPEditToolset::EditTurboMCPWidgetClassReplace(Fixture.Asset, TEXT("Title"), EditableText, TokenOf(Kept)), TEXT("stale_preview")));
	Fixture.BP->Bindings.Last().Kind = EBindingKind::Function;
	Bind(TEXT("Title"), TEXT("ColorAndOpacity")).FunctionName = TEXT("GetTitleColor");
	const FString Lost = Fixture.Preview(TEXT("Title"), EditableText);
	AddInfo(Lost);
	TestTrue(TEXT("A binding function without a bindable property refuses"), Lost.StartsWith(TEXT("refused:")) && Lost.Contains(TEXT("designer binding ColorAndOpacity -> GetTitleColor"))
		&& HasCode(Lost, TEXT("widget_class_incompatible")));
	Fixture.BP->Bindings.Reset();

	// A property binding of another widget that reads a member of the replaced widget.
	const FProperty* TitleVariable = Fixture.BP->SkeletonGeneratedClass->FindPropertyByName(TEXT("Title"));
	if (!TestNotNull(TEXT("Title variable"), TitleVariable)) return false;
	auto Read = [&](const TCHAR* Member)
	{
		TArray<FFieldVariant> Chain;
		Chain.Add(FFieldVariant(TitleVariable));
		Chain.Add(FFieldVariant(UTextBlock::StaticClass()->FindPropertyByName(Member)));
		return FEditorPropertyPath(Chain);
	};
	FDelegateEditorBinding& Mirror = Bind(TEXT("Mirror"), TEXT("Text"));
	Mirror.Kind = EBindingKind::Property;
	Mirror.SourcePath = Read(TEXT("Text"));
	const FString LostMember = Fixture.Preview(TEXT("Title"), EditableText);
	AddInfo(LostMember);
	TestTrue(TEXT("A binding that reads a member of the old class refuses"), LostMember.StartsWith(TEXT("refused:")) && LostMember.Contains(TEXT("designer binding of Mirror.Text reads the widget"))
		&& LostMember.Contains(TEXT("does not inherit the member Text")));
	Mirror.SourcePath = Read(TEXT("ToolTipText"));
	const FString KeptMember = Fixture.Preview(TEXT("Title"), EditableText);
	TestTrue(TEXT("A binding that reads an inherited member is kept"), KeptMember.StartsWith(TEXT("preview:")) && KeptMember.Contains(TEXT("designer binding of Mirror.Text reads the widget")));
	Fixture.BP->Bindings.Reset();

	// The viewmodel module is optional for the plugin, so the fixture uses reflection. The test project loads the module.
	UClass* ExtensionClass = LoadClass<UWidgetBlueprintExtension>(nullptr, TEXT("/Script/ModelViewViewModelBlueprint.MVVMWidgetBlueprintExtension_View"));
	UClass* ViewClass = LoadClass<UObject>(nullptr, TEXT("/Script/ModelViewViewModelBlueprint.MVVMBlueprintView"));
	const FObjectProperty* ViewProperty = ExtensionClass ? FindFProperty<FObjectProperty>(ExtensionClass, TEXT("BlueprintView")) : nullptr;
	const FProperty* ViewBindings = ViewClass ? ViewClass->FindPropertyByName(TEXT("Bindings")) : nullptr;
	if (!TestTrue(TEXT("The viewmodel editor module is loaded"), ViewProperty && ViewBindings)) return false;
	UWidgetBlueprintExtension* Extension = UWidgetBlueprintExtension::RequestExtension(Fixture.BP, ExtensionClass);
	UObject* View = NewObject<UObject>(Extension, ViewClass, NAME_None, RF_Transactional);
	ViewProperty->SetObjectPropertyValue_InContainer(Extension, View);
	auto ViewPath = [&](const TCHAR* Paths)
	{
		const FString Text = FString::Printf(TEXT("((SourcePath=(%sWidgetName=\"Title\",Source=Widget)))"), Paths);
		return ViewBindings->ImportText_InContainer(*Text, View, View, PPF_None) != nullptr;
	};
	TestTrue(TEXT("Viewmodel fixture"), ViewPath(TEXT("Paths=((BindingReference=(MemberParent=\"/Script/CoreUObject.Class'/Script/UMG.Widget'\",MemberName=\"RenderOpacity\"),BindingKind=Property)),")));
	const FString KeptView = Fixture.Preview(TEXT("Title"), EditableText);
	AddInfo(KeptView);
	TestTrue(TEXT("A viewmodel binding of an inherited member is kept"), KeptView.StartsWith(TEXT("preview:")) && KeptView.Contains(TEXT("uses RenderOpacity: kept")));
	TestTrue(TEXT("Viewmodel fixture"), ViewPath(TEXT("Paths=((BindingReference=(MemberParent=\"/Script/CoreUObject.Class'/Script/UMG.TextBlock'\",MemberName=\"Text\"),BindingKind=Property)),")));
	const FString LostView = Fixture.Preview(TEXT("Title"), EditableText);
	AddInfo(LostView);
	TestTrue(TEXT("A viewmodel binding of a member of the old class refuses"), LostView.StartsWith(TEXT("refused:")) && LostView.Contains(TEXT("MVVMWidgetBlueprintExtension_View uses Text")));
	TestTrue(TEXT("A changed viewmodel binding makes the token stale"), TokenOf(KeptView).Len() == 32
		&& UTurboMCPEditToolset::EditTurboMCPWidgetClassReplace(Fixture.Asset, TEXT("Title"), EditableText, TokenOf(KeptView)).StartsWith(TEXT("refused:")));
	TestTrue(TEXT("Viewmodel fixture"), ViewPath(TEXT("")));
	const FString WholeWidget = Fixture.Preview(TEXT("Title"), EditableText);
	TestTrue(TEXT("A viewmodel binding of the widget itself refuses"), WholeWidget.StartsWith(TEXT("refused:")) && WholeWidget.Contains(TEXT("names the widget 1 times")));
	return !HasAnyErrors();
}

// Accepted conversions: a CommonUI class, and a child Blueprint of the placed Blueprint class.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetClassReplaceChildClassTest,
	"TurboMCP.Widget.ClassReplaceChildClasses", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPWidgetClassReplaceChildClassTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetClassReplaceTest;
	FModuleManager::Get().LoadModule(TEXT("CommonUI"));
	FFixture Parent;
	if (!TestNotNull(TEXT("Parent fixture"), Parent.Root)) return false;
	FEdGraphPinType IntType;
	IntType.PinCategory = UEdGraphSchema_K2::PC_Int;
	TestTrue(TEXT("Parent variable"), FBlueprintEditorUtils::AddMemberVariable(Parent.BP, TEXT("Level"), IntType));
	FBlueprintEditorUtils::SetBlueprintOnlyEditableFlag(Parent.BP, TEXT("Level"), false);
	Parent.Compile();
	FFixture Middle(Parent.BP->GeneratedClass);
	Middle.Compile();
	FFixture Child(Middle.BP->GeneratedClass);
	Child.Compile();
	FFixture Fixture;
	if (!TestTrue(TEXT("Child fixtures"), Child.Root && Fixture.Root && Child.IsCompiled())) return false;
	UTextBlock* Title = Fixture.Place<UTextBlock>(TEXT("Title"), true);
	Title->SetText(FText::FromString(TEXT("Hello")));
	Title->SetColorAndOpacity(FSlateColor(FLinearColor(1.f, 0.f, 0.f)));
	UUserWidget* Card = Fixture.Place<UUserWidget>(TEXT("Card"), true, Parent.BP->GeneratedClass);
	const FIntProperty* Level = FindFProperty<FIntProperty>(Parent.BP->GeneratedClass, TEXT("Level"));
	if (!TestNotNull(TEXT("Level property"), Level)) return false;
	Level->SetPropertyValue_InContainer(Card, 5);
	Fixture.Compile();
	UK2Node_VariableGet* ReadLevel = Fixture.AddNode<UK2Node_VariableGet>([&Parent](UK2Node_VariableGet* Node) { Node->VariableReference.SetExternalMember(TEXT("Level"), Parent.BP->GeneratedClass); });
	Fixture.AddGetter(TEXT("Card"))->MakeLinkTo(ReadLevel->FindPinChecked(UEdGraphSchema_K2::PN_Self));

	const FString CommonEdit = Fixture.Edit(TEXT("Title"), TEXT("/Script/CommonUI.CommonTextBlock"));
	AddInfo(CommonEdit);
	const UTextBlock* Common = Cast<UTextBlock>(Fixture.Find(TEXT("Title")));
	TestTrue(TEXT("A text block becomes a CommonUI text block with its values"), CommonEdit.StartsWith(TEXT("edited:")) && Common && Common != Title
		&& Common->GetText().ToString() == TEXT("Hello") && Common->GetColorAndOpacity() == Title->GetColorAndOpacity());

	const FString ChildEdit = Fixture.Edit(TEXT("Card"), Child.Asset);
	AddInfo(ChildEdit);
	const UWidget* NewCard = Fixture.Find(TEXT("Card"));
	TestTrue(TEXT("A grandchild Blueprint keeps the value that the parent Blueprint declares"), ChildEdit.StartsWith(TEXT("edited:")) && NewCard
		&& NewCard->GetClass() == Child.BP->GeneratedClass && Level->GetPropertyValue_InContainer(NewCard) == 5);
	Fixture.Compile();
	TestTrue(TEXT("The accepted conversions compile"), Fixture.IsCompiled());

	// The other direction loses nothing here, but the graph node names a class that the new class is not a child of.
	FFixture Unrelated;
	Unrelated.Compile();
	const FString Refused = Fixture.Preview(TEXT("Card"), Unrelated.Asset);
	AddInfo(Refused);
	TestTrue(TEXT("An unrelated Blueprint refuses and names the value"), Refused.StartsWith(TEXT("refused:")) && Refused.Contains(TEXT("Level")));
	return !HasAnyErrors();
}

// A failure after the new widget enters the tree and before the content moves, with and without a host undo capture.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetClassReplaceMidwayFailureTest,
	"TurboMCP.Widget.ClassReplaceMidwayFailure", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPWidgetClassReplaceMidwayFailureTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPWidgetClassReplaceTest;
	FFixture Fixture;
	if (!TestNotNull(TEXT("Widget fixture"), Fixture.Root)) return false;
	UHorizontalBox* Row = Fixture.Place<UHorizontalBox>(TEXT("Row"), true);
	UTextBlock* First = Fixture.Make<UTextBlock>(TEXT("First"), false);
	UTextBlock* Second = Fixture.Make<UTextBlock>(TEXT("Second"), false);
	Row->AddChildToHorizontalBox(First);
	Row->AddChildToHorizontalBox(Second);
	UPanelSlot* const RowSlot = Row->Slot;
	Fixture.Compile();
	Fixture.Package->SetDirtyFlag(false);
	const FString StackBox = TEXT("/Script/UMG.VerticalBox");
	const FString TreeBefore = UTurboMCPReadToolset::ReadTurboMCPWidgetTree(Fixture.Asset);
	auto TestRestored = [&](const TCHAR* What)
	{
		TestTrue(What, Fixture.Find(TEXT("Row")) == Row && Row->Slot == RowSlot && RowSlot->Content == Row && Row->GetChildAt(0) == First && Row->GetChildAt(1) == Second
			&& UTurboMCPReadToolset::ReadTurboMCPWidgetTree(Fixture.Asset) == TreeBefore);
	};

	TurboMCPWidgetClassReplace::bFailNextEditMidwayForTest = true;
	const FString Failed = Fixture.Edit(TEXT("Row"), StackBox);
	AddInfo(Failed);
	TestTrue(TEXT("The failure reports a complete rollback"), Failed.StartsWith(TEXT("failed:")) && Failed.Contains(TEXT("\"rollback\": \"complete\""))
		&& Failed.Contains(TEXT("test failpoint in the middle of the edit")));
	TestRestored(TEXT("The rollback restores the panel and its children"));
	TestFalse(TEXT("The rollback restores the clean package"), Fixture.Package->IsDirty());

#if TURBOMCP_UE59_OR_LATER
	const TStrongObjectPtr<UTransBuffer> Capture = MakeCaptureBuffer();
	TurboMCPWidgetClassReplace::bFailNextEditMidwayForTest = true;
	bool bError = false;
	const FString Captured = Fixture.EditInCapture(TEXT("Row"), StackBox, Capture.Get(), bError);
	AddInfo(Captured);
	TestTrue(TEXT("The failure inside the capture reaches the caller"), Captured.Contains(TEXT("failed:")) && Captured.Contains(TEXT("test failpoint in the middle of the edit"))
		&& !Captured.Contains(TEXT("rollback\\\": \\\"complete")));
	// The registry escapes the line break of the answer.
	TestTrue(TEXT("The answer asks for the undo of the host"), Captured.Contains(FString(TEXT("\\n")) + TurboMCPTransactionGuard::HostUndoNote));
	TestTrue(TEXT("The capture has one closed step"), Capture->GetQueueLength() == 1 && !Capture->IsActive());
	TestTrue(TEXT("One host undo runs"), HostUndo(Capture.Get()));
	TestRestored(TEXT("The host undo restores the panel and its children"));
#endif
	return !HasAnyErrors();
}
#endif
