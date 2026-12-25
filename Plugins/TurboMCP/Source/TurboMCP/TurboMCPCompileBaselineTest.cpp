// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "TurboMCPCompileBaseline.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_VariableSet.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/CompilerResultsLog.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPNodeId.h"
#include "UObject/Package.h"

namespace TurboMCPGraphPatchLinkTest
{
	FString GraphState(const UEdGraph* Graph);
}

namespace
{
	/** The fixtures compile with real warnings, and the compiler writes each one to LogBlueprint. */
	class FTurboMCPCompileBaselineTestBase : public FAutomationTestBase
	{
	public:
		FTurboMCPCompileBaselineTestBase(const FString& InName, const bool bInComplexTask)
			: FAutomationTestBase(InName, bInComplexTask)
		{
		}

		virtual TArray<FString> GetSuppressedLogCategories() override
		{
			TArray<FString> Categories = FAutomationTestBase::GetSuppressedLogCategories();
			Categories.AddUnique(TEXT("LogBlueprint"));
			return Categories;
		}
	};
}

// ARC04, acceptance case M03 at L1: the comparison rule, on compiler logs that the test writes.
IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST(FTurboMCPCompileBaselineRuleTest, FTurboMCPCompileBaselineTestBase,
	"TurboMCP.Compile.BaselineRule", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCompileBaselineRuleTest::RunTest(const FString&)
{
	using namespace TurboMCPCompileBaseline;
	const FString Asset = TEXT("/Game/Tests/BaselineRule_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	const FGuid Guid = FGuid::NewGuid();
	UEdGraph* Graph = NewObject<UEdGraph>(GetTransientPackage());
	auto AddNode = [Graph]()
	{
		UK2Node_CustomEvent* Node = NewObject<UK2Node_CustomEvent>(Graph);
		Node->CustomFunctionName = TEXT("SameTitle");
		Graph->AddNode(Node, false, false);
		Node->CreateNewGuid();
		return Node;
	};
	UEdGraphNode* First = AddNode();
	UEdGraphNode* Second = AddNode();
	auto Compile = [&](TFunctionRef<void(FCompilerResultsLog&)> Write)
	{
		FCompilerResultsLog Log;
		Log.bSilentMode = true;
		Write(Log);
		return CompareAndRefresh(Asset, Guid, Log.Messages);
	};
	auto TestCounts = [this](const TCHAR* What, const FComparison& Result, int32 New, int32 Existing, int32 NotReported)
	{
		TestTrue(FString(What) + TEXT(": a baseline exists"), Result.bHasBaseline);
		TestEqual(FString(What) + TEXT(": new"), Result.New, New);
		TestEqual(FString(What) + TEXT(": existing"), Result.Existing, Existing);
		TestEqual(FString(What) + TEXT(": not reported"), Result.NotReported, NotReported);
	};

	const FComparison Start = Compile([&](FCompilerResultsLog& Log) { Log.Note(TEXT("a note")); Log.Warning(TEXT("warning on @@"), First); });
	TestFalse(TEXT("The first compile has no baseline"), Start.bHasBaseline);
	TestEqual(TEXT("Without a baseline nothing is called new"), Start.New, 0);

	const FComparison Same = Compile([&](FCompilerResultsLog& Log) { Log.Note(TEXT("another note")); Log.Warning(TEXT("warning on @@"), First); });
	TestCounts(TEXT("Same warning"), Same, 0, 1, 0);

	const FComparison OtherText = Compile([&](FCompilerResultsLog& Log) { Log.Note(TEXT("a note")); Log.Warning(TEXT("other warning on @@"), First); });
	TestCounts(TEXT("Other text at the same count"), OtherText, 1, 0, 1);
	TestTrue(TEXT("Only the warning is marked new"), OtherText.bIsNew.Num() == 2 && !OtherText.bIsNew[0] && OtherText.bIsNew[1]);

	TestCounts(TEXT("Same text on a node with the same title"),
		Compile([&](FCompilerResultsLog& Log) { Log.Warning(TEXT("other warning on @@"), Second); }), 1, 0, 1);
	TestCounts(TEXT("Same text at a higher severity"),
		Compile([&](FCompilerResultsLog& Log) { Log.Error(TEXT("other warning on @@"), Second); }), 1, 0, 1);

	// The compile with the error did not report the warning, so the warning is still known here.
	TestCounts(TEXT("A warning that an error had hidden"),
		Compile([&](FCompilerResultsLog& Log) { Log.Warning(TEXT("other warning on @@"), Second); }), 0, 1, 1);
	TestCounts(TEXT("A second instance of one warning"),
		Compile([&](FCompilerResultsLog& Log) { Log.Warning(TEXT("other warning on @@"), Second); Log.Warning(TEXT("other warning on @@"), Second); }), 1, 1, 0);

	{
		FCompilerResultsLog Log;
		Log.bSilentMode = true;
		TestFalse(TEXT("A new asset at the same path has no baseline"),
			CompareAndRefresh(Asset, FGuid::NewGuid(), Log.Messages).bHasBaseline);
	}

	auto WriteTooMany = [](FCompilerResultsLog& Log)
	{
		for (int32 Index = 0; Index <= MaxDiagnosticsPerAsset; ++Index) Log.Warning(*FString::Printf(TEXT("warning %d"), Index));
	};
	Compile(WriteTooMany);
	TestFalse(TEXT("A result above the limit leaves no baseline"), Compile(WriteTooMany).bHasBaseline);

	// The store must not keep the nodes that its diagnostics name, nor the graph.
	Compile([&](FCompilerResultsLog& Log) { Log.Warning(TEXT("warning on @@"), First); });
	const TWeakObjectPtr<UEdGraph> WeakGraph(Graph);
	const TWeakObjectPtr<UEdGraphNode> WeakNode(First);
	Graph = nullptr;
	CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
	TestFalse(TEXT("The baseline does not keep the graph alive"), WeakGraph.IsValid());
	TestFalse(TEXT("The baseline does not keep the node alive"), WeakNode.IsValid());
	return !HasAnyErrors();
}

// ARC04, acceptance cases M02 (default mode), M03 and M08: real edits and real compiler warnings.
IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST(FTurboMCPCompileBaselineTest, FTurboMCPCompileBaselineTestBase,
	"TurboMCP.Compile.Baseline", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCompileBaselineTest::RunTest(const FString&)
{
	if (!TestNotNull(TEXT("Editor"), GEditor)) return false;
	UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/CompileBaseline_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, TEXT("CompileBaselineFixture"),
		BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("TurboMCPCompileBaselineTest"));
	if (!TestNotNull(TEXT("Blueprint factory succeeds"), Blueprint)) return false;
	FAssetRegistryModule::AssetCreated(Blueprint);
	ON_SCOPE_EXIT
	{
		FAssetRegistryModule::AssetDeleted(Blueprint);
		Blueprint->ClearFlags(RF_Public | RF_Standalone);
		Blueprint->MarkAsGarbage();
		Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
		Package->MarkAsGarbage();
	};

	// A set node of a deprecated variable gives one real warning that names the variable, when an event reaches it.
	FEdGraphPinType StringType;
	StringType.PinCategory = UEdGraphSchema_K2::PC_String;
	for (const TCHAR* Name : {TEXT("OldA"), TEXT("OldB")})
	{
		FBlueprintEditorUtils::AddMemberVariable(Blueprint, Name, StringType);
		FBlueprintEditorUtils::SetVariableDeprecatedFlag(Blueprint, Name, true);
	}
	UEdGraph* Graph = NewObject<UEdGraph>(Blueprint, TEXT("BaselineGraph"), RF_Transactional);
	Graph->Schema = UEdGraphSchema_K2::StaticClass();
	Blueprint->UbergraphPages.Add(Graph);
	auto Place = [Graph](UK2Node* Node)
	{
		Graph->AddNode(Node, false, false);
		Node->CreateNewGuid();
		Node->PostPlacedNewNode();
		Node->AllocateDefaultPins();
	};
	auto AddSet = [&](const TCHAR* Variable)
	{
		UK2Node_VariableSet* Node = NewObject<UK2Node_VariableSet>(Graph, NAME_None, RF_Transactional);
		Node->VariableReference.SetSelfMember(Variable);
		Place(Node);
		return Node;
	};
	UK2Node_CustomEvent* Start = NewObject<UK2Node_CustomEvent>(Graph, NAME_None, RF_Transactional);
	Start->CustomFunctionName = TEXT("BaselineStart");
	Place(Start);
	UK2Node_VariableSet* SetA = AddSet(TEXT("OldA"));
	UK2Node_VariableSet* SetB = AddSet(TEXT("OldB"));
	UK2Node_VariableSet* OtherSetB = AddSet(TEXT("OldB"));
	UK2Node_CallFunction* Print = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional);
	Print->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(TEXT("PrintString")));
	Place(Print);
	Print->FindPinChecked(TEXT("InString"))->DefaultValue = TEXT("baseline-before");
	Start->FindPinChecked(UEdGraphSchema_K2::PN_Then)->MakeLinkTo(SetA->FindPinChecked(UEdGraphSchema_K2::PN_Execute));
	for (UK2Node_VariableSet* Set : {SetA, SetB, OtherSetB})
	{
		Set->FindPinChecked(UEdGraphSchema_K2::PN_Then)->MakeLinkTo(Print->FindPinChecked(UEdGraphSchema_K2::PN_Execute));
	}
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);

	const FString Asset = Blueprint->GetPathName();
	const FString GraphName = Graph->GetName();
	auto Compile = [&](const TCHAR* Step)
	{
		const FString Report = UTurboMCPEditToolset::EditTurboMCPCompile(Asset);
		AddInfo(FString(Step) + TEXT(": ") + Report);
		return Report;
	};
	auto Connect = [&](UEdGraphNode* Target)
	{
		const FString Report = UTurboMCPEditToolset::EditTurboMCPGraphConnect(Asset, GraphName,
			TurboMCPNodeId::MakeForNode(Start, true), TEXT("then"), TurboMCPNodeId::MakeForNode(Target, true), TEXT("execute"));
		AddInfo(Report);
		const UEdGraphPin* Then = Start->FindPinChecked(UEdGraphSchema_K2::PN_Then);
		TestTrue(TEXT("The connect edit moved the event"), Then->LinkedTo.Num() == 1 && Then->LinkedTo[0]->GetOwningNode() == Target);
	};

	// M02, default mode: an edit without a baseline runs, and the compile says that it cannot separate.
	FString Report = UTurboMCPEditToolset::EditTurboMCPPinDefault(Asset, GraphName, TurboMCPNodeId::MakeForNode(Print, true),
		TEXT("InString"), TEXT("baseline-first"));
	TestTrue(TEXT("M02: an edit without a baseline is not refused"), Report.StartsWith(TEXT("changed:")));
	Report = Compile(TEXT("First compile"));
	TestTrue(TEXT("M02: the first compile cannot separate diagnostics"), Report.Contains(TEXT("no earlier compile to compare with")));
	// The engine also writes the compiler warning to the log. That copy is not a second warning.
	TestTrue(TEXT("One compiler warning is counted once"), Report.Contains(TEXT("[clean with 1 warning(s)]")));
	TestFalse(TEXT("One compiler warning is printed once"), Report.Contains(TEXT("the engine logged"))
		|| Report.Contains(TEXT("engine warnings raised during compile")));
	TestTrue(TEXT("M02: the warning has no mark"), Report.Contains(TEXT("\n    warning: ")) && Report.Contains(TEXT("OldA")));

	// M08: an edit with an existing warning.
	const FString Before = TurboMCPGraphPatchLinkTest::GraphState(Graph);
	Report = UTurboMCPEditToolset::EditTurboMCPPinDefault(Asset, GraphName, TurboMCPNodeId::MakeForNode(Print, true),
		TEXT("InString"), TEXT("baseline-second"));
	TestTrue(TEXT("M08: the edit succeeds"), Report.StartsWith(TEXT("changed:")));
	TestEqual(TEXT("M08: the graph has only the requested change"), TurboMCPGraphPatchLinkTest::GraphState(Graph),
		Before.Replace(TEXT("baseline-first"), TEXT("baseline-second")));
	Report = Compile(TEXT("M08"));
	TestTrue(TEXT("M08: the warning is existing"), Report.Contains(TEXT("0 new, 1 existing, 0 no longer reported"))
		&& Report.Contains(TEXT("\n    warning: ")));
	TestFalse(TEXT("M08: nothing is reported as new"), Report.Contains(TEXT("new warning: ")));

	// M03: one warning replaces another at the same count.
	Connect(SetB);
	Report = Compile(TEXT("M03"));
	TestTrue(TEXT("M03: the other warning is new"), Report.Contains(TEXT("1 new, 0 existing, 1 no longer reported"))
		&& Report.Contains(TEXT("\n    new warning: ")) && Report.Contains(TEXT("OldB")));
	TestTrue(TEXT("M03: the new warning names its node"), Report.Contains(TEXT("[") + TurboMCPNodeId::MakeForNode(SetB) + TEXT("]")));
	TestTrue(TEXT("M03: the compile does not undo the edit"),
		Start->FindPinChecked(UEdGraphSchema_K2::PN_Then)->LinkedTo[0]->GetOwningNode() == SetB);

	// The same text on another node.
	Connect(OtherSetB);
	Report = Compile(TEXT("Other node"));
	TestTrue(TEXT("The same text on another node is new"), Report.Contains(TEXT("1 new, 0 existing, 1 no longer reported")));

	// M08: the baseline is the last compile, and a compile replaces the generated class each time.
	Report = Compile(TEXT("Refreshed baseline"));
	TestTrue(TEXT("M08: the last compile is the baseline"), Report.Contains(TEXT("0 new, 1 existing, 0 no longer reported")));

	Connect(Print);
	Report = Compile(TEXT("Warning removed"));
	TestTrue(TEXT("A removed warning is reported once"), Report.Contains(TEXT("0 new, 0 existing, 1 no longer reported")));
	Report = Compile(TEXT("No diagnostics"));
	TestFalse(TEXT("An asset without diagnostics has no comparison line"), Report.Contains(TEXT("diagnostics since")));
	return !HasAnyErrors();
}
#endif
