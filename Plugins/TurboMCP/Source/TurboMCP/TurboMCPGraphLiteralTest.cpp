// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPGraphTestFixture.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "EdGraphNode_Comment.h"
#include "Editor.h"
#include "K2Node_MakeArray.h"
#include "K2Node_Select.h"
#include "K2Node_SpawnActorFromClass.h"
#include "GameFramework/Pawn.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/AutomationTest.h"
#include "UObject/UObjectGlobals.h"

// The literals that the pin default tool, Patch and Append write.
namespace TurboMCPGraphLiteralTest
{
	const TCHAR* const ExistingSound = TEXT("/Engine/EngineSounds/WhiteNoise.WhiteNoise");
	const TCHAR* const MissingAsset = TEXT("/Game/TurboMCPMissing/Missing.Missing");

	FString SetPin(const FTurboMCPGraphTestFixture& F, const UEdGraphNode* Node, const TCHAR* Pin, const FString& Value)
	{
		return UTurboMCPEditToolset::EditTurboMCPPinDefault(F.Asset(), F.Graph->GetName(), F.Id(Node), Pin, Value);
	}

	/** One form that names an existing node, with the given pin lines. */
	FString Form(const FTurboMCPGraphTestFixture& F, const UEdGraphNode* Node, const FString& PinLines)
	{
		return FString::Printf(TEXT("(\"%s\" ; %s\n%s\n)\n"), *TurboMCPNodeId::GetNodeTypeId(Node), *F.Id(Node), *PinLines);
	}

	FString PatchPreview(const FTurboMCPGraphTestFixture& F, const FString& Text)
	{
		return UTurboMCPPreviewToolset::PreviewTurboMCPGraphPatch(F.Asset(), F.Graph->GetName(), Text);
	}

	FString Patch(const FTurboMCPGraphTestFixture& F, const FString& Text)
	{
		return UTurboMCPEditToolset::EditTurboMCPGraphPatch(F.Asset(), F.Graph->GetName(), Text);
	}

	FString AppendPreview(const FTurboMCPGraphTestFixture& F, const FString& Text)
	{
		return UTurboMCPPreviewToolset::PreviewTurboMCPGraphAppend(F.Asset(), F.Graph->GetName(), Text);
	}

	FString Append(const FTurboMCPGraphTestFixture& F, const FString& Text)
	{
		return UTurboMCPEditToolset::EditTurboMCPGraphAppend(F.Asset(), F.Graph->GetName(), Text);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMissingReferenceTest, "TurboMCP.GraphLiterals.MissingReference",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPMissingReferenceTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphLiteralTest;
	FTurboMCPGraphTestFixture F(TEXT("MissingReference"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_CustomEvent* Event = F.AddEvent(TEXT("Start"));
	UK2Node_CallFunction* Sound = F.AddCall(UGameplayStatics::StaticClass(), TEXT("PlaySound2D"));
	UK2Node_CallFunction* Find = F.AddCall(UGameplayStatics::StaticClass(), TEXT("GetActorOfClass"));
	UK2Node_CallFunction* Soft = F.AddCall(UGameplayStatics::StaticClass(), TEXT("OpenLevelBySoftObjectPtr"));
	const FString NotLoaded = TEXT("does not load an object");
	const FString NotExisting = TEXT("does not exist");

	TestTrue(TEXT("An existing sound is accepted"), SetPin(F, Sound, TEXT("Sound"), ExistingSound).StartsWith(TEXT("changed:")));
	TestTrue(TEXT("An existing class is accepted"), SetPin(F, Find, TEXT("ActorClass"), TEXT("/Script/Engine.Actor")).StartsWith(TEXT("changed:")));
	const FString Before = F.State();
	TestTrue(TEXT("Pin default refuses a missing object"), SetPin(F, Sound, TEXT("Sound"), MissingAsset).Contains(NotLoaded));
	TestTrue(TEXT("Pin default refuses a missing class"), SetPin(F, Find, TEXT("ActorClass"), MissingAsset).Contains(NotLoaded));
	const FString SoundText = Form(F, Sound, FString::Printf(TEXT(" Sound \"%s\""), MissingAsset));
	TestTrue(TEXT("Patch preview refuses"), PatchPreview(F, SoundText).Contains(NotLoaded));
	TestTrue(TEXT("Patch edit refuses"), Patch(F, SoundText).Contains(NotLoaded));
	const FString NewSound = FString::Printf(TEXT("(\"Function|/Script/Engine.GameplayStatics:PlaySound2D\"\n execute (-> %s:then)\n Sound \"%s\"\n)\n"), *F.Id(Event), MissingAsset);
	TestTrue(TEXT("Append preview refuses"), AppendPreview(F, NewSound).Contains(NotLoaded));
	TestTrue(TEXT("Append edit refuses"), Append(F, NewSound).Contains(NotLoaded));
	TestEqual(TEXT("The refusals change nothing"), F.State(), Before);
	TestTrue(TEXT("None clears the reference"), SetPin(F, Sound, TEXT("Sound"), TEXT("None")).StartsWith(TEXT("changed:")) && Sound->FindPin(TEXT("Sound"))->DefaultObject == nullptr);

	const TCHAR* const SoftPin = TEXT("Level");
	if (!TestNotNull(TEXT("Soft reference pin"), Soft->FindPin(SoftPin))) return false;
	const FString SoftChanged = SetPin(F, Soft, SoftPin, MissingAsset);
	TestTrue(TEXT("A soft reference keeps a missing path and says so"), SoftChanged.StartsWith(TEXT("changed:")) && SoftChanged.Contains(NotExisting)
		&& Soft->FindPin(SoftPin)->DefaultValue == MissingAsset);
	const FString SoftExisting = SetPin(F, Soft, SoftPin, TEXT("/Engine/Maps/Entry.Entry"));
	TestTrue(TEXT("A soft reference to an asset has no note"), SoftExisting.StartsWith(TEXT("changed:")) && !SoftExisting.Contains(NotExisting));
	const FString SoftText = Form(F, Soft, FString::Printf(TEXT(" %s \"%s\""), SoftPin, MissingAsset));
	TestTrue(TEXT("Patch preview says that the asset is missing"), PatchPreview(F, SoftText).Contains(NotExisting));
	const FString SoftPatched = Patch(F, SoftText);
	TestTrue(TEXT("Patch says that the asset is missing"), SoftPatched.StartsWith(TEXT("changed:")) && SoftPatched.Contains(NotExisting));
	const FString NewSoft = FString::Printf(TEXT("(\"Function|/Script/Engine.GameplayStatics:OpenLevelBySoftObjectPtr\"\n execute (-> %s:then)\n %s \"%s\"\n)\n"), *F.Id(Event), SoftPin, MissingAsset);
	TestTrue(TEXT("Append preview says that the asset is missing"), AppendPreview(F, NewSoft).Contains(NotExisting));
	const FString SoftAppended = Append(F, NewSoft);
	AddInfo(SoftAppended);
	TestTrue(TEXT("Append says that the asset is missing"), SoftAppended.StartsWith(TEXT("changed:")) && SoftAppended.Contains(NotExisting));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPLiteralCaseTest, "TurboMCP.GraphLiterals.Case",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPLiteralCaseTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphLiteralTest;
	FTurboMCPGraphTestFixture F(TEXT("LiteralCase"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_CustomEvent* Event = F.AddEvent(TEXT("Start"));
	UK2Node_CallFunction* Print = F.AddPrint();
	TestTrue(TEXT("Fixture linked"), F.Link(Event, TEXT("then"), Print, TEXT("execute")));
	auto Holds = [Print](const TCHAR* Value) { return Print->FindPin(TEXT("InString"))->DefaultValue.Equals(Value, ESearchCase::CaseSensitive); };
	TestTrue(TEXT("First value"), SetPin(F, Print, TEXT("InString"), TEXT("Ready")).StartsWith(TEXT("changed:")) && Holds(TEXT("Ready")));
	TestTrue(TEXT("Pin default writes a new case"), SetPin(F, Print, TEXT("InString"), TEXT("READY")).StartsWith(TEXT("changed:")) && Holds(TEXT("READY")));
	const FString PatchText = Form(F, Print, TEXT(" InString \"ready\""));
	TestTrue(TEXT("Patch preview counts the node"), PatchPreview(F, PatchText).Contains(TEXT("1 node(s) would change")));
	TestTrue(TEXT("Patch writes a new case"), Patch(F, PatchText).StartsWith(TEXT("changed:")) && Holds(TEXT("ready")));

	// The engine default of `InString` is "Hello".
	const FString NewPrint = FString::Printf(TEXT("(\"%s\" ; label Added\n execute (-> %s:then)\n InString \"HELLO\"\n)\n"), *TurboMCPNodeId::GetNodeTypeId(Print), *F.Id(Event));
	const FString Movable = FString::Printf(TEXT("[\"%s\"]"), *F.Id(Print));
	const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPGraphAppend(F.Asset(), F.Graph->GetName(), NewPrint, TEXT("auto"), TEXT("insert"), Movable);
	FString Token;
	if (!TestTrue(TEXT("Insertion preview gives a token"), Preview.Split(TEXT("preview_token="), nullptr, &Token)))
	{
		AddError(Preview);
		return false;
	}
	Token.LeftInline(32);
	auto Insert = [&](const FString& Text)
	{
		return UTurboMCPEditToolset::EditTurboMCPGraphAppend(F.Asset(), F.Graph->GetName(), Text, TEXT("auto"), TEXT("insert"), Movable, FString(), Token);
	};
	const FString Before = F.State();
	TestTrue(TEXT("The token refuses a text with another case"), Insert(NewPrint.Replace(TEXT("HELLO"), TEXT("hello"))).Contains(TEXT("differ from the preview")));
	TestEqual(TEXT("The refusal changes nothing"), F.State(), Before);
	const FString Inserted = Insert(NewPrint);
	AddInfo(Inserted);
	TestTrue(TEXT("The previewed text is accepted"), Inserted.StartsWith(TEXT("changed:")));
	const bool bWritten = F.Graph->Nodes.ContainsByPredicate([Print](const UEdGraphNode* Node)
	{
		const UEdGraphPin* Pin = Node != Print ? Node->FindPin(TEXT("InString")) : nullptr;
		return Pin != nullptr && Pin->DefaultValue.Equals(TEXT("HELLO"), ESearchCase::CaseSensitive);
	});
	TestTrue(TEXT("Append writes a value that differs from the engine default only by case"), bWritten);
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPNamedNodeTypeTest, "TurboMCP.GraphLiterals.NamedNode",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPNamedNodeTypeTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphLiteralTest;
	FTurboMCPGraphTestFixture F(TEXT("NamedNode"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	// The first node of the type has two inputs, and the second one has three.
	UK2Node_MakeArray* Short = F.Add<UK2Node_MakeArray>([](UK2Node_MakeArray* Node) { Node->NumInputs = 2; });
	UK2Node_MakeArray* Long = F.Add<UK2Node_MakeArray>([](UK2Node_MakeArray* Node) { Node->NumInputs = 3; });
	UK2Node_CallFunction* Print = F.AddPrint();
	UK2Node_VariableGet* Names = F.AddGetter(TEXT("Names"));
	TestEqual(TEXT("Both arrays have one type ID"), TurboMCPNodeId::GetNodeTypeId(Short), TurboMCPNodeId::GetNodeTypeId(Long));
	const FString Before = F.State();

	const FString ThirdInput = TEXT(" [2] \"x\"");
	const FString LongPreview = PatchPreview(F, Form(F, Long, ThirdInput));
	TestFalse(TEXT("The named node decides which pins exist"), LongPreview.Contains(TEXT("is not a pin of")));
	TestTrue(TEXT("A pin that the named node does not have is refused"), PatchPreview(F, Form(F, Short, ThirdInput)).Contains(TEXT("[2]' is not a pin of")));

	const FString WrongType = FString::Printf(TEXT("(\"%s\" ; %s\n InString \"x\"\n)\n"), *TurboMCPNodeId::GetNodeTypeId(Names), *F.Id(Print));
	const FString WrongPreview = PatchPreview(F, WrongType);
	AddInfo(WrongPreview);
	TestTrue(TEXT("Preview refuses the type of another node"), WrongPreview.Contains(TEXT("but the form gives the type")));
	TestTrue(TEXT("Edit refuses the type of another node"), Patch(F, WrongType).Contains(TEXT("but the form gives the type")));
	// The ID can be in a comment line after the pins.
	const FString LateId = FString::Printf(TEXT("(\"%s\"\n InString \"x\"\n ; %s\n)\n"), *TurboMCPNodeId::GetNodeTypeId(Names), *F.Id(Print));
	TestTrue(TEXT("A later ID line is checked also"), PatchPreview(F, LateId).Contains(TEXT("but the form gives the type")));
	TestEqual(TEXT("The refusals change nothing"), F.State(), Before);

	const FString CreationId = FString::Printf(TEXT("(\"Function|/Script/Engine.KismetSystemLibrary:PrintString\" ; %s\n InString \"by creation ID\"\n)\n"), *F.Id(Print));
	TestTrue(TEXT("The creation ID of the named node is accepted"), Patch(F, CreationId).StartsWith(TEXT("changed:")));

	// A new node has the pins of its type, not the pins of a node that is in the graph.
	const FString NewArray = FString::Printf(TEXT("(\"%s\"\n [2] \"x\"\n)\n"), *TurboMCPNodeId::GetNodeTypeId(Long));
	TestTrue(TEXT("A new node does not get the pins of a live node"), AppendPreview(F, NewArray).Contains(TEXT("[2]' is not a pin of")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPAppendExistingValueTest, "TurboMCP.GraphLiterals.AppendOnExistingNode",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPAppendExistingValueTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphLiteralTest;
	FTurboMCPGraphTestFixture F(TEXT("AppendExistingValue"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_CustomEvent* Event = F.AddEvent(TEXT("Start"));
	UK2Node_CallFunction* Print = F.AddPrint();
	TestTrue(TEXT("Fixture linked"), F.Link(Event, TEXT("then"), Print, TEXT("execute")));
	const FString NewPrint = FString::Printf(TEXT("(\"%s\" ; label Added\n execute (-> %s:then)\n)\n"), *TurboMCPNodeId::GetNodeTypeId(Print), *F.Id(Print));
	const FString Before = F.State();
	const FString Text = Form(F, Print, TEXT(" InString \"other\"")) + NewPrint;
	const FString Preview = AppendPreview(F, Text);
	AddInfo(Preview);
	TestTrue(TEXT("Preview refuses a new value on an existing node"), Preview.Contains(TEXT("line 2")) && Preview.Contains(TEXT("PreviewTurboMCPGraphPatch")));
	TestTrue(TEXT("Edit refuses a new value on an existing node"), Append(F, Text).Contains(TEXT("PreviewTurboMCPGraphPatch")));
	TestEqual(TEXT("The refusals change nothing"), F.State(), Before);
	const FString Same = Append(F, Form(F, Print, TEXT(" InString \"Hello\"")) + NewPrint);
	AddInfo(Same);
	TestTrue(TEXT("The value that the node has is accepted"), Same.StartsWith(TEXT("changed:")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPSplitPinTest, "TurboMCP.GraphLiterals.SplitPin",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPSplitPinTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphLiteralTest;
	FTurboMCPGraphTestFixture F(TEXT("SplitPin"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_CallFunction* Move = F.AddCall(AActor::StaticClass(), TEXT("K2_SetActorLocation"));
	UK2Node_CallFunction* Where = F.AddCall(AActor::StaticClass(), TEXT("K2_GetActorLocation"));
	UK2Node_CallFunction* Other = F.AddCall(AActor::StaticClass(), TEXT("K2_SetActorLocation"));
	const TCHAR* const PinName = TEXT("NewLocation");
	TestTrue(TEXT("Pin split"), F.Split(Move, PinName) && F.Split(Where, TEXT("ReturnValue")));
	const FString Before = F.State();
	const FString Expected = TEXT("NewLocation_X, NewLocation_Y, NewLocation_Z");
	const FString Refused = SetPin(F, Move, PinName, TEXT("1,2,3"));
	AddInfo(Refused);
	TestTrue(TEXT("Pin default names the sub pins"), Refused.StartsWith(TEXT("unchanged:")) && Refused.Contains(Expected));
	TestTrue(TEXT("Patch refuses a value"), PatchPreview(F, Form(F, Move, TEXT(" NewLocation \"1,2,3\""))).Contains(Expected));
	const FString Link = Form(F, Move, FString::Printf(TEXT(" NewLocation (-> %s:ReturnValue)"), *F.Id(Where)));
	TestTrue(TEXT("Patch refuses a link to a split input"), Patch(F, Link).Contains(Expected));
	const FString FromSplit = Form(F, Other, FString::Printf(TEXT(" NewLocation (-> %s:ReturnValue)"), *F.Id(Where)));
	TestTrue(TEXT("Patch refuses a link from a split output"), Patch(F, FromSplit).Contains(TEXT("ReturnValue_X")));
	const FString NewSource = FString::Printf(TEXT("(\"%s\" ; label Source\n)\n"), *TurboMCPNodeId::GetNodeTypeId(Where));
	const FString ToSplit = NewSource + Form(F, Move, TEXT(" NewLocation (-> Source:ReturnValue)"));
	TestTrue(TEXT("Append preview refuses a link to a split input"), AppendPreview(F, ToSplit).Contains(Expected));
	TestTrue(TEXT("Append edit refuses a link to a split input"), Append(F, ToSplit).Contains(Expected));
	TestEqual(TEXT("The refusals change nothing"), F.State(), Before);
	TestTrue(TEXT("A sub pin is accepted"), SetPin(F, Move, TEXT("NewLocation_X"), TEXT("5")).StartsWith(TEXT("changed:")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPSelectIndexTest, "TurboMCP.GraphLinks.SelectIndex",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPSelectIndexTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphLiteralTest;
	FTurboMCPGraphTestFixture F(TEXT("SelectIndex"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_Select* Select = F.Add<UK2Node_Select>([](UK2Node_Select*) {});
	UK2Node_VariableGet* Mode = F.AddGetter(TEXT("ModeA"));
	UK2Node_VariableGet* Names = F.AddGetter(TEXT("Names"));
	const TCHAR* const EnumOption = TEXT("KeepRelative");
	const FString Type = TurboMCPNodeId::GetNodeTypeId(Select);
	const FString IndexLine = FString::Printf(TEXT(" Index (-> %s:ModeA)\n"), *F.Id(Mode));
	const FString OptionLine = FString::Printf(TEXT(" \"Option 0\" (-> %s:Names)\n"), *F.Id(Names));
	const FString Before = F.State();
	// An enum on the index renames the option pins, so the link to `Option 0` cannot stay.
	for (const FString& Lines : {OptionLine + IndexLine, IndexLine + OptionLine})
	{
		const FString Text = FString::Printf(TEXT("(\"%s\"\n%s)\n"), *Type, *Lines);
		const FString Preview = AppendPreview(F, Text);
		AddInfo(Preview);
		TestTrue(TEXT("Append refuses a link that the enum removes"), Preview.Contains(TEXT("append preflight refused")));
		const FString Patched = PatchPreview(F, Form(F, Select, Lines));
		AddInfo(Patched);
		TestTrue(TEXT("Patch refuses a link that the enum removes"), Patched.Contains(TEXT("refused line")));
	}
	TestEqual(TEXT("The refusals change nothing"), F.State(), Before);

	TestTrue(TEXT("Patch links the index"), Patch(F, Form(F, Select, IndexLine)).StartsWith(TEXT("changed:")));
	TestNotNull(TEXT("The node has the option pins of the enum now"), Select->FindPin(EnumOption));
	TestTrue(TEXT("Append links the index"), Append(F, FString::Printf(TEXT("(\"%s\"\n%s)\n"), *Type, *IndexLine)).StartsWith(TEXT("changed:")));
	const bool bNewHasOption = F.Graph->Nodes.ContainsByPredicate([&](const UEdGraphNode* Node)
		{ return Node != Select && Node->IsA<UK2Node_Select>() && Node->FindPin(EnumOption) != nullptr; });
	TestTrue(TEXT("The new node has the option pins of the enum now"), bNewHasOption);
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPAppendReplacedLinkTest, "TurboMCP.GraphLinks.AppendReplacesDataLink",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPAppendReplacedLinkTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphLiteralTest;
	FTurboMCPGraphTestFixture F(TEXT("AppendReplacesDataLink"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_CallFunction* Old = F.AddCall(AActor::StaticClass(), TEXT("K2_GetActorLocation"));
	UK2Node_CallFunction* Move = F.AddCall(AActor::StaticClass(), TEXT("K2_SetActorLocation"));
	TestTrue(TEXT("Fixture linked"), F.Link(Old, TEXT("ReturnValue"), Move, TEXT("NewLocation")));
	const FString Text = FString::Printf(TEXT("(\"Function|/Script/Engine.Actor:GetActorForwardVector\" ; label Forward\n)\n"))
		+ Form(F, Move, TEXT(" NewLocation (-> Forward:ReturnValue)"));
	const FString Replaced = FString::Printf(TEXT("replaced existing wire: %s:ReturnValue -> %s:NewLocation"), *F.Id(Old), *F.Id(Move));
	const FString Preview = AppendPreview(F, Text);
	AddInfo(Preview);
	TestTrue(TEXT("Preview names the replaced link"), Preview.Contains(Replaced));
	TestTrue(TEXT("Preview keeps the link"), F.Linked(Old, TEXT("ReturnValue"), Move, TEXT("NewLocation")));
	const FString Changed = Append(F, Text);
	TestTrue(TEXT("Edit names the replaced link"), Changed.StartsWith(TEXT("changed:")) && Changed.Contains(Replaced));
	TestFalse(TEXT("The new link replaces the old one"), F.Linked(Old, TEXT("ReturnValue"), Move, TEXT("NewLocation")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPAppendAmbiguousTypeTest, "TurboMCP.GraphLinks.AppendAmbiguousType",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPAppendAmbiguousTypeTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphLiteralTest;
	FTurboMCPGraphTestFixture F(TEXT("AppendAmbiguousType"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_CallFunction* Move = F.AddCall(AActor::StaticClass(), TEXT("K2_SetActorLocation"));
	const FString Type = TEXT("Function|/Script/Engine.Actor:GetActorForwardVector");
	const FString One = FString::Printf(TEXT("(\"%s\"\n)\n"), *Type);
	const FString Link = Form(F, Move, FString::Printf(TEXT(" NewLocation (-> %s:ReturnValue)"), *Type));
	const FString Before = F.State();
	const FString Refused = AppendPreview(F, One + One + Link);
	AddInfo(Refused);
	TestTrue(TEXT("A link to one of two nodes of a type is refused"), Refused.Contains(TEXT("matches more than one new node of this text (2)")) && Refused.Contains(TEXT("; label Name")));
	TestTrue(TEXT("Edit refuses also"), Append(F, One + One + Link).Contains(TEXT("matches more than one new node of this text (2)")));
	TestEqual(TEXT("The refusals change nothing"), F.State(), Before);
	TestTrue(TEXT("A type with one new node is accepted"), Append(F, One + Link).StartsWith(TEXT("changed:")));
	// The first form names the type that it has itself, so the link comes from the second one.
	const FString Print = TEXT("Function|/Script/Engine.KismetSystemLibrary:PrintString");
	const UK2Node_CustomEvent* Event = F.AddEvent(TEXT("Start"));
	const FString Chain = Append(F, FString::Printf(TEXT("(\"%s\"\n execute (-> %s:then)\n)\n(\"%s\"\n execute (-> %s:then)\n)\n"), *Print, *Print, *Print, *F.Id(Event)));
	AddInfo(Chain);
	TestTrue(TEXT("A form can name the one other form of its type"), Chain.StartsWith(TEXT("changed:")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPPinDefaultLostLinkTest, "TurboMCP.GraphLiterals.ClassRemovesLink",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPPinDefaultLostLinkTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphLiteralTest;
	FTurboMCPGraphTestFixture F(TEXT("ClassRemovesLink"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_SpawnActorFromClass* Spawn = F.Add<UK2Node_SpawnActorFromClass>([](UK2Node_SpawnActorFromClass*) {});
	UK2Node_CallFunction* Read = F.AddCall(APawn::StaticClass(), TEXT("GetController"));
	const FString First = SetPin(F, Spawn, TEXT("Class"), TEXT("/Script/Engine.Pawn"));
	TestTrue(TEXT("First class"), First.StartsWith(TEXT("changed:")) && !First.Contains(TEXT("warning:")));
	if (!TestTrue(TEXT("Fixture linked"), F.Link(Spawn, TEXT("ReturnValue"), Read, TEXT("self")))) return false;
	const FString Subclass = SetPin(F, Spawn, TEXT("Class"), TEXT("/Script/Engine.Character"));
	TestTrue(TEXT("A compatible class keeps the link"), Subclass.StartsWith(TEXT("changed:")) && !Subclass.Contains(TEXT("warning:")) && F.Linked(Spawn, TEXT("ReturnValue"), Read, TEXT("self")));
	const FString Other = SetPin(F, Spawn, TEXT("Class"), TEXT("/Script/Engine.PointLight"));
	AddInfo(Other);
	TestFalse(TEXT("The engine removes a link that does not fit"), F.Linked(Spawn, TEXT("ReturnValue"), Read, TEXT("self")));
	TestTrue(TEXT("The answer names the lost link"), Other.StartsWith(TEXT("changed:")) && Other.Contains(TEXT("warning: the new value removed the link")) && Other.Contains(F.Id(Read)));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPAppendInCommentTest, "TurboMCP.GraphLinks.AppendInCommentBox",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPAppendInCommentTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphLiteralTest;
	FTurboMCPGraphTestFixture F(TEXT("AppendInCommentBox"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_CustomEvent* Event = F.AddEvent(TEXT("Start"));
	UEdGraphNode_Comment* Box = F.Add<UEdGraphNode_Comment>([](UEdGraphNode_Comment*) {});
	Box->NodePosX = -400;
	Box->NodePosY = -1200;
	Box->NodeWidth = 3000;
	Box->NodeHeight = 2400;
	const FString Added = Append(F, FString::Printf(TEXT("(\"Function|/Script/Engine.KismetSystemLibrary:PrintString\"\n execute (-> %s:then)\n)\n"), *F.Id(Event)));
	AddInfo(Added);
	if (!TestTrue(TEXT("Append in a comment box"), Added.StartsWith(TEXT("changed:")))) return false;
	const UEdGraphPin* Then = Event->FindPin(TEXT("then"));
	const UEdGraphNode* New = Then->LinkedTo.Num() == 1 ? Then->LinkedTo[0]->GetOwningNode() : nullptr;
	TestTrue(TEXT("The new node is in the box"), New != nullptr && New->NodePosX > Box->NodePosX && New->NodePosX < Box->NodePosX + Box->NodeWidth
		&& New->NodePosY > Box->NodePosY && New->NodePosY < Box->NodePosY + Box->NodeHeight);
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPSwapWorldContextTest, "TurboMCP.GraphLinks.SwapDropsWorldContext",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPSwapWorldContextTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphLiteralTest;
	FTurboMCPGraphTestFixture F(TEXT("SwapWorldContext"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	// The library function has a hidden world context pin, and the member function has none.
	UK2Node_CallFunction* Old = F.AddCall(UGameplayStatics::StaticClass(), TEXT("GetWorldDeltaSeconds"));
	const UEdGraphPin* Context = Old->FindPin(TEXT("WorldContextObject"));
	if (!TestTrue(TEXT("The world context pin is hidden"), Context != nullptr && Context->bHidden)) return false;
	const FString Swapped = UTurboMCPEditToolset::EditTurboMCPGraphSwapCall(F.Asset(), F.Graph->GetName(), F.Id(Old),
		TEXT("Function|/Script/Engine.Actor:GetActorTimeDilation"), TEXT("true"));
	AddInfo(Swapped);
	TestTrue(TEXT("The swap does not ask for the hidden pin"), Swapped.StartsWith(TEXT("changed:")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPRepointNewTargetTest, "TurboMCP.GraphLinks.RepointNewTargetPosition",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPRepointNewTargetTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphLiteralTest;
	FTurboMCPGraphTestFixture F(TEXT("RepointNewTarget"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_CallFunction* Old = F.AddCall(AActor::StaticClass(), TEXT("K2_GetActorLocation"));
	UK2Node_CallFunction* Move = F.AddCall(AActor::StaticClass(), TEXT("K2_SetActorLocation"));
	Old->NodePosX = 4000;
	Old->NodePosY = 3000;
	TestTrue(TEXT("Fixture linked"), F.Link(Old, TEXT("ReturnValue"), Move, TEXT("NewLocation")));
	const FString Answer = UTurboMCPEditToolset::EditTurboMCPGraphRepoint(F.Asset(), F.Graph->GetName(), F.Id(Old), TEXT("ReturnValue"),
		TEXT(""), TEXT("Function|/Script/Engine.Actor:GetActorForwardVector"), TEXT("ReturnValue"), TEXT("true"));
	AddInfo(Answer);
	const UEdGraphPin* Input = Move->FindPin(TEXT("NewLocation"));
	const UEdGraphNode* New = Input->LinkedTo.Num() == 1 ? Input->LinkedTo[0]->GetOwningNode() : nullptr;
	if (!TestTrue(TEXT("The reader has a new source"), New != nullptr && New != Old)) return false;
	TestTrue(TEXT("The new node is near the old source"), New->NodePosX == 4000 && New->NodePosY > 3000 && New->NodePosY < 3500);
	TestTrue(TEXT("The answer gives the position"), Answer.Contains(FString::Printf(TEXT("new node position: (%d, %d)"), New->NodePosX, New->NodePosY)));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPTextLiteralTest, "TurboMCP.GraphLiterals.TextRoundtrip",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPTextLiteralTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphLiteralTest;
	FTurboMCPGraphTestFixture F(TEXT("TextRoundtrip"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_CustomEvent* Event = F.AddEvent(TEXT("Start"));
	UK2Node_CallFunction* Print = F.AddCall(UKismetSystemLibrary::StaticClass(), TEXT("PrintText"));
	TestTrue(TEXT("Fixture linked"), F.Link(Event, TEXT("then"), Print, TEXT("execute")));
	const FString Value = TEXT("Say \"hi\" (now)\nand ; wait\\");
	TestTrue(TEXT("Text is set"), SetPin(F, Print, TEXT("InText"), Value).StartsWith(TEXT("changed:")));
	const FString Read = UTurboMCPReadToolset::ReadTurboMCPGraphLoad(F.Asset(), F.Graph->GetName(), TEXT("read"), TEXT("full"));
	AddInfo(Read);
	TArray<FString> Lines;
	Read.ParseIntoArrayLines(Lines);
	const FString* Line = Lines.FindByPredicate([](const FString& Each) { return Each.TrimStart().StartsWith(TEXT("InText ")); });
	if (!TestNotNull(TEXT("The reader prints the text pin on one line"), Line)) return false;
	TestTrue(TEXT("The reader marks and escapes the text"), Line->Contains(TEXT("(text \"Say \\\"hi\\\" (now)\\nand ; wait\\\\\")")));
	// Only the literal part of the line, because the line can also close the form of the reader.
	const int32 Start = Line->Find(TEXT("(text "));
	const int32 End = Line->Find(TEXT("\")"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
	const FString Literal = Line->Mid(Start, End + 2 - Start);
	auto Current = [Print]() { return Print->FindPin(TEXT("InText"))->DefaultTextValue.ToString(); };
	const FString Same = Patch(F, Form(F, Print, TEXT(" InText ") + Literal));
	AddInfo(Same);
	TestTrue(TEXT("Its own output changes nothing"), Same.StartsWith(TEXT("unchanged")) && !Same.Contains(TEXT("not a wire")) && !Same.Contains(TEXT("refused")));
	TestTrue(TEXT("Another text"), SetPin(F, Print, TEXT("InText"), TEXT("Other")).StartsWith(TEXT("changed:")));
	const FString Back = Patch(F, Form(F, Print, TEXT(" InText ") + Literal));
	AddInfo(Back);
	TestTrue(TEXT("Patch accepts the output of the reader"), Back.StartsWith(TEXT("changed:")));
	TestEqualSensitive(TEXT("Patch writes the same text"), Current(), Value);
	const FString Added = Append(F, FString::Printf(TEXT("(\"%s\"\n execute (-> %s:then)\n InText %s)\n"), *TurboMCPNodeId::GetNodeTypeId(Print), *F.Id(Print), *Literal));
	AddInfo(Added);
	TestTrue(TEXT("Append accepts the output of the reader"), Added.StartsWith(TEXT("changed:")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPTextLimitTest, "TurboMCP.GraphLiterals.TextLimit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPTextLimitTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphLiteralTest;
	FTurboMCPGraphTestFixture F(TEXT("TextLimit"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	const UK2Node_CallFunction* Print = F.AddPrint();
	const FString Text = Form(F, Print, TEXT(" InString \"") + FString::ChrN(24000, TEXT('x')) + TEXT("\""));
	const FString Limit = TEXT("exceeds the 24000 character limit");
	const FString Before = F.State();
	TestTrue(TEXT("Patch preview refuses a long text"), PatchPreview(F, Text).Contains(Limit));
	TestTrue(TEXT("Patch refuses a long text"), Patch(F, Text).Contains(Limit));
	TestTrue(TEXT("Append preview refuses a long text"), AppendPreview(F, Text).Contains(Limit));
	TestTrue(TEXT("Append refuses a long text"), Append(F, Text).Contains(Limit));
	TestEqual(TEXT("The refusals change nothing"), F.State(), Before);
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPPinFailureTest, "TurboMCP.GraphLiterals.FailedEdit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPPinFailureTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphLiteralTest;
	FTurboMCPGraphTestFixture F(TEXT("FailedEdit"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_CallFunction* Print = F.AddPrint();
	UK2Node_CallFunction* Other = F.AddPrint();
	UK2Node_MakeArray* Array = F.Add<UK2Node_MakeArray>([](UK2Node_MakeArray* Node) { Node->NumInputs = 2; });
	const FString Before = F.State();
	const int32 OtherX = Other->NodePosX;

	// Other editor code can change the node while an edit runs. The tools then find an unexpected pin value.
	// `bLoseChange` also moves another node without `Modify`, and no undo can restore that change.
	auto SetPinWithFailure = [&](bool bLoseChange)
	{
		bool bDone = false;
		const FDelegateHandle Handle = FCoreUObjectDelegates::OnObjectPropertyChanged.AddLambda([&](UObject* Object, FPropertyChangedEvent&)
		{
			if (bDone || Object != F.Blueprint) return;
			bDone = true;
			Print->FindPinChecked(TEXT("InString"))->DefaultValue = TEXT("unexpected");
			if (bLoseChange) Other->NodePosX = OtherX + 100;
		});
		const FString Answer = SetPin(F, Print, TEXT("InString"), TEXT("requested"));
		FCoreUObjectDelegates::OnObjectPropertyChanged.Remove(Handle);
		TestTrue(TEXT("The pin value changed during the edit"), bDone);
		return Answer;
	};
	auto GrowWithFailure = [&](bool bLoseChange)
	{
		// The tool calls `Modify` first, and the node calls it again for its new pin.
		// The engine sends one event for each object and frame, so the test removes the node from the sent set.
		int32 Calls = 0;
		FCoreUObjectDelegates::ObjectsModifiedThisFrame.Remove(Array);
		const FDelegateHandle Handle = FCoreUObjectDelegates::OnObjectModified.AddLambda([&](UObject* Object)
		{
			if (Object != Array) return;
			FCoreUObjectDelegates::ObjectsModifiedThisFrame.Remove(Array);
			if (++Calls != 2) return;
			Array->FindPinChecked(TEXT("[0]"))->DefaultValue = TEXT("unexpected");
			if (bLoseChange) Other->NodePosX = OtherX + 100;
		});
		const FString Answer = UTurboMCPEditToolset::EditTurboMCPNodePinGrowth(F.Asset(), F.Graph->GetName(), F.Id(Array), TEXT("3"));
		FCoreUObjectDelegates::OnObjectModified.Remove(Handle);
		TestTrue(TEXT("The pin value changed during the growth"), Calls >= 2);
		return Answer;
	};
	auto Check = [&](const TCHAR* Tool, const TCHAR* Cause, TFunctionRef<FString(bool)> Edit)
	{
		F.Package->SetDirtyFlag(false);
		const FString Restored = Edit(false);
		AddInfo(Restored);
		TestTrue(FString(Tool) + TEXT(": the cause is first"), Restored.StartsWith(Cause));
		TestTrue(FString(Tool) + TEXT(": the restoration is verified"), Restored.Contains(TEXT("\nunchanged: rollback=complete; ")));
		TestEqual(FString(Tool) + TEXT(": the graph is restored"), F.State(), Before);
		TestFalse(FString(Tool) + TEXT(": the clean flag is restored"), F.Package->IsDirty());
		const FString Lost = Edit(true);
		AddInfo(Lost);
		TestTrue(FString(Tool) + TEXT(": the lost change is reported"), Lost.StartsWith(Cause) && Lost.Contains(TEXT("\npartial: rollback=not_confirmed; "))
			&& Lost.Contains(Other->GetPathName()) && Lost.Contains(TEXT("\"refusal\": \"verify_failed\"")));
		TestFalse(FString(Tool) + TEXT(": no transaction stays open"), GEditor->IsTransactionActive());
		Other->NodePosX = OtherX;
		TestEqual(FString(Tool) + TEXT(": all other changes are undone"), F.State(), Before);
	};
	Check(TEXT("Pin default"), TEXT("error: pin default read-back failed\n"), SetPinWithFailure);
	Check(TEXT("Pin growth"), TEXT("error: pin growth failed\n"), GrowWithFailure);
	return !HasAnyErrors();
}
#endif
