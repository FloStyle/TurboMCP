// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPAssetResolver.h"
#include "TurboMCPBPLint.h"
#include "TurboMCPBlueprintJson.h"
#include "TurboMCPBlueprintRead.h"
#include "TurboMCPDescribe.h"
#include "TurboMCPNodeId.h"
#include "TurboMCPNodeType.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "BlueprintActionDatabase.h"
#include "BlueprintEditorLibrary.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_ClassDynamicCast.h"
#include "K2Node_DynamicCast.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/AutomationTest.h"
#include "UObject/ObjectRedirector.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

namespace
{
	/** Registered assets that exist only in memory. They leave the registry with the fixture. */
	struct FReadFixture
	{
		~FReadFixture()
		{
			for (UObject* Asset : Assets)
			{
				FAssetRegistryModule::AssetDeleted(Asset);
				Asset->ClearFlags(RF_Public | RF_Standalone);
				Asset->GetOutermost()->SetDirtyFlag(false);
				Asset->GetOutermost()->MarkAsGarbage();
				Asset->MarkAsGarbage();
			}
		}

		UPackage* NewPackage(const TCHAR* Folder, const FString& Name) const
		{
			return CreatePackage(*FString::Printf(TEXT("%s/%s/%s"), *Root, Folder, *Name));
		}

		UBlueprint* NewBlueprint(const TCHAR* Folder, const FString& Name)
		{
			UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), NewPackage(Folder, Name),
				*Name, BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
			Register(Blueprint);
			return Blueprint;
		}

		void Register(UObject* Asset)
		{
			FAssetRegistryModule::AssetCreated(Asset);
			Assets.Add(Asset);
		}

		FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits);
		FString Root = TEXT("/Game/Tests/ReadAnswers_") + Suffix;
		TArray<UObject*> Assets;
	};

	UK2Node_CustomEvent* PlaceEvent(UEdGraph* Graph, const TCHAR* Name)
	{
		UK2Node_CustomEvent* Event = NewObject<UK2Node_CustomEvent>(Graph, NAME_None, RF_Transactional);
		Event->CustomFunctionName = Name;
		Graph->AddNode(Event, false, false);
		Event->CreateNewGuid();
		Event->AllocateDefaultPins();
		return Event;
	}

	UEdGraph* PlaceGraph(UBlueprint* Blueprint, const TCHAR* Name)
	{
		return FBlueprintEditorUtils::CreateNewGraph(Blueprint, Name, UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPReadAnswersLintTest, "TurboMCP.Read.Answers.Lint",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPReadAnswersLintTest::RunTest(const FString& Parameters)
{
	FReadFixture Fixture;
	const FString Name = TEXT("BP_Twin_") + Fixture.Suffix;
	UBlueprint* Clean = Fixture.NewBlueprint(TEXT("A"), Name);
	UBlueprint* Dead = Fixture.NewBlueprint(TEXT("B"), Name);
	if (!TestTrue(TEXT("Fixtures created"), Clean && Dead && Dead->UbergraphPages.Num() > 0)) return false;

	UEdGraph* Graph = Dead->UbergraphPages[0];
	PlaceEvent(Graph, TEXT("UnlinkedEvent"));
	UK2Node_CallFunction* Print = NewObject<UK2Node_CallFunction>(Graph, NAME_None, RF_Transactional);
	Print->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(TEXT("PrintString")));
	Graph->AddNode(Print, false, false);
	Print->CreateNewGuid();
	Print->AllocateDefaultPins();

	auto CountOf = [this](const UBlueprint* Blueprint, const TCHAR* Check, const UEdGraphNode* Node)
	{
		FTurboMCPBPLint::FReport Report;
		FString Error;
		int32 Count = 0;
		TestTrue(TEXT("Lint accepts the full path: ") + Error, FTurboMCPBPLint::Lint(Blueprint->GetPathName(), Check, Report, Error));
		for (const FTurboMCPBPLint::FCheckResult& Result : Report.Checks)
			for (const FTurboMCPBPLint::FFinding& Finding : Result.Findings)
			{
				TestFalse(TEXT("Each graph is examined: ") + Finding.Why, Finding.Why.Contains(TEXT("could not be examined")));
				Count += Node == nullptr || (!Finding.NodeKey.IsEmpty()
					&& Finding.NodeKey.Contains(TurboMCPNodeId::MakeKey(Node->NodeGuid))) ? 1 : 0;
			}
		return Count;
	};
	TestTrue(TEXT("The dead node of the requested asset is found"), CountOf(Dead, TEXT("dead-nodes"), nullptr) > 0);
	TestEqual(TEXT("The other asset with the same name is clean"), CountOf(Clean, TEXT("dead-nodes"), nullptr), 0);
	TestEqual(TEXT("An unlinked custom event is not an orphan"), CountOf(Dead, TEXT("unconnected-pins"), Graph->Nodes.Last(1)), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPReadAnswersCastTest, "TurboMCP.Read.Answers.CastOwner",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPReadAnswersCastTest::RunTest(const FString& Parameters)
{
	FReadFixture Fixture;
	const FString Name = TEXT("BP_Cast_") + Fixture.Suffix;
	UBlueprint* First = Fixture.NewBlueprint(TEXT("A"), Name);
	UBlueprint* Second = Fixture.NewBlueprint(TEXT("B"), Name);
	UBlueprint* User = Fixture.NewBlueprint(TEXT("C"), TEXT("BP_CastUser_") + Fixture.Suffix);
	if (!TestTrue(TEXT("Fixtures created"), First && Second && User && User->UbergraphPages.Num() > 0)) return false;
	for (UBlueprint* Blueprint : { First, Second }) FBlueprintActionDatabase::Get().RefreshAssetActions(Blueprint);

	UEdGraph* Graph = User->UbergraphPages[0];
	FString Qualified, Note;
	TArray<FString> Plain;
	for (const FString& Id : FTurboMCPNodeType::AvailableTypeIds(User, Graph))
	{
		// The asset name is also in the IDs of its variables and functions, so select the cast title.
		if (!Id.Contains(TEXT("CastTo") + Name)) continue;
		if (!Id.Contains(TEXT("@"))) Plain.Add(Id);
		else if (!Id.Contains(Name + TEXT("Class")) && (Id.EndsWith(Second->GetPathName()) || Id.EndsWith(Second->GeneratedClass->GetPathName()))) Qualified = Id;
	}
	if (!TestFalse(TEXT("A plain cast ID exists"), Plain.IsEmpty())
		|| !TestFalse(TEXT("A cast ID with the owner of the second class exists"), Qualified.IsEmpty())) return false;

	for (const FString& Id : Plain)
	{
		TestNull(TEXT("The ambiguous ID creates nothing: ") + Id, FTurboMCPNodeType::BuildProbeNode(User, Graph, Id, Note));
		TestTrue(TEXT("The refusal names both owners: ") + Note, Note.Contains(TEXT("/A/")) && Note.Contains(TEXT("/B/")));
	}
	FTurboMCPNodeType::FPlan Found;
	if (TestTrue(TEXT("The type search finds the casts: ") + Note, FTurboMCPNodeType::Plan(User->GetPathName(), Graph->GetName(), TEXT("CastTo") + Name, TEXT("50"), Found, Note)))
	{
		int32 WithOwner = 0;
		for (const FTurboMCPNodeType::FMatch& Match : Found.Matches)
		{
			if (!Match.TypeId.Contains(TEXT("@"))) continue;
			++WithOwner;
			FTurboMCPNodePins::FPlan Pins;
			TestTrue(TEXT("The pin tool accepts the ID that the search prints: ") + Match.TypeId + TEXT(" ") + Note,
				FTurboMCPNodePins::Plan(User->GetPathName(), Graph->GetName(), Match.TypeId, Pins, Note) && Pins.Pins.Num() > 0);
		}
		TestTrue(TEXT("The search prints an ID for each class"), WithOwner >= 2);
	}
	FTurboMCPNodePins::FPlan Wrong;
	TestFalse(TEXT("The pin tool refuses an unknown owner"), FTurboMCPNodePins::Plan(User->GetPathName(), Graph->GetName(), Plain[0] + TEXT("@/Game/None.None"), Wrong, Note));
	TestTrue(TEXT("The refusal gives the real IDs: ") + Note, Note.Contains(TEXT("@/")) && Note.Contains(TEXT("/B/")));
	UEdGraphNode* Probe = FTurboMCPNodeType::BuildProbeNode(User, Graph, Qualified, Note);
	const UK2Node_DynamicCast* Cast = ::Cast<UK2Node_DynamicCast>(Probe);
	if (TestNotNull(TEXT("The ID with an owner creates a cast"), Cast))
		TestEqual(TEXT("The cast has the requested class"), Cast->TargetType.Get(), Second->GeneratedClass.Get());
	if (Probe) FTurboMCPNodeType::RetireProbe(Probe);

	// The reader prints an ID that the write tools accept, for each cast class.
	auto PlaceCast = [Graph](UClass* NodeClass, UClass* Target)
	{
		UK2Node_DynamicCast* Node = NewObject<UK2Node_DynamicCast>(Graph, NodeClass, NAME_None, RF_Transactional);
		Node->TargetType = Target;
		Graph->AddNode(Node, false, false);
		Node->CreateNewGuid();
		Node->AllocateDefaultPins();
		return Node;
	};
	FBlueprintActionDatabase::Get().RefreshAssetActions(User);
	for (UClass* NodeClass : { UK2Node_DynamicCast::StaticClass(), UK2Node_ClassDynamicCast::StaticClass() })
	{
		for (const UBlueprint* Target : { First, Second })
		{
			const FString Id = TurboMCPNodeId::GetNodeTypeId(PlaceCast(NodeClass, Target->GeneratedClass));
			TestTrue(TEXT("The reader names the owner: ") + Id, Id.EndsWith(TEXT("@") + Target->GetPathName()));
			UEdGraphNode* Copy = FTurboMCPNodeType::BuildProbeNode(User, Graph, Id, Note);
			const UK2Node_DynamicCast* CopiedCast = ::Cast<UK2Node_DynamicCast>(Copy);
			if (TestNotNull(TEXT("The printed ID creates a node: ") + Note, CopiedCast))
				TestTrue(TEXT("The new node has the class of the original"), CopiedCast->TargetType.Get() == Target->GeneratedClass.Get() && CopiedCast->GetClass() == NodeClass);
			if (Copy) FTurboMCPNodeType::RetireProbe(Copy);
		}
		const FString Unique = TurboMCPNodeId::GetNodeTypeId(PlaceCast(NodeClass, User->GeneratedClass));
		TestTrue(TEXT("A unique cast keeps its short ID: ") + Unique, Unique.Contains(User->GetName()) && !Unique.Contains(TEXT("@")));
	}

	// A form with a node ID can give the short ID, because the node ID selects the node.
	const UEdGraphNode* Placed = PlaceCast(UK2Node_DynamicCast::StaticClass(), Second->GeneratedClass);
	const FString Full = TurboMCPNodeId::GetNodeTypeId(Placed);
	for (const FString& Written : { Full, Full.Left(Full.Find(TEXT("@"))) })
	{
		const FString Checked = UTurboMCPPreviewToolset::PreviewTurboMCPGraphCheck(User->GetPathName(), Graph->GetName(),
			FString::Printf(TEXT("(%s ; %s\n)"), *Written, *TurboMCPNodeId::MakeForNode(Placed, true)));
		TestTrue(TEXT("The check accepts the type of the existing node: ") + Checked, Checked.Contains(TEXT("1 node form(s)")) && Checked.Contains(TEXT("0 finding(s)")));
	}
	return true;
}

// The ID of a local variable names the Blueprint, not the function. The action database offers only the local variables
// of the graph. So the ID selects the variable of the function that gets the node.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPReadAnswersLocalTest, "TurboMCP.Read.Answers.LocalVariableScope",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPReadAnswersLocalTest::RunTest(const FString& Parameters)
{
	FReadFixture Fixture;
	UBlueprint* Blueprint = Fixture.NewBlueprint(TEXT("A"), TEXT("BP_Locals_") + Fixture.Suffix);
	if (!TestNotNull(TEXT("Fixture created"), Blueprint)) return false;
	FEdGraphPinType Int;
	Int.PinCategory = UEdGraphSchema_K2::PC_Int;
	UEdGraph* Functions[3];
	for (int32 Index = 0; Index < 3; ++Index)
	{
		Functions[Index] = UBlueprintEditorLibrary::AddFunctionGraph(Blueprint, FString::Printf(TEXT("Work%d"), Index));
		// The third function has no variable with this name.
		if (Index < 2) TestTrue(TEXT("Local variable added"), FBlueprintEditorUtils::AddLocalVariable(Blueprint, Functions[Index], TEXT("Total"), Int));
	}
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	FBlueprintActionDatabase::Get().RefreshAssetActions(Blueprint);
	for (UClass* NodeClass : { UK2Node_VariableGet::StaticClass(), UK2Node_VariableSet::StaticClass() })
	{
		UK2Node_Variable* Node = NewObject<UK2Node_Variable>(Functions[0], NodeClass, NAME_None, RF_Transactional);
		Node->VariableReference.SetLocalMember(TEXT("Total"), Functions[0]->GetName(), FBlueprintEditorUtils::FindLocalVariableGuidByName(Blueprint, Functions[0], TEXT("Total")));
		Functions[0]->AddNode(Node, false, false);
		Node->CreateNewGuid();
		Node->AllocateDefaultPins();
		const FString Id = TurboMCPNodeId::GetNodeTypeId(Node);
		for (int32 Index = 0; Index < 3; ++Index)
		{
			FString Note;
			UEdGraphNode* Probe = FTurboMCPNodeType::BuildProbeNode(Blueprint, Functions[Index], Id, Note);
			const UK2Node_Variable* Variable = Cast<UK2Node_Variable>(Probe);
			if (Index == 2) TestNull(TEXT("A function without the variable refuses the ID: ") + Id, Probe);
			else if (TestNotNull(TEXT("The ID creates a node: ") + Id + TEXT(" ") + Note, Variable))
				TestEqual(TEXT("The node reads the variable of its own function"), Variable->VariableReference.GetMemberScopeName(), Functions[Index]->GetName());
			if (Probe) FTurboMCPNodeType::RetireProbe(Probe);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPReadAnswersBlueprintTest, "TurboMCP.Read.Answers.Blueprint",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPReadAnswersBlueprintTest::RunTest(const FString& Parameters)
{
	FReadFixture Fixture;
	UBlueprint* Blueprint = Fixture.NewBlueprint(TEXT("A"), TEXT("BP_Read_") + Fixture.Suffix);
	if (!TestNotNull(TEXT("Fixture created"), Blueprint)) return false;

	FEdGraphPinType IntType;
	IntType.PinCategory = UEdGraphSchema_K2::PC_Int;
	FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("Health"), IntType);
	Blueprint->NewVariables[0].RepNotifyFunc = TEXT("OnRep_Health");
	for (const TCHAR* Name : { TEXT("OnRep_Health"), TEXT("NeverCalled") })
		FBlueprintEditorUtils::AddFunctionGraph<UClass>(Blueprint, PlaceGraph(Blueprint, Name), true, nullptr);

	FBPInterfaceDescription& Interface = Blueprint->ImplementedInterfaces.AddDefaulted_GetRef();
	Interface.Interface = UInterface::StaticClass();
	Interface.Graphs.Add(PlaceGraph(Blueprint, TEXT("InterfaceAnswer")));

	FTurboMCPBlueprintRead::FRequest Request;
	Request.Detail = FTurboMCPBlueprintRead::EDetail::Bodies;
	const FTurboMCPBlueprintRead::FResult Read = FTurboMCPBlueprintRead::Read(Blueprint, Request);
	TestTrue(TEXT("The interface function is listed"),
		Read.Text.Contains(TEXT("InterfaceAnswer")) && Read.Text.Contains(TEXT("[interface: Interface]")));
	TestTrue(TEXT("An unused function is reported"), Read.Usage.FunctionsWithoutReferences.Contains(TEXT("NeverCalled")));
	TestFalse(TEXT("A RepNotify function is referenced"), Read.Usage.FunctionsWithoutReferences.Contains(TEXT("OnRep_Health")));

	UEdGraph* Collapsed = PlaceGraph(Blueprint, TEXT("CollapsedPart"));
	Blueprint->UbergraphPages[0]->SubGraphs.Add(Collapsed);
	const FString Missing = UTurboMCPReadToolset::ReadTurboMCPGraphLoad(Blueprint->GetPathName(), TEXT("NoSuchGraph"));
	TestTrue(TEXT("The refusal lists collapsed and interface graphs: ") + Missing,
		Missing.Contains(TEXT("CollapsedPart")) && Missing.Contains(TEXT("InterfaceAnswer")));

	// A caller names each entry that leads to it: through the flow, through a pure consumer, and in a loop.
	{
		UEdGraph* Graph = PlaceGraph(Blueprint, TEXT("Callers"));
		FBlueprintEditorUtils::AddUbergraphPage(Blueprint, Graph);
		const auto Add = [Graph](UEdGraphNode* Node)
		{
			Graph->AddNode(Node, false, false);
			Node->CreateNewGuid();
			Node->AllocateDefaultPins();
			return Node;
		};
		const auto AddEvent = [&](const TCHAR* Name)
		{
			UK2Node_CustomEvent* Event = NewObject<UK2Node_CustomEvent>(Graph);
			Event->CustomFunctionName = Name;
			return Add(Event);
		};
		const auto AddCall = [&](const UClass* Class, const TCHAR* Name)
		{
			UK2Node_CallFunction* Call = NewObject<UK2Node_CallFunction>(Graph);
			Call->SetFromFunction(Class->FindFunctionByName(Name));
			return Add(Call);
		};
		UEdGraphNode* Events[] = { AddEvent(TEXT("FirstEntry")), AddEvent(TEXT("SecondEntry")) };
		UEdGraphNode* Print = AddCall(UKismetSystemLibrary::StaticClass(), TEXT("PrintString"));
		UEdGraphNode* Next = AddCall(UKismetSystemLibrary::StaticClass(), TEXT("PrintString"));
		UEdGraphNode* Alone = AddCall(UKismetSystemLibrary::StaticClass(), TEXT("PrintString"));
		UEdGraphNode* Pure = AddCall(UKismetSystemLibrary::StaticClass(), TEXT("GetEngineVersion"));
		const FName Then = UEdGraphSchema_K2::PN_Then, Execute = UEdGraphSchema_K2::PN_Execute;
		Events[0]->FindPinChecked(Then)->MakeLinkTo(Print->FindPinChecked(Execute));
		Events[1]->FindPinChecked(Then)->MakeLinkTo(Next->FindPinChecked(Execute));
		Print->FindPinChecked(Then)->MakeLinkTo(Next->FindPinChecked(Execute));
		Next->FindPinChecked(Then)->MakeLinkTo(Next->FindPinChecked(Execute));
		Pure->FindPinChecked(UEdGraphSchema_K2::PN_ReturnValue)->MakeLinkTo(Next->FindPinChecked(TEXT("InString")));
		TArray<FString> Ids = { TurboMCPNodeId::MakeForNode(Events[0], true), TurboMCPNodeId::MakeForNode(Events[1], true) };
		Ids.Sort();
		const FString Both = FString::Join(Ids, TEXT(", "));
		FTurboMCPBlueprintRead::FRequest CallerRequest;
		CallerRequest.Detail = FTurboMCPBlueprintRead::EDetail::Signatures;
		CallerRequest.GraphFilter = { TEXT("Callers") };
		const FString Relations = FTurboMCPBlueprintRead::Read(Blueprint, CallerRequest).Text;
		const auto Expect = [&](const UEdGraphNode* Node, const FString& Entries)
		{
			TestTrue(TEXT("The caller has the entries ") + Entries + TEXT(": ") + Relations,
				Relations.Contains(FString::Printf(TEXT("node=%s entry=%s"), *TurboMCPNodeId::MakeForNode(Node, true), *Entries)));
		};
		Expect(Print, TurboMCPNodeId::MakeForNode(Events[0], true));
		Expect(Next, Both);
		Expect(Pure, Both);
		Expect(Alone, TEXT("no static entry path found"));
	}

	FTurboMCPBlueprintJson::FRequest JsonRequest;
	JsonRequest.BudgetChars = 10;
	FString Error;
	FTurboMCPBlueprintJson::Write(Blueprint, JsonRequest, Error);
	TestTrue(TEXT("The budget refusal names no reduction"), Error.Contains(TEXT("TokenBudget")) && !Error.Contains(TEXT("Format=read")));

	const UFunction* Trace = UKismetSystemLibrary::StaticClass()->FindFunctionByName(TEXT("LineTraceSingle"));
	const FString Signature = TurboMCPDescribe::FunctionParameters(Trace);
	TestTrue(TEXT("An array parameter has its element type: ") + Signature, Signature.Contains(TEXT("TArray<")));
	UFunction* Wide = NewObject<UFunction>(GetTransientPackage(), NAME_None, RF_Transient);
	for (int32 Index = 0; Index < 26; ++Index)
	{
		FIntProperty* Property = new FIntProperty(Wide, *FString::Printf(TEXT("Wide%d"), Index));
		Property->SetPropertyFlags(CPF_Parm);
		Wide->AddCppProperty(Property);
	}
	const FString WideSignature = TurboMCPDescribe::FunctionParameters(Wide);
	TestTrue(TEXT("No parameter is cut"), WideSignature.Contains(TEXT("Wide0")) && WideSignature.Contains(TEXT("Wide25")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPReadAnswersIdentityTest, "TurboMCP.Read.Answers.Identity",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPReadAnswersIdentityTest::RunTest(const FString& Parameters)
{
	const FGuid Guid(0x12345678, 0x1abcdef0, 1, 2);
	for (const TCHAR* Name : { TEXT("Load, then show"), TEXT("A|B"), TEXT("Say \"x\", y"), TEXT("\"") })
	{
		const FString Id = TurboMCPNodeId::Make(TEXT("/Game/A.A"), Name, Guid, true);
		const TArray<FString> Parts = TurboMCPNodeId::SplitList(Id + TEXT(", ") + Id + TEXT("|BP:Graph:123456"));
		if (!TestEqual(TEXT("The list has three IDs: ") + Id, Parts.Num(), 3)) return false;
		TestEqual(TEXT("The first ID is whole"), Parts[0], Id);
		TestEqual(TEXT("The graph name survives the round trip"), TurboMCPNodeId::Parse(Parts[1]).GraphName, FString(Name));
	}
	TestEqual(TEXT("An unbalanced quote protects nothing"), TurboMCPNodeId::SplitList(TEXT("a\"b,c")).Num(), 2);

	FReadFixture Fixture;
	UBlueprint* Blueprint = Fixture.NewBlueprint(TEXT("A"), TEXT("BP_Ids_") + Fixture.Suffix);
	if (!TestNotNull(TEXT("Fixture created"), Blueprint)) return false;
	const FString Path = Blueprint->GetPathName();
	UEdGraph* Graph = PlaceGraph(Blueprint, TEXT("Load, then show"));
	Blueprint->UbergraphPages.Add(Graph);
	UEdGraphNode* Events[] = { PlaceEvent(Graph, TEXT("AnswerEvent1")), PlaceEvent(Graph, TEXT("AnswerEvent2")), PlaceEvent(Graph, TEXT("AnswerEvent3")) };
	Events[0]->NodeGuid = Guid;
	Events[1]->NodeGuid = FGuid(0x12345678, 0x1fffffff, 1, 2);
	TestEqual(TEXT("The key is one digit longer than the shared prefix"), TurboMCPNodeId::UniqueKeyDigits(Graph, Guid), 10);
	TestEqual(TEXT("A unique node has the standard key"), TurboMCPNodeId::UniqueKeyDigits(Graph, Events[2]->NodeGuid), 6);

	const FString Resolved = UTurboMCPReadToolset::ReadTurboMCPNodeResolve(TurboMCPNodeId::MakeForNode(Events[0], true));
	TestTrue(TEXT("The printed ID resolves: ") + Resolved, Resolved.Contains(TEXT("1 resolved, 0 refused")));

	auto Find = [&Path](const FString& Cursor)
	{
		return UTurboMCPReadToolset::ReadTurboMCPNodeFind(Path, TEXT("AnswerEvent"), TEXT("Load, then show"), TEXT("all"), false,
			TEXT("any"), TEXT("asset"), true, 1, Cursor, false, TEXT("text"));
	};
	const FString Page = Find(TEXT("first"));
	const FString Marker = TEXT("next_cursor: ");
	const int32 At = Page.Find(Marker);
	if (!TestTrue(TEXT("The first page has a cursor: ") + Page, At != INDEX_NONE)) return false;
	FString Cursor = Page.Mid(At + Marker.Len());
	Cursor.LeftInline(Cursor.Find(TEXT("\n")));
	TestFalse(TEXT("An unchanged graph continues"), Find(Cursor).StartsWith(TEXT("error:")));
	Graph->Nodes.RemoveAt(0);
	TestTrue(TEXT("A removed node before the cursor refuses"), Find(Cursor).StartsWith(TEXT("error: graph contents changed")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPReadAnswersScopeTest, "TurboMCP.Read.Answers.Scope",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPReadAnswersScopeTest::RunTest(const FString& Parameters)
{
	FReadFixture Fixture;
	const FString Name = TEXT("BP_Moved_") + Fixture.Suffix;
	UBlueprint* Blueprint = Fixture.NewBlueprint(TEXT("New"), Name);
	if (!TestNotNull(TEXT("Fixture created"), Blueprint)) return false;
	UObjectRedirector* Redirector = NewObject<UObjectRedirector>(Fixture.NewPackage(TEXT("Old"), Name), *Name, RF_Public | RF_Standalone);
	Redirector->DestinationObject = Blueprint;
	Fixture.Register(Redirector);

	FTurboMCPAssetResolver::FResolved Resolved;
	const FString Error = FTurboMCPAssetResolver::Resolve(Name, Resolved);
	TestEqual(TEXT("The short name finds the moved asset: ") + Error, Resolved.ObjectPath, Blueprint->GetPathName());

	const FString Typo = Fixture.Root + TEXT("/Typo");
	auto Batch = [](const FString& Folder, const FString& ClassFilter)
	{
		return UTurboMCPReadToolset::ReadTurboMCPRefsBatch(TEXT(""), Folder, true, ClassFilter, TEXT("both"), TEXT("all"),
			1, true, false, 100, TEXT("first"), true);
	};
	TestTrue(TEXT("RefsBatch refuses an unknown folder"), Batch(Typo, TEXT("")).StartsWith(TEXT("error:")));
	TestTrue(TEXT("RefsBatch says that the filter selects no asset"), Batch(Fixture.Root, TEXT("NoSuchClass")).Contains(TEXT("seedNote")));
	const FString Search = UTurboMCPReadToolset::ReadTurboMCPNodeFind(Typo, TEXT("Print"), TEXT(""), TEXT("all"), false,
		TEXT("any"), TEXT("folder"), true, 40, TEXT("first"), false, TEXT("text"));
	TestTrue(TEXT("NodeFind refuses an unknown folder: ") + Search, Search.StartsWith(TEXT("error:")));
	return true;
}
#endif
