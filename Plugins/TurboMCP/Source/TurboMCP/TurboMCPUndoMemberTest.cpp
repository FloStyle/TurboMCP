// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPUndoTestFixture.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "BlueprintEditorLibrary.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "K2Node_Composite.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_Event.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "K2Node_VariableGet.h"
#include "Kismet/KismetMathLibrary.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "TurboMCPNodeId.h"
#include "UObject/Interface.h"

namespace TurboMCPUndoMemberTest
{
	using FTools = UTurboMCPEditToolset;
	using FPreviews = UTurboMCPPreviewToolset;

	UEdGraph* FunctionNamed(UBlueprint* Blueprint, const TCHAR* Name)
	{
		const TObjectPtr<UEdGraph>* const Found = Blueprint->FunctionGraphs.FindByPredicate([Name](const UEdGraph* Graph) { return Graph->GetName() == Name; });
		return Found ? Found->Get() : nullptr;
	}

	UK2Node_CallFunction* AddSelfCall(UEdGraph* Graph, const TCHAR* Function)
	{
		return FTurboMCPUndoTestFixture::AddNode<UK2Node_CallFunction>(Graph, 300, [Function](UK2Node_CallFunction* Node)
		{
			Node->FunctionReference.SetSelfMember(Function);
		});
	}

	/** Gives the event a body, so the undo of its removal must also restore a link. */
	bool GiveBody(UBlueprint* Blueprint, const TCHAR* EventName)
	{
		TArray<UK2Node_Event*> Events;
		FBlueprintEditorUtils::GetAllNodesOfClass(Blueprint, Events);
		UK2Node_Event* const* const Event = Events.FindByPredicate([EventName](const UK2Node_Event* Node) { return Node->GetFunctionName() == EventName; });
		if (!Event) return false;
		UK2Node_CallFunction* const Print = FTurboMCPUndoTestFixture::AddNode<UK2Node_CallFunction>((*Event)->GetGraph(), 400, [](UK2Node_CallFunction* Node)
		{
			Node->SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(TEXT("PrintString")));
		});
		return GetDefault<UEdGraphSchema_K2>()->TryCreateConnection((*Event)->FindPinChecked(UEdGraphSchema_K2::PN_Then), Print->GetExecPin());
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPUndoMemberTest, "TurboMCP.Undo.Members",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPUndoMemberTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPUndoMemberTest;
	FTurboMCPUndoTestFixture Fixture(*this);
	UBlueprint* const Owner = Fixture.NewBlueprint(AActor::StaticClass(), TEXT("BP_MemberOwner"));
	if (!Owner) return false;
	const FEdGraphPinType Integer = FTurboMCPUndoTestFixture::Type(UEdGraphSchema_K2::PC_Int);
	FBlueprintEditorUtils::AddMemberVariable(Owner, TEXT("Unused"), Integer, TEXT("3"));
	FBlueprintEditorUtils::AddMemberVariable(Owner, TEXT("Score"), Integer, TEXT("7"));
	UEdGraph* const Compute = UBlueprintEditorLibrary::AddFunctionGraph(Owner, TEXT("Compute"));
	UEdGraph* const Refresh = UBlueprintEditorLibrary::AddFunctionGraph(Owner, TEXT("Refresh"));
	if (!TestNotNull(TEXT("First function"), Compute) || !TestNotNull(TEXT("Second function"), Refresh)) return false;
	FBlueprintEditorUtils::AddLocalVariable(Owner, Compute, TEXT("LocalUsed"), Integer, TEXT("5"));
	FBlueprintEditorUtils::AddLocalVariable(Owner, Compute, TEXT("LocalUnused"), Integer, TEXT("5"));
	TArray<UK2Node_FunctionEntry*> Entries;
	Compute->GetNodesOfClass(Entries);
	if (!TestTrue(TEXT("The function has two locals"), Entries.Num() == 1 && Entries[0]->LocalVariables.Num() == 2)) return false;
	FKismetEditorUtilities::CompileBlueprint(Owner);
	const FGuid LocalGuid = Entries[0]->LocalVariables[0].VarGuid;
	FTurboMCPUndoTestFixture::AddNode<UK2Node_VariableGet>(Compute, 200, [LocalGuid](UK2Node_VariableGet* Node)
	{
		Node->VariableReference.SetLocalMember(TEXT("LocalUsed"), TEXT("Compute"), LocalGuid);
	});
	UK2Node_CallFunction* const Call = AddSelfCall(Owner->UbergraphPages[0], TEXT("Refresh"));
	FKismetEditorUtilities::CompileBlueprint(Owner);

	UBlueprint* const Child = Fixture.NewBlueprint(Owner->GeneratedClass, TEXT("BP_MemberChild"));
	if (!Child) return false;
	FTurboMCPUndoTestFixture::AddNode<UK2Node_VariableGet>(Child->UbergraphPages[0], 100, [](UK2Node_VariableGet* Node)
	{
		Node->VariableReference.SetSelfMember(TEXT("Score"));
	});
	FKismetEditorUtilities::CompileBlueprint(Child);
	if (!TestTrue(TEXT("The fixtures compile"), Owner->Status != BS_Error && Child->Status != BS_Error)) return false;

	const FString Asset = Owner->GetPathName();
	const FTurboMCPUndoTestFixture::FCapture Source = FTurboMCPUndoTestFixture::SourceOf({Owner, Child});
	Fixture.ProveWithFailure(TEXT("VarsAdd"), Source, [&] { return FTools::EditTurboMCPVarsAdd(Asset,
		TEXT("Health: float default=100 category=Stats, Label: string private=true, Speed: float exposeOnSpawn=true instanceEditable=true")); }, Asset);
	Fixture.Prove(TEXT("VariableRemove"), Source, [&] { return FTools::EditTurboMCPVariableRemove(Asset, TEXT("Unused"),
		Fixture.Token(FPreviews::PreviewTurboMCPVariableRemove(Asset, TEXT("Unused")))); });
	// The rename also changes the getter in the child package.
	Fixture.Prove(TEXT("VariableRename"), Source, [&] { return FTools::EditTurboMCPVariableRename(Asset, TEXT("Score"), TEXT("Points"),
		Fixture.Token(FPreviews::PreviewTurboMCPVariableRename(Asset, TEXT("Score"), TEXT("Points")))); });
	Fixture.ProveWithFailure(TEXT("LocalVariableAdd"), Source, [&] { return FTools::EditTurboMCPLocalVariableAdd(Asset, TEXT("Compute"), TEXT("LocalNew"), TEXT("int"), TEXT("9")); }, Asset);
	Fixture.Prove(TEXT("LocalVariableRemove"), Source, [&] { return FTools::EditTurboMCPLocalVariableRemove(Asset, TEXT("Compute"), TEXT("LocalUnused"),
		Fixture.Token(FPreviews::PreviewTurboMCPLocalVariableRemove(Asset, TEXT("Compute"), TEXT("LocalUnused")))); }, Asset);
	Fixture.Prove(TEXT("LocalVariableRename"), Source, [&] { return FTools::EditTurboMCPLocalVariableRename(Asset, TEXT("Compute"), TEXT("LocalUsed"), TEXT("LocalRenamed"),
		Fixture.Token(FPreviews::PreviewTurboMCPLocalVariableRename(Asset, TEXT("Compute"), TEXT("LocalUsed"), TEXT("LocalRenamed")))); }, Asset);
	Fixture.Prove(TEXT("FunctionFlags"), Source, [&] { return FTools::EditTurboMCPFunctionFlags(Asset, TEXT("Compute"), TEXT("true"), TEXT("true")); }, Asset);
	Fixture.ProveWithFailure(TEXT("DispatcherAdd"), Source, [&] { return FTools::EditTurboMCPDispatcherAdd(Asset, TEXT("OnScored"), TEXT("Value:int,Label:string")); }, Asset);
	Fixture.ProveWithFailure(TEXT("FunctionAdd"), Source, [&] { return FTools::EditTurboMCPFunctionAdd(Asset, TEXT("Measure"), TEXT("Value:int"), TEXT("Result:bool")); }, Asset);
	Fixture.ProveWithFailure(TEXT("FunctionRename"), Source, [&] { return FTools::EditTurboMCPFunctionRename(Asset, TEXT("Refresh"), TEXT("Reload")); });
	// A new function gets the old name after a redo and before a compile. The call must stay on the renamed function.
	const FGuid RefreshGuid = Refresh->GraphGuid;
	const FString Renamed = FTools::EditTurboMCPFunctionRename(Asset, TEXT("Refresh"), TEXT("Reload"));
	TestTrue(TEXT("The rename can be undone and redone: ") + Renamed, Renamed.StartsWith(TEXT("edited")) && GEditor->UndoTransaction() && GEditor->RedoTransaction());
	const FString Reused = FTools::EditTurboMCPFunctionAdd(Asset, TEXT("Refresh"));
	TestTrue(TEXT("The new function has the old name: ") + Reused, Reused.StartsWith(TEXT("changed")));
	TestTrue(TEXT("The call stays on the renamed function"), Call->FunctionReference.GetMemberName() == TEXT("Reload") && Call->FunctionReference.GetMemberGuid() == RefreshGuid);
	TestTrue(TEXT("The two edits can be undone"), GEditor->UndoTransaction() && GEditor->UndoTransaction() && Refresh->GetName() == TEXT("Refresh"));
	Fixture.Prove(TEXT("FunctionRemove"), Source, [&] { return FTools::EditTurboMCPFunctionRemove(Asset, TEXT("Refresh"), /*AcceptCallers=*/true); }, Asset);
	// A call node without its function exists after this removal, so the add must refresh that node.
	const FString Removed = FTools::EditTurboMCPFunctionRemove(Asset, TEXT("Refresh"), /*AcceptCallers=*/true);
	TestTrue(TEXT("The function of the call is absent: ") + Removed, Removed.StartsWith(TEXT("changed")) && !FunctionNamed(Owner, TEXT("Refresh")));
	// Without a correction, the undo of the add clears this GUID, so a failed add answers "partial".
	TestEqual(TEXT("The call keeps the GUID of the removed function"), Call->FunctionReference.GetMemberGuid(), RefreshGuid);
	Fixture.ProveWithFailure(TEXT("FunctionAdd for an existing call"), Source, [&] { return FTools::EditTurboMCPFunctionAdd(Asset, TEXT("Refresh")); }, Asset);
	TestTrue(TEXT("The removal can be undone after the add was undone"), GEditor->UndoTransaction() && FunctionNamed(Owner, TEXT("Refresh")) == Refresh);

	// A string default keeps its letter case, so a different case is a different default.
	auto AddNote = [&](const TCHAR* Default) { return FTools::EditTurboMCPLocalVariableAdd(Asset, TEXT("Compute"), TEXT("Note"), TEXT("string"), Default); };
	TestTrue(TEXT("The local is new"), AddNote(TEXT("Ready")).StartsWith(TEXT("edited")));
	TestTrue(TEXT("The same default is no change"), AddNote(TEXT("Ready")).StartsWith(TEXT("unchanged")));
	TestTrue(TEXT("A default in another letter case is refused"), AddNote(TEXT("ready")).StartsWith(TEXT("error: A local with this name")));

	for (UBlueprint* const Blueprint : {Owner, Child})
	{
		FKismetEditorUtilities::CompileBlueprint(Blueprint);
		TestTrue(Blueprint->GetName() + TEXT(" compiles after the undo steps"), Blueprint->Status != BS_Error);
	}
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPUndoChildNameTest, "TurboMCP.Undo.ChildNames",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// The engine renames a member of a loaded child when its parent gets a member with the same name.
bool FTurboMCPUndoChildNameTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPUndoMemberTest;
	FTurboMCPUndoTestFixture Fixture(*this);
	UBlueprint* const Owner = Fixture.NewBlueprint(AActor::StaticClass(), TEXT("BP_NameOwner"));
	UBlueprint* const Source = Fixture.NewBlueprint(AActor::StaticClass(), TEXT("BP_NameSource"));
	if (!Owner || !Source) return false;
	const FEdGraphPinType Integer = FTurboMCPUndoTestFixture::Type(UEdGraphSchema_K2::PC_Int);
	FKismetEditorUtilities::CompileBlueprint(Owner);
	UBlueprint* const Child = Fixture.NewBlueprint(Owner->GeneratedClass, TEXT("BP_NameChild"));
	if (!Child) return false;
	FBlueprintEditorUtils::AddMemberVariable(Child, TEXT("Health"), Integer);
	UBlueprintEditorLibrary::AddFunctionGraph(Child, TEXT("Heal"));
	FBlueprintEditorUtils::AddMemberVariable(Source, TEXT("Health"), Integer);
	UBlueprintEditorLibrary::AddFunctionGraph(Source, TEXT("Heal"));
	for (UBlueprint* const Blueprint : {Child, Source}) FKismetEditorUtilities::CompileBlueprint(Blueprint);

	const FString Asset = Owner->GetPathName(), From = Source->GetPathName();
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
	Refuses(TEXT("VarsAdd"), TEXT("Health"), FTools::EditTurboMCPVarsAdd(Asset, TEXT("Speed: float, Health: int")));
	Refuses(TEXT("VarsAdd with the name of a function"), TEXT("Heal"), FTools::EditTurboMCPVarsAdd(Asset, TEXT("Heal: int")));
	Refuses(TEXT("FunctionAdd"), TEXT("Heal"), FTools::EditTurboMCPFunctionAdd(Asset, TEXT("Heal")));
	Refuses(TEXT("FunctionAdd with the name of a variable"), TEXT("Health"), FTools::EditTurboMCPFunctionAdd(Asset, TEXT("Health")));
	Refuses(TEXT("DispatcherAdd preview"), TEXT("Health"), FPreviews::PreviewTurboMCPDispatcherAdd(Asset, TEXT("Health"), FString()));
	Refuses(TEXT("DispatcherAdd"), TEXT("Health"), FTools::EditTurboMCPDispatcherAdd(Asset, TEXT("Health"), FString()));
	Refuses(TEXT("MergeMembers preview"), TEXT("Health"), FPreviews::PreviewTurboMCPMergeMembers(From, Asset, FString()));
	Refuses(TEXT("MergeMembers"), TEXT("Heal"), FTools::EditTurboMCPMergeMembers(From, Asset, FString()));
	Refuses(TEXT("GraphTransfer preview"), TEXT("Heal"), FPreviews::PreviewTurboMCPGraphTransfer(From, TEXT("Heal"), Asset, FString()));
	Refuses(TEXT("GraphTransfer"), TEXT("Heal"), FTools::EditTurboMCPGraphTransfer(From, TEXT("Heal"), Asset, FString()));

	const FString Added = FTools::EditTurboMCPVarsAdd(Asset, TEXT("Speed: float"));
	TestTrue(TEXT("A free name is added, and the answer gives the limit of the check: ") + Added,
		Added.StartsWith(TEXT("changed: ")) && Added.Contains(TEXT("Child Blueprints that are not loaded were not checked")));

	// The engine changes only the members of a child. A local variable, a macro, a collapsed graph and an event page keep their names.
	FTools::EditTurboMCPFunctionAdd(Asset, TEXT("Cure"), FString(), TEXT("Amount:int"));
	for (UBlueprint* const Blueprint : {Owner, Child}) FKismetEditorUtilities::CompileBlueprint(Blueprint);
	const FString Override = FTools::EditTurboMCPOverrideAdd(Child->GetPathName(), TEXT("Cure"));
	UEdGraph* const Heal = FunctionNamed(Child, TEXT("Heal"));
	if (!TestTrue(TEXT("The child overrides the function: ") + Override, Heal && FunctionNamed(Child, TEXT("Cure")))) return false;
	auto NewGraph = [Child](const TCHAR* Name) { return FBlueprintEditorUtils::CreateNewGraph(Child, Name, UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass()); };
	FBlueprintEditorUtils::AddLocalVariable(Child, Heal, TEXT("Index"), Integer);
	UEdGraph* const Macro = NewGraph(TEXT("Twist"));
	FBlueprintEditorUtils::AddMacroGraph(Child, Macro, true, nullptr);
	UEdGraph* const Page = NewGraph(TEXT("Extra"));
	FBlueprintEditorUtils::AddUbergraphPage(Child, Page);
	FTurboMCPUndoTestFixture::AddNode<UK2Node_CustomEvent>(Page, 0, [](UK2Node_CustomEvent* Node) { Node->CustomFunctionName = TEXT("Shout"); });
	UEdGraph* const Collapsed = FTurboMCPUndoTestFixture::AddNode<UK2Node_Composite>(Page, 300, [](UK2Node_Composite*) {})->BoundGraph;
	if (!TestNotNull(TEXT("Collapsed graph"), Collapsed)) return false;
	Collapsed->Rename(TEXT("Fold"), nullptr, REN_DontCreateRedirectors);
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Child);
	FKismetEditorUtilities::CompileBlueprint(Child);

	const FString Event = FTools::EditTurboMCPFunctionAdd(Asset, TEXT("Shout"));
	TestTrue(TEXT("The name of a custom event is refused: ") + Event, Event.StartsWith(TEXT("unchanged: ")) && Event.Contains(TEXT("child conflict: Shout in ")));
	// The override of the child would get the name of its macro.
	const FString Renamed = FTools::EditTurboMCPFunctionRename(Asset, TEXT("Cure"), TEXT("Twist"));
	TestTrue(TEXT("The rename of an override onto a macro is refused: ") + Renamed, Renamed.StartsWith(TEXT("error: NewName conflicts in child Blueprint: ") + Child->GetPathName()));
	const FString Variables = FTools::EditTurboMCPVarsAdd(Asset, TEXT("Index: int, Extra: int, Fold: int"));
	TestTrue(TEXT("A name that is not a member of the child is added: ") + Variables, Variables.StartsWith(TEXT("changed: ")));
	const FString Function = FTools::EditTurboMCPFunctionAdd(Asset, TEXT("Twist"));
	TestTrue(TEXT("A function with the name of a macro of the child is added: ") + Function, FunctionNamed(Owner, TEXT("Twist")) != nullptr);
	for (UBlueprint* const Blueprint : {Owner, Child}) FKismetEditorUtilities::CompileBlueprint(Blueprint);
	TestTrue(TEXT("The parent and the child compile"), Owner->Status != BS_Error && Child->Status != BS_Error);
	TArray<UK2Node_FunctionEntry*> Entries;
	Heal->GetNodesOfClass(Entries);
	TestTrue(TEXT("The child keeps its names"), Entries.Num() == 1 && Entries[0]->LocalVariables.Num() == 1 && Entries[0]->LocalVariables[0].VarName == TEXT("Index")
		&& Macro->GetName() == TEXT("Twist") && Page->GetName() == TEXT("Extra") && Collapsed->GetName() == TEXT("Fold"));

	// A Blueprint that implements an interface is a child of it, also before its next compile.
	UBlueprint* const Interface = Fixture.NewBlueprint(UInterface::StaticClass(), TEXT("BPI_Name"), BPTYPE_Interface);
	if (!Interface) return false;
	FTools::EditTurboMCPFunctionAdd(Interface->GetPathName(), TEXT("Notify"));
	FKismetEditorUtilities::CompileBlueprint(Interface);
	const FString Implemented = FTools::EditTurboMCPInterfaceAdd(Child->GetPathName(), Interface->GetPathName());
	TestTrue(TEXT("The child implements the interface: ") + Implemented, Implemented.StartsWith(TEXT("edited")));
	const FString InInterface = FTools::EditTurboMCPFunctionAdd(Interface->GetPathName(), TEXT("Health"));
	TestTrue(TEXT("A function of the interface with the name of a member is refused: ") + InInterface,
		InInterface.StartsWith(TEXT("unchanged: ")) && InInterface.Contains(TEXT("child conflict: Health in ") + Child->GetPathName()));
	const FString OnMacro = FTools::EditTurboMCPFunctionAdd(Interface->GetPathName(), TEXT("Twist"));
	TestTrue(TEXT("A function of the interface with the name of a macro is refused: ") + OnMacro, OnMacro.Contains(TEXT("child conflict: Twist in ") + Child->GetPathName()));
	TestTrue(TEXT("The child keeps its variable"), FBlueprintEditorUtils::FindNewVariableIndex(Child, TEXT("Health")) != INDEX_NONE);
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPUndoChildMemberTest, "TurboMCP.Undo.ChildMembers",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// An extracted function, an override and a local variable also change a member of a loaded child with the same name.
bool FTurboMCPUndoChildMemberTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPUndoMemberTest;
	FTurboMCPUndoTestFixture Fixture(*this);
	UBlueprint* const Base = Fixture.NewBlueprint(AActor::StaticClass(), TEXT("BP_MemberBase"));
	if (!Base) return false;
	// A function with an output has a graph as its override, and not an event.
	FTools::EditTurboMCPFunctionAdd(Base->GetPathName(), TEXT("Total"), TEXT("Value:int"), TEXT("Sum:int"));
	FKismetEditorUtilities::CompileBlueprint(Base);
	UBlueprint* const Owner = Fixture.NewBlueprint(Base->GeneratedClass, TEXT("BP_MemberParent"));
	if (!Owner) return false;
	const FString Asset = Owner->GetPathName();
	FTools::EditTurboMCPFunctionAdd(Asset, TEXT("Twice"), TEXT("Number:int"), TEXT("Left:int, Right:int"));
	UEdGraph* const Twice = FunctionNamed(Owner, TEXT("Twice"));
	if (!TestNotNull(TEXT("Function graph"), Twice)) return false;
	TArray<UK2Node_FunctionEntry*> Entries;
	TArray<UK2Node_FunctionResult*> Results;
	Twice->GetNodesOfClass(Entries);
	Twice->GetNodesOfClass(Results);
	if (!TestTrue(TEXT("The function has one entry and one result"), Entries.Num() == 1 && Results.Num() == 1)) return false;
	UK2Node_CallFunction* const Add = FTurboMCPUndoTestFixture::AddNode<UK2Node_CallFunction>(Twice, 300, [](UK2Node_CallFunction* Node)
	{
		Node->SetFromFunction(UKismetMathLibrary::StaticClass()->FindFunctionByName(TEXT("Add_IntInt")));
	});
	const UEdGraphSchema_K2* const Schema = GetDefault<UEdGraphSchema_K2>();
	TestTrue(TEXT("The calculation has links"), Schema->TryCreateConnection(Entries[0]->FindPinChecked(TEXT("Number")), Add->FindPinChecked(TEXT("A")))
		&& Schema->TryCreateConnection(Add->GetReturnValuePin(), Results[0]->FindPinChecked(TEXT("Left")))
		&& Schema->TryCreateConnection(Add->GetReturnValuePin(), Results[0]->FindPinChecked(TEXT("Right"))));
	FTools::EditTurboMCPLocalVariableAdd(Asset, TEXT("Twice"), TEXT("Step"), TEXT("int"), FString());
	FKismetEditorUtilities::CompileBlueprint(Owner);

	UBlueprint* const Child = Fixture.NewBlueprint(Owner->GeneratedClass, TEXT("BP_MemberChild"));
	if (!Child) return false;
	const FEdGraphPinType Integer = FTurboMCPUndoTestFixture::Type(UEdGraphSchema_K2::PC_Int);
	FBlueprintEditorUtils::AddMemberVariable(Child, TEXT("Health"), Integer);
	const FString Overridden = FTools::EditTurboMCPOverrideAdd(Child->GetPathName(), TEXT("Total"));
	TestTrue(TEXT("The child overrides the function: ") + Overridden, Overridden.StartsWith(TEXT("changed")) && FunctionNamed(Child, TEXT("Total")));
	FKismetEditorUtilities::CompileBlueprint(Child);
	if (!TestTrue(TEXT("The fixtures compile"), Owner->Status != BS_Error && Child->Status != BS_Error)) return false;

	const FTurboMCPUndoTestFixture::FCompare Before = FTurboMCPUndoTestFixture::SourceOf({Owner, Child})();
	const int32 Steps = Fixture.Steps();
	auto Refuses = [&](const TCHAR* Tool, const TCHAR* Member, const FString& Answer)
	{
		AddInfo(Answer);
		TestTrue(FString(Tool) + TEXT(" names the child and the member"), (Answer.StartsWith(TEXT("unchanged")) || Answer.StartsWith(TEXT("error:")))
			&& Answer.Contains(Child->GetPathName()) && Answer.Contains(Member));
		TestEqual(FString(Tool) + TEXT(" changes neither Blueprint"), Before(), FString());
		TestEqual(FString(Tool) + TEXT(" makes no undo step"), Fixture.Steps(), Steps);
	};
	const FString Node = TurboMCPNodeId::MakeForNode(Add, true);
	for (const TCHAR* const Name : {TEXT("Health"), TEXT("Total2")})
	{
		const FString Preview = FPreviews::PreviewTurboMCPGraphCollapse(Asset, TEXT("Twice"), {Node}, Name, TEXT("function"));
		if (FString(Name) == TEXT("Health")) Refuses(TEXT("GraphCollapse preview"), Name, Preview);
		else TestTrue(TEXT("GraphCollapse accepts a free name: ") + Preview, Preview.StartsWith(TEXT("would change")));
	}
	Refuses(TEXT("GraphCollapse"), TEXT("Health"), FTools::EditTurboMCPGraphCollapse(Asset, TEXT("Twice"), {Node}, TEXT("Health"), TEXT("function")));
	Refuses(TEXT("OverrideAdd preview"), TEXT("Total"), FPreviews::PreviewTurboMCPOverrideAdd(Asset, TEXT("Total")));
	Refuses(TEXT("OverrideAdd"), TEXT("Total"), FTools::EditTurboMCPOverrideAdd(Asset, TEXT("Total")));
	Refuses(TEXT("LocalVariableAdd preview"), TEXT("Health"), FPreviews::PreviewTurboMCPLocalVariableAdd(Asset, TEXT("Twice"), TEXT("Health"), TEXT("int"), FString()));
	Refuses(TEXT("LocalVariableAdd"), TEXT("Health"), FTools::EditTurboMCPLocalVariableAdd(Asset, TEXT("Twice"), TEXT("Health"), TEXT("int"), FString()));
	Refuses(TEXT("LocalVariableRename preview"), TEXT("Health"), FPreviews::PreviewTurboMCPLocalVariableRename(Asset, TEXT("Twice"), TEXT("Step"), TEXT("Health")));
	Refuses(TEXT("LocalVariableRename"), TEXT("Health"), FTools::EditTurboMCPLocalVariableRename(Asset, TEXT("Twice"), TEXT("Step"), TEXT("Health"), FString()));
	Refuses(TEXT("LocalVars preview"), TEXT("Health"), FPreviews::PreviewTurboMCPLocalVars(Asset, TEXT("Twice"), TEXT("{\"") + Node + TEXT(":ReturnValue\":\"Health\"}")));
	// The compiler does not compare a function of the child with a local variable of the parent.
	const FString Function = FPreviews::PreviewTurboMCPLocalVariableAdd(Asset, TEXT("Twice"), TEXT("Total"), TEXT("int"), FString());
	TestTrue(TEXT("A local variable can have the name of a function of the child: ") + Function, Function.StartsWith(TEXT("preview:")));

	// The engine calls without the checks change the child. These are the reasons for the refusals.
	AddExpectedMessagePlain(TEXT("conflicting name"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 0);
	UBlueprintEditorLibrary::AddFunctionOverride(Owner, TEXT("Total"));
	TestNull(TEXT("The engine renames the override of the child"), FunctionNamed(Child, TEXT("Total")));
	FBlueprintEditorUtils::AddLocalVariable(Owner, Twice, TEXT("Health"), Integer);
	FKismetEditorUtilities::CompileBlueprint(Child);
	TestEqual(TEXT("The compile renames the variable of the child"), FBlueprintEditorUtils::FindNewVariableIndex(Child, TEXT("Health")), static_cast<int32>(INDEX_NONE));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPUndoContractTest, "TurboMCP.Undo.Contracts",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// Interfaces, member merges and overrides: the engine creates graphs in the target for each of them.
bool FTurboMCPUndoContractTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPUndoMemberTest;
	FTurboMCPUndoTestFixture Fixture(*this);
	UBlueprint* const Interface = Fixture.NewBlueprint(UInterface::StaticClass(), TEXT("BPI_Contract"), BPTYPE_Interface);
	UBlueprint* const Owner = Fixture.NewBlueprint(AActor::StaticClass(), TEXT("BP_ContractOwner"));
	if (!Interface || !Owner) return false;
	const FString Asset = Owner->GetPathName();
	const FEdGraphPinType Integer = FTurboMCPUndoTestFixture::Type(UEdGraphSchema_K2::PC_Int);

	// A function with an output needs a graph; a function without one becomes an event.
	UEdGraph* const ReadState = UBlueprintEditorLibrary::AddFunctionGraph(Interface, TEXT("ReadState"));
	UBlueprintEditorLibrary::AddFunctionGraph(Interface, TEXT("Notify"));
	TArray<UK2Node_FunctionEntry*> Entries;
	ReadState->GetNodesOfClass(Entries);
	if (!TestEqual(TEXT("One declaration entry"), Entries.Num(), 1)) return false;
	FBlueprintEditorUtils::FindOrCreateFunctionResultNode(Entries[0])->CreateUserDefinedPin(TEXT("State"), Integer, EGPD_Input, false);
	FKismetEditorUtilities::CompileBlueprint(Interface);

	const FTurboMCPUndoTestFixture::FCapture OwnerSource = FTurboMCPUndoTestFixture::SourceOf({Owner});
	const FString InterfacePath = Interface->GetPathName();
	auto AddInterface = [&] { return FTools::EditTurboMCPInterfaceAdd(Asset, InterfacePath); };
	Fixture.ProveWithFailure(TEXT("InterfaceAdd"), OwnerSource, AddInterface, Asset);
	const FString Added = AddInterface();
	const FString Implemented = FTools::EditTurboMCPOverrideAdd(Asset, TEXT("Notify"));
	TestTrue(TEXT("The interface event has a body: ") + Implemented, Added.StartsWith(TEXT("edited")) && GiveBody(Owner, TEXT("Notify")));
	const FString RemovePreview = FPreviews::PreviewTurboMCPInterfaceRemove(Asset, InterfacePath);
	TestTrue(TEXT("The preview names the children that it does not update: ") + RemovePreview, RemovePreview.Contains(TEXT("Child Blueprints that are not loaded are not updated.")));
	Fixture.ProveWithFailure(TEXT("InterfaceRemove"), OwnerSource, [&]
	{
		return FTools::EditTurboMCPInterfaceRemove(Asset, InterfacePath,
			Fixture.Token(FPreviews::PreviewTurboMCPInterfaceRemove(Asset, InterfacePath), TEXT("\nconfirmation: ")));
	}, Asset);

	// The parent function has an output, so its override is a graph and not an event.
	FTools::EditTurboMCPFunctionAdd(Asset, TEXT("Total"), TEXT("Value:int"), TEXT("Sum:int"));
	FTools::EditTurboMCPVarsAdd(Asset, TEXT("Speed: float default=4"));
	FTools::EditTurboMCPDispatcherAdd(Asset, TEXT("OnFetched"), TEXT("Value:int"));
	FTurboMCPUndoTestFixture::AddNode<UK2Node_CustomEvent>(Owner->UbergraphPages[0], 800, [](UK2Node_CustomEvent* Node)
	{
		Node->CustomFunctionName = TEXT("Announce");
	});
	FKismetEditorUtilities::CompileBlueprint(Owner);
	if (!TestTrue(TEXT("The owner compiles"), Owner->Status != BS_Error)) return false;

	UBlueprint* const Target = Fixture.NewBlueprint(AActor::StaticClass(), TEXT("BP_MergeTarget"));
	UBlueprint* const Child = Fixture.NewBlueprint(Owner->GeneratedClass, TEXT("BP_ContractChild"));
	if (!Target || !Child) return false;
	const FString TargetAsset = Target->GetPathName(), ChildAsset = Child->GetPathName();
	Fixture.ProveWithFailure(TEXT("MergeMembers"), FTurboMCPUndoTestFixture::SourceOf({Owner, Target}),
		[&] { return FTools::EditTurboMCPMergeMembers(Asset, TargetAsset); }, TargetAsset);

	// The number of undo steps of the engine calls without the transaction of the tool (R8c question Q1).
	const FTurboMCPUndoTestFixture::FCapture ChildSource = FTurboMCPUndoTestFixture::SourceOf({Child});
	const int32 StepsBefore = Fixture.Steps();
	UBlueprintEditorLibrary::AddFunctionOverride(Child, TEXT("Total"));
	const int32 FunctionSteps = Fixture.Steps() - StepsBefore;
	UBlueprintEditorLibrary::AddEventOverride(Child, TEXT("ReceiveDestroyed"), FIntPoint(0, 0));
	const int32 EventSteps = Fixture.Steps() - StepsBefore - FunctionSteps;
	AddInfo(FString::Printf(TEXT("engine undo steps: function override=%d; event override=%d"), FunctionSteps, EventSteps));
	while (Fixture.Steps() > StepsBefore && GEditor->UndoTransaction())
	{
	}
	const TPair<const TCHAR*, const TCHAR*> Overrides[] = {{TEXT("Total"), TEXT("function")}, {TEXT("ReceiveDestroyed"), TEXT("event")}};
	for (const TPair<const TCHAR*, const TCHAR*>& Override : Overrides)
	{
		auto Add = [&] { return FTools::EditTurboMCPOverrideAdd(ChildAsset, Override.Key); };
		Fixture.ProveWithFailure(*FString::Printf(TEXT("OverrideAdd %s"), Override.Value), ChildSource, Add, ChildAsset);
		TestTrue(TEXT("The override exists for the removal"), Add().StartsWith(TEXT("changed")));
	}
	TestTrue(TEXT("The event override has a body"), GiveBody(Child, TEXT("ReceiveDestroyed")));
	for (const TPair<const TCHAR*, const TCHAR*>& Override : Overrides)
	{
		Fixture.ProveWithFailure(*FString::Printf(TEXT("OverrideRemove %s"), Override.Value), ChildSource,
			[&] { return FTools::EditTurboMCPOverrideRemove(ChildAsset, Override.Key); }, ChildAsset);
	}

	for (UBlueprint* const Blueprint : {Owner, Target, Child})
	{
		FKismetEditorUtilities::CompileBlueprint(Blueprint);
		TestTrue(Blueprint->GetName() + TEXT(" compiles after the undo steps"), Blueprint->Status != BS_Error);
	}
	return !HasAnyErrors();
}
#endif
