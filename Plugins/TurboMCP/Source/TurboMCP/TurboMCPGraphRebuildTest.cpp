// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPGraphTestFixture.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "K2Node_IfThenElse.h"
#include "K2Node_VariableSet.h"
#include "Misc/AutomationTest.h"

// The link edits next to a node that rebuilds its pins when a pin loses its last link: a macro node or an Enum to
// String node. The tests with a split pin are separate, because a stale pin stops the editor there.
namespace TurboMCPGraphRebuildTest
{
	const TCHAR* const PrintType = TEXT("Function|/Script/Engine.KismetSystemLibrary:PrintString");

	FString SwapPreview(const FTurboMCPGraphTestFixture& F, const UEdGraphNode* Node, const FString& TypeId)
	{
		return UTurboMCPPreviewToolset::PreviewTurboMCPGraphSwapCall(F.Asset(), F.Graph->GetName(), F.Id(Node), TypeId, TEXT("false"));
	}

	FString Swap(const FTurboMCPGraphTestFixture& F, const UEdGraphNode* Node, const FString& TypeId)
	{
		return UTurboMCPEditToolset::EditTurboMCPGraphSwapCall(F.Asset(), F.Graph->GetName(), F.Id(Node), TypeId, TEXT("false"));
	}

	FString Repoint(const FTurboMCPGraphTestFixture& F, const UEdGraphNode* Source, const TCHAR* SourcePin, const UEdGraphNode* Target, const TCHAR* TargetPin)
	{
		return UTurboMCPEditToolset::EditTurboMCPGraphRepoint(F.Asset(), F.Graph->GetName(), F.Id(Source), SourcePin,
			F.Id(Target), TEXT(""), TargetPin, TEXT("true"));
	}

	/** The one node that the pin links to, or null. */
	UEdGraphNode* Peer(const UEdGraphNode* Node, const TCHAR* PinName)
	{
		const UEdGraphPin* Pin = Node->FindPin(PinName);
		return Pin != nullptr && Pin->LinkedTo.Num() == 1 ? Pin->LinkedTo[0]->GetOwningNode() : nullptr;
	}

	/** A branch on the loop body gives no single exit for the node that the loop body runs now. */
	FString BranchOnLoopBody(const FTurboMCPGraphTestFixture& F, const UEdGraphNode* Loop)
	{
		UK2Node_IfThenElse* Probe = NewObject<UK2Node_IfThenElse>(GetTransientPackage());
		return FString::Printf(TEXT("(\"%s\"\n execute (-> %s:LoopBody)\n)\n"), *TurboMCPNodeId::GetNodeTypeId(Probe), *F.Id(Loop));
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPSwapRebuildTest, "TurboMCP.GraphLinks.SwapNextToMacro",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPSwapRebuildTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphRebuildTest;
	FTurboMCPGraphTestFixture F(TEXT("SwapRebuild"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_VariableGet* Names = F.AddGetter(TEXT("Names"));
	UK2Node_MacroInstance* Loop = F.AddStockMacro(TEXT("ForEachLoop"));
	UK2Node_MacroInstance* Gate = F.AddStockMacro(TEXT("Gate"));
	UK2Node_CallFunction* Print = F.AddPrint();
	if (!TestTrue(TEXT("Stock macros"), Loop != nullptr && Gate != nullptr)) return false;
	TestTrue(TEXT("Fixture linked"), F.Link(Names, TEXT("Names"), Loop, TEXT("Array")) && F.Link(Loop, TEXT("LoopBody"), Print, TEXT("execute"))
		&& F.Link(Loop, TEXT("Array Element"), Print, TEXT("InString")) && F.Link(Print, TEXT("then"), Gate, TEXT("Enter")));
	const FString Changed = Swap(F, Print, PrintType);
	AddInfo(Changed);
	if (!TestTrue(TEXT("Swap in a loop body"), Changed.StartsWith(TEXT("changed:")))) return false;
	UEdGraphNode* New = Peer(Loop, TEXT("LoopBody"));
	if (!TestTrue(TEXT("The loop runs the new call"), New != nullptr && New != Print)) return false;
	TestTrue(TEXT("The links of both macros moved"), F.Linked(Loop, TEXT("Array Element"), New, TEXT("InString"))
		&& F.Linked(New, TEXT("then"), Gate, TEXT("Enter")) && F.Linked(Names, TEXT("Names"), Loop, TEXT("Array")));

	UK2Node_CallFunction* Role = F.AddCall(AActor::StaticClass(), TEXT("GetLocalRole"));
	UK2Node_GetEnumeratorNameAsString* Text = F.AddEnumToString();
	TestTrue(TEXT("Enum fixture linked"), F.Link(Role, TEXT("ReturnValue"), Text, TEXT("Enumerator")));
	const FString EnumChanged = Swap(F, Role, TEXT("Function|/Script/Engine.Actor:GetRemoteRole"));
	AddInfo(EnumChanged);
	TestTrue(TEXT("Swap before an Enum to String node"), EnumChanged.StartsWith(TEXT("changed:")));
	const UK2Node_CallFunction* NewRole = Cast<UK2Node_CallFunction>(Peer(Text, TEXT("Enumerator")));
	TestTrue(TEXT("Enum to String reads the new call"), NewRole != nullptr && NewRole->FunctionReference.GetMemberName() == TEXT("GetRemoteRole"));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPSwapRebuildSplitTest, "TurboMCP.GraphLinks.SwapNextToSplitMacro",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPSwapRebuildSplitTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphRebuildTest;
	FTurboMCPGraphTestFixture F(TEXT("SwapRebuildSplit"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_VariableGet* Points = F.AddGetter(TEXT("Points"));
	UK2Node_MacroInstance* Loop = F.AddStockMacro(TEXT("ForEachLoop"));
	UK2Node_MacroInstance* User = F.AddUserMacro();
	UK2Node_CallFunction* Print = F.AddPrint();
	if (!TestTrue(TEXT("Macros"), Loop != nullptr && User != nullptr)) return false;
	TestTrue(TEXT("Fixture linked"), F.Link(Points, TEXT("Points"), Loop, TEXT("Array")) && F.Link(Loop, TEXT("LoopBody"), Print, TEXT("execute"))
		&& F.Link(Print, TEXT("then"), User, TEXT("Run")));
	TestTrue(TEXT("Pins split"), F.Split(Loop, TEXT("Array Element")) && F.Split(User, TEXT("Out")));
	const FString Preview = SwapPreview(F, Print, PrintType);
	TestTrue(TEXT("Preview accepts"), Preview.Contains(TEXT("links to migrate: 2")));
	const FString Changed = Swap(F, Print, PrintType);
	AddInfo(Changed);
	if (!TestTrue(TEXT("Swap next to split macro pins"), Changed.StartsWith(TEXT("changed:")))) return false;
	UEdGraphNode* New = Peer(Loop, TEXT("LoopBody"));
	TestTrue(TEXT("Both links moved"), New != nullptr && New != Print && F.Linked(New, TEXT("then"), User, TEXT("Run")));
	TestTrue(TEXT("The pins stay split"), F.IsSplit(Loop, TEXT("Array Element")) && F.IsSplit(User, TEXT("Out")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPRepointRebuildTest, "TurboMCP.GraphLinks.RepointMacroReader",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPRepointRebuildTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphRebuildTest;
	FTurboMCPGraphTestFixture F(TEXT("RepointRebuild"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_VariableGet* Points = F.AddGetter(TEXT("Points"));
	UK2Node_VariableGet* OtherPoints = F.AddGetter(TEXT("OtherPoints"));
	UK2Node_MacroInstance* Loop = F.AddStockMacro(TEXT("ForEachLoop"));
	if (!TestNotNull(TEXT("ForEachLoop"), Loop)) return false;
	UK2Node_VariableSet* Store = F.Add<UK2Node_VariableSet>([](UK2Node_VariableSet* Node) { Node->VariableReference.SetSelfMember(TEXT("OtherPoints")); });
	TestTrue(TEXT("Fixture linked"), F.Link(Points, TEXT("Points"), Store, TEXT("OtherPoints")) && F.Link(Points, TEXT("Points"), Loop, TEXT("Array")));
	const FString Changed = Repoint(F, Points, TEXT("Points"), OtherPoints, TEXT("OtherPoints"));
	AddInfo(Changed);
	TestTrue(TEXT("Repoint of two readers"), Changed.StartsWith(TEXT("changed: repointed 2 reader(s)")));
	TestTrue(TEXT("Both readers moved"), F.Linked(OtherPoints, TEXT("OtherPoints"), Loop, TEXT("Array")) && F.Linked(OtherPoints, TEXT("OtherPoints"), Store, TEXT("OtherPoints")));

	UK2Node_VariableGet* ModeA = F.AddGetter(TEXT("ModeA"));
	UK2Node_VariableGet* ModeB = F.AddGetter(TEXT("ModeB"));
	UK2Node_GetEnumeratorNameAsString* Text = F.AddEnumToString();
	TestTrue(TEXT("Enum fixture linked"), F.Link(ModeA, TEXT("ModeA"), Text, TEXT("Enumerator")));
	const FString EnumChanged = Repoint(F, ModeA, TEXT("ModeA"), ModeB, TEXT("ModeB"));
	AddInfo(EnumChanged);
	TestTrue(TEXT("Repoint of an Enum to String node"), EnumChanged.StartsWith(TEXT("changed:")) && F.Linked(ModeB, TEXT("ModeB"), Text, TEXT("Enumerator")));

	// The source is a Gate, which loses its last link.
	UK2Node_MacroInstance* Gate = F.AddStockMacro(TEXT("Gate"));
	UK2Node_CustomEvent* Event = F.AddEvent(TEXT("Start"));
	UK2Node_CallFunction* Print = F.AddPrint();
	if (!TestNotNull(TEXT("Gate"), Gate)) return false;
	TestTrue(TEXT("Gate fixture linked"), F.Link(Gate, TEXT("Exit"), Print, TEXT("execute")));
	const FString GateChanged = Repoint(F, Gate, TEXT("Exit"), Event, TEXT("then"));
	AddInfo(GateChanged);
	TestTrue(TEXT("Repoint away from a Gate"), GateChanged.StartsWith(TEXT("changed:")) && F.Linked(Event, TEXT("then"), Print, TEXT("execute")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPRepointRebuildSplitTest, "TurboMCP.GraphLinks.RepointSplitMacroReader",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPRepointRebuildSplitTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphRebuildTest;
	FTurboMCPGraphTestFixture F(TEXT("RepointRebuildSplit"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_VariableGet* Points = F.AddGetter(TEXT("Points"));
	UK2Node_VariableGet* OtherPoints = F.AddGetter(TEXT("OtherPoints"));
	UK2Node_MacroInstance* Loop = F.AddStockMacro(TEXT("ForEachLoop"));
	if (!TestNotNull(TEXT("ForEachLoop"), Loop)) return false;
	TestTrue(TEXT("Fixture linked"), F.Link(Points, TEXT("Points"), Loop, TEXT("Array")));
	TestTrue(TEXT("Array element split"), F.Split(Loop, TEXT("Array Element")));
	const FString Changed = Repoint(F, Points, TEXT("Points"), OtherPoints, TEXT("OtherPoints"));
	AddInfo(Changed);
	TestTrue(TEXT("Repoint of a loop with a split pin"), Changed.StartsWith(TEXT("changed:")) && F.Linked(OtherPoints, TEXT("OtherPoints"), Loop, TEXT("Array")));
	TestTrue(TEXT("The pin stays split"), F.IsSplit(Loop, TEXT("Array Element")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPAppendRebuildSplitTest, "TurboMCP.GraphLinks.AppendOnSplitMacro",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPAppendRebuildSplitTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphRebuildTest;
	FTurboMCPGraphTestFixture F(TEXT("AppendRebuildSplit"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_VariableGet* Points = F.AddGetter(TEXT("Points"));
	UK2Node_CustomEvent* Event = F.AddEvent(TEXT("Start"));
	UK2Node_MacroInstance* Loop = F.AddStockMacro(TEXT("ForEachLoop"));
	UK2Node_CallFunction* Print = F.AddPrint();
	if (!TestNotNull(TEXT("ForEachLoop"), Loop)) return false;
	TestTrue(TEXT("Fixture linked"), F.Link(Event, TEXT("then"), Loop, TEXT("Exec")) && F.Link(Points, TEXT("Points"), Loop, TEXT("Array"))
		&& F.Link(Loop, TEXT("LoopBody"), Print, TEXT("execute")));
	TestTrue(TEXT("Array element split"), F.Split(Loop, TEXT("Array Element")));
	const FString Before = F.State();
	const FString Text = BranchOnLoopBody(F, Loop);
	const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPGraphAppend(F.Asset(), F.Graph->GetName(), Text);
	AddInfo(Preview);
	TestTrue(TEXT("Preview refuses the ambiguous continuation"), Preview.Contains(TEXT("continuation could not be made unambiguously")));
	const FString Edit = UTurboMCPEditToolset::EditTurboMCPGraphAppend(F.Asset(), F.Graph->GetName(), Text);
	TestTrue(TEXT("Edit refuses the ambiguous continuation"), Edit.Contains(TEXT("continuation could not be made unambiguously")));
	TestEqual(TEXT("The graph is unchanged"), F.State(), Before);
	return !HasAnyErrors();
}
#endif
