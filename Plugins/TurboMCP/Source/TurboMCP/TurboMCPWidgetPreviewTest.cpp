// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Tools/TurboMCPToolsets.h"

#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/CanvasPanel.h"
#include "Components/NamedSlot.h"
#include "Components/TextBlock.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphNode_Comment.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_Event.h"
#include "K2Node_FunctionEntry.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/AutomationTest.h"
#include "Misc/OutputDeviceRedirector.h"
#include "Misc/ScopeExit.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "WidgetBlueprint.h"
#include "WidgetBlueprintEditorSubsystem.h"
#include "TurboMCPTestAssets.h"

namespace
{
/** Counts the log lines that the fixture script writes. The log is outside the widget, so it survives the preview. */
class FMarkerCounter final : public FOutputDevice
{
public:
	explicit FMarkerCounter(const FString& InMarker) : Marker(InMarker) { GLog->AddOutputDevice(this); }
	virtual ~FMarkerCounter() override { GLog->RemoveOutputDevice(this); }
	virtual void Serialize(const TCHAR* Text, ELogVerbosity::Type, const FName&) override
	{
		if (FCString::Strstr(Text, *(Marker + TEXT("_Construct")))) ++Constructed;
		if (FCString::Strstr(Text, *(Marker + TEXT("_Callback")))) ++Called;
	}
	void Reset() { Constructed = Called = 0; }

	int32 Constructed = 0;
	int32 Called = 0;

private:
	FString Marker;
};

UPackage* MakeFixturePackage(const TCHAR* Prefix)
{
	return CreatePackage(*(TEXT("/Game/Tests/") + FString(Prefix) + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
}

void RetireBlueprint(UBlueprint* Blueprint)
{
	if (Blueprint)
	{
		Blueprint->ClearFlags(RF_Public | RF_Standalone);
		Blueprint->GetOutermost()->SetDirtyFlag(false);
	}
}

/** Links one LogString call after an execution output. */
void AddLogCall(UEdGraph* Graph, UEdGraphPin* Then, const FString& Text)
{
	UK2Node_CallFunction* Call = NewObject<UK2Node_CallFunction>(Graph);
	Call->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(
		GET_FUNCTION_NAME_CHECKED(UKismetSystemLibrary, LogString)));
	Graph->AddNode(Call, false, false);
	Call->CreateNewGuid();
	Call->AllocateDefaultPins();
	Call->FindPinChecked(TEXT("InString"))->DefaultValue = Text;
	Then->MakeLinkTo(Call->GetExecPin());
}

/** Gives the share of pixels where the red channel, or the blue channel, clearly dominates. */
bool MeasureColours(const FString& Answer, double& OutRed, double& OutBlue)
{
	FString Path;
	FImage Image;
	if (!Answer.Split(TEXT("\nimage: "), nullptr, &Path))
	{
		return false;
	}
	int32 LineEnd = INDEX_NONE;
	if (Path.FindChar(TEXT('\n'), LineEnd))
	{
		Path.LeftInline(LineEnd);
	}
	Path.TrimStartAndEndInline();
	const bool bLoaded = FImageUtils::LoadImage(*Path, Image);
	IFileManager::Get().Delete(*Path);
	if (!bLoaded || Image.Format != ERawImageFormat::BGRA8)
	{
		return false;
	}
	const TArrayView64<const FColor> Pixels = Image.AsBGRA8();
	int64 Red = 0;
	int64 Blue = 0;
	for (const FColor& Pixel : Pixels)
	{
		Red += Pixel.R > Pixel.B + 40 && Pixel.R > Pixel.G + 40;
		Blue += Pixel.B > Pixel.R + 40 && Pixel.B > Pixel.G + 40;
	}
	OutRed = double(Red) / FMath::Max<int64>(Pixels.Num(), 1);
	OutBlue = double(Blue) / FMath::Max<int64>(Pixels.Num(), 1);
	return true;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPWidgetPreviewExecutionTest, "TurboMCP.Widget.PreviewExecution",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPWidgetPreviewExecutionTest::RunTest(const FString& Parameters)
{
	const FTurboMCPTestAssets TestAssets;
	UPackage* Package = MakeFixturePackage(TEXT("PreviewExecution_"));
	UWidgetBlueprint* Widget = UWidgetBlueprintEditorSubsystem::CreateWidgetBlueprint(Package, TEXT("WBP_PreviewExecution"),
		BPTYPE_Normal, UUserWidget::StaticClass(), UCanvasPanel::StaticClass(), TEXT("TurboMCPPreview"), false);
	if (!TestNotNull(TEXT("fixture widget"), Widget))
	{
		return false;
	}
	ON_SCOPE_EXIT { RetireBlueprint(Widget); };
	const FString Marker = TEXT("TMCPProbe") + FGuid::NewGuid().ToString(EGuidFormats::Digits);

	UEdGraph* Events = FBlueprintEditorUtils::CreateNewGraph(Widget, TEXT("ProbeEvents"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
	FBlueprintEditorUtils::AddUbergraphPage(Widget, Events);
	UK2Node_Event* Construct = NewObject<UK2Node_Event>(Events);
	Construct->EventReference.SetExternalMember(TEXT("Construct"), UUserWidget::StaticClass());
	Construct->bOverrideFunction = true;
	Events->AddNode(Construct, false, false);
	Construct->CreateNewGuid();
	Construct->AllocateDefaultPins();
	AddLogCall(Events, Construct->FindPinChecked(UEdGraphSchema_K2::PN_Then), Marker + TEXT("_Construct"));
	for (const TCHAR* Name : {TEXT("ProbeCallback"), TEXT("ProbeWithArgument")})
	{
		UEdGraph* Graph = FBlueprintEditorUtils::CreateNewGraph(Widget, Name, UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
		FBlueprintEditorUtils::AddFunctionGraph<UClass>(Widget, Graph, /*bIsUserCreated=*/true, nullptr);
		TArray<UK2Node_FunctionEntry*> Entries;
		Graph->GetNodesOfClass(Entries);
		if (!TestEqual(TEXT("function entry"), Entries.Num(), 1))
		{
			return false;
		}
		if (FCString::Strcmp(Name, TEXT("ProbeWithArgument")) == 0)
		{
			FEdGraphPinType Type;
			Type.PinCategory = UEdGraphSchema_K2::PC_Int;
			Entries[0]->CreateUserDefinedPin(TEXT("Value"), Type, EGPD_Output);
		}
		AddLogCall(Graph, Entries[0]->FindPinChecked(UEdGraphSchema_K2::PN_Then), Marker + TEXT("_Callback"));
	}
	for (const TPair<FName, FName>& Variable : {TPair<FName, FName>(TEXT("ProbeTag"), UEdGraphSchema_K2::PC_Name), TPair<FName, FName>(TEXT("ProbeNote"), UEdGraphSchema_K2::PC_String)})
	{
		FEdGraphPinType Type;
		Type.PinCategory = Variable.Value;
		FBlueprintEditorUtils::AddMemberVariable(Widget, Variable.Key, Type);
	}
	FKismetEditorUtilities::CompileBlueprint(Widget, EBlueprintCompileOptions::SkipGarbageCollection);
	if (!TestEqual(TEXT("fixture compiles"), int32(Widget->Status), int32(BS_UpToDate)))
	{
		return false;
	}

	FMarkerCounter Counter(Marker);
	const FString Asset = Widget->GetPathName();
	const auto Preview = [&](const TCHAR* Function, const TCHAR* Execution)
	{
		GLog->Flush();
		Counter.Reset();
		const FString Answer = UTurboMCPLookToolset::LookTurboMCPWidgetPreview(Asset, FString(), Function, TEXT("64x64"), Execution);
		GLog->Flush();
		AddInfo(Answer);
		return Answer;
	};

	for (const TCHAR* Execution : {TEXT(""), TEXT("deny"), TEXT("yes")})
	{
		const FString Refused = Preview(TEXT("ProbeCallback"), Execution);
		TestTrue(FString::Printf(TEXT("Execution '%s' is refused"), Execution), Refused.StartsWith(TEXT("error:")));
		TestEqual(FString::Printf(TEXT("Execution '%s' constructs no widget"), Execution), Counter.Constructed, 0);
		TestEqual(FString::Printf(TEXT("Execution '%s' calls no function"), Execution), Counter.Called, 0);
	}

	const FString Allowed = Preview(TEXT("ProbeCallback"), TEXT("allow"));
	TestEqual(TEXT("allow constructs the widget one time"), Counter.Constructed, 1);
	TestEqual(TEXT("allow calls the function one time"), Counter.Called, 1);
	TestTrue(TEXT("the answer names the called function"), Allowed.Contains(TEXT("function: called 'ProbeCallback'")));
	TestTrue(TEXT("the answer states that project code ran without isolation"),
		Allowed.Contains(TEXT("execution: allow")) && Allowed.Contains(TEXT("not sandboxed or reversible")));

	const FString WithArgument = Preview(TEXT("ProbeWithArgument"), TEXT("allow"));
	TestEqual(TEXT("a function with an argument is not called"), Counter.Called, 0);
	TestTrue(TEXT("the refusal is explicit"), WithArgument.StartsWith(TEXT("partial:"))
		&& WithArgument.Contains(TEXT("'ProbeWithArgument' takes 1 parameter(s)")));

	// Without a length check, a long name stops the editor.
	const FString Long = FString::ChrN(1100, TEXT('a'));
	const auto Sample = [&](const FString& Json) { return UTurboMCPLookToolset::LookTurboMCPWidgetPreview(Asset, Json, FString(), TEXT("64x64"), TEXT("allow")); };
	const FString LongKey = Sample(FString::Printf(TEXT("{\"%s\":\"1\"}"), *Long));
	TestTrue(TEXT("a long variable name is refused: ") + LongKey.Left(300), LongKey.StartsWith(TEXT("error:")) && LongKey.Contains(TEXT("too long")));
	const FString LongValue = Sample(FString::Printf(TEXT("{\"ProbeTag\":\"%s\",\"ProbeNote\":\"%s\"}"), *Long, *Long));
	TestTrue(TEXT("a long name value is refused and a long string is set: ") + LongValue.Left(600), LongValue.Contains(TEXT("sample values: 1 set, 1 refused"))
		&& LongValue.Contains(TEXT("could not set 'ProbeTag'")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPNestedWidgetReadTest, "TurboMCP.Widget.NestedTreeRead",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPNestedWidgetReadTest::RunTest(const FString& Parameters)
{
	const FTurboMCPTestAssets TestAssets;
	TArray<UWidgetBlueprint*> Widgets;
	ON_SCOPE_EXIT { for (UWidgetBlueprint* Widget : Widgets) RetireBlueprint(Widget); };
	const auto MakeWidget = [&](const TCHAR* Name, UClass* Parent, UClass* Root)
	{
		UWidgetBlueprint* Widget = UWidgetBlueprintEditorSubsystem::CreateWidgetBlueprint(MakeFixturePackage(TEXT("Nested_")), Name,
			BPTYPE_Normal, Parent, Root, TEXT("TurboMCPNested"), false);
		if (Widget) Widgets.Add(Widget);
		return Widget;
	};
	UWidgetBlueprint* Child = MakeWidget(TEXT("WBP_NestedChild"), UUserWidget::StaticClass(), UCanvasPanel::StaticClass());
	if (!TestNotNull(TEXT("child widget"), Child))
	{
		return false;
	}
	UNamedSlot* Slot = Child->WidgetTree->ConstructWidget<UNamedSlot>(UNamedSlot::StaticClass(), TEXT("ChildSlot"));
	CastChecked<UCanvasPanel>(Child->WidgetTree->RootWidget)->AddChildToCanvas(Slot);
	// The compiler needs a variable identity for each widget of the tree.
	Child->OnVariableAdded(Slot->GetFName());
	FKismetEditorUtilities::CompileBlueprint(Child, EBlueprintCompileOptions::SkipGarbageCollection);

	UWidgetBlueprint* Host = MakeWidget(TEXT("WBP_NestedHost"), UUserWidget::StaticClass(), UCanvasPanel::StaticClass());
	if (!TestNotNull(TEXT("host widget"), Host))
	{
		return false;
	}
	UCanvasPanel* HostRoot = CastChecked<UCanvasPanel>(Host->WidgetTree->RootWidget);
	UUserWidget* Nested = Host->WidgetTree->ConstructWidget<UUserWidget>(Child->GeneratedClass.Get(), TEXT("NestedChild"));
	HostRoot->AddChildToCanvas(Nested);
	UTextBlock* After = Host->WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("AfterNested"));
	HostRoot->AddChildToCanvas(After);
	UTextBlock* Content = Host->WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("SlottedLabel"));
	// The transient tree of a new design widget is empty and hides the slot. A loaded asset has no such tree.
	Nested->WidgetTree = nullptr;
	Nested->SetContentForSlot(TEXT("ChildSlot"), Content);
	// The engine tree is the oracle: the host owns the slot content and shows it below the nested widget.
	TestEqual(TEXT("the engine binds the content to the nested slot"), Nested->GetContentForSlot(TEXT("ChildSlot")), static_cast<UWidget*>(Content));

	const FString Tree = UTurboMCPReadToolset::ReadTurboMCPWidgetTree(Host->GetPathName());
	AddInfo(Tree);
	const auto Indent = [&Tree](const TCHAR* Name)
	{
		TArray<FString> Lines;
		Tree.ParseIntoArrayLines(Lines);
		const FString Prefix = FString::Printf(TEXT("(widget %s "), Name);
		for (int32 Index = 0; Index < Lines.Num(); ++Index)
		{
			const FString Text = Lines[Index].TrimStart();
			if (Text.StartsWith(Prefix))
			{
				return FIntPoint(Index, Lines[Index].Len() - Text.Len());
			}
		}
		return FIntPoint(INDEX_NONE, INDEX_NONE);
	};
	const FIntPoint RootAt = Indent(*HostRoot->GetName());
	const FIntPoint NestedAt = Indent(TEXT("NestedChild"));
	const FIntPoint ContentAt = Indent(TEXT("SlottedLabel"));
	const FIntPoint AfterAt = Indent(TEXT("AfterNested"));
	TestTrue(TEXT("the reader shows each host widget"), RootAt.X != INDEX_NONE && NestedAt.X != INDEX_NONE
		&& ContentAt.X != INDEX_NONE && AfterAt.X != INDEX_NONE);
	TestTrue(TEXT("the lines follow the engine order"), RootAt.X < NestedAt.X && NestedAt.X < ContentAt.X && ContentAt.X < AfterAt.X);
	TestTrue(TEXT("the slot content is one level below the nested widget"), RootAt.Y < NestedAt.Y && NestedAt.Y < ContentAt.Y && AfterAt.Y == NestedAt.Y);

	// The Blueprint description has a second tree reader. It names the slot.
	const FString Load = UTurboMCPReadToolset::ReadTurboMCPBlueprintLoad(Host->GetPathName(), TEXT("full"));
	TestTrue(TEXT("the Blueprint reader names the slot of the content"),
		Load.Contains(TEXT("SlottedLabel  [TextBlock]")) && Load.Contains(TEXT("named-slot=ChildSlot")));
	if (!Load.Contains(TEXT("named-slot=ChildSlot")))
	{
		AddInfo(Load);
	}

	// A widget that derives from a parent with a named slot has no root. Its content belongs to the inherited slot.
	UWidgetBlueprint* Derived = MakeWidget(TEXT("WBP_NestedDerived"), Child->GeneratedClass.Get(), nullptr);
	if (!TestNotNull(TEXT("derived widget"), Derived))
	{
		return false;
	}
	Derived->WidgetTree->RootWidget = nullptr;
	Derived->WidgetTree->SetContentForSlot(TEXT("ChildSlot"),
		Derived->WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("InheritedLabel")));
	const FString DerivedLoad = UTurboMCPReadToolset::ReadTurboMCPBlueprintLoad(Derived->GetPathName(), TEXT("full"));
	AddInfo(DerivedLoad);
	TestTrue(TEXT("the content of an inherited slot is shown"), DerivedLoad.Contains(TEXT("InheritedLabel  [TextBlock]")));
	TestFalse(TEXT("a tree with inherited slot content is not called empty"), DerivedLoad.Contains(TEXT("has no widgets")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCaptureRegionTest, "TurboMCP.Capture.RegionPixels",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPCaptureRegionTest::RunTest(const FString& Parameters)
{
	const FTurboMCPTestAssets TestAssets;
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), MakeFixturePackage(TEXT("CaptureRegion_")),
		TEXT("BP_CaptureRegion"), BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	if (!TestNotNull(TEXT("fixture Blueprint"), Blueprint))
	{
		return false;
	}
	ON_SCOPE_EXIT { RetireBlueprint(Blueprint); };
	UEdGraph* Graph = FBlueprintEditorUtils::CreateNewGraph(Blueprint, TEXT("Regions"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
	FBlueprintEditorUtils::AddUbergraphPage(Blueprint, Graph);
	const auto AddBox = [Graph](const TCHAR* Label, int32 X, const FLinearColor& Colour)
	{
		UEdGraphNode_Comment* Box = NewObject<UEdGraphNode_Comment>(Graph);
		Graph->AddNode(Box, false, false);
		Box->CreateNewGuid();
		Box->NodeComment = Label;
		Box->CommentColor = Colour;
		Box->NodePosX = X;
		Box->NodeWidth = 600;
		Box->NodeHeight = 400;
	};
	// The capture refuses a graph that holds only comments. This node is outside both regions.
	UK2Node_CustomEvent* Event = NewObject<UK2Node_CustomEvent>(Graph);
	Event->CustomFunctionName = TEXT("BetweenRegions");
	Graph->AddNode(Event, false, false);
	Event->CreateNewGuid();
	Event->AllocateDefaultPins();
	Event->NodePosX = 2200;
	AddBox(TEXT("Red region"), 0, FLinearColor::Red);
	AddBox(TEXT("Blue region"), 4000, FLinearColor::Blue);

	const auto Measure = [&](const TCHAR* Region, double& Red, double& Blue)
	{
		const FString Answer = UTurboMCPLookToolset::LookTurboMCPCapture(Blueprint->GetPathName(), TEXT("Regions"), TEXT("region"), Region, TEXT("800x600"));
		AddInfo(Answer);
		const bool bMeasured = MeasureColours(Answer, Red, Blue);
		AddInfo(FString::Printf(TEXT("region %s: red %.4f, blue %.4f"), Region, Red, Blue));
		return TestTrue(TEXT("the capture writes an image that can be read"), bMeasured);
	};
	double Red = 0.0;
	double Blue = 0.0;
	if (Measure(TEXT("0,0,600,400"), Red, Blue))
	{
		TestTrue(TEXT("the first region shows the red box only"), Red > 0.02 && Blue < 0.001);
	}
	if (Measure(TEXT("4000,0,600,400"), Red, Blue))
	{
		TestTrue(TEXT("the second region shows the blue box only"), Blue > 0.02 && Red < 0.001);
	}
	return !HasAnyErrors();
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
