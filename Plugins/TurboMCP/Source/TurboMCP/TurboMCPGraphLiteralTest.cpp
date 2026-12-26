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
#include "Kismet/KismetMathLibrary.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "TurboMCPDataAssetValues.h"
#include "TurboMCPNameLength.h"
#include "TurboMCPPinLiteral.h"
#include "TurboMCPValueFixture.h"
#include "UObject/CoreRedirects.h"
#include "UObject/StructOnScope.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UnrealType.h"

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

// The schema accepts each text for a struct pin, and the compiler ignores a member that it cannot read.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPStructLiteralTest, "TurboMCP.GraphLiterals.StructValues",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPStructLiteralTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphLiteralTest;
	FTurboMCPGraphTestFixture F(TEXT("StructValues"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_CustomEvent* Event = F.AddEvent(TEXT("Start"));
	UK2Node_CallFunction* Print = F.AddPrint();
	UK2Node_CallFunction* Normal = F.AddCall(UKismetMathLibrary::StaticClass(), TEXT("Normal2D"));
	UK2Node_CallFunction* Sound = F.AddCall(UGameplayStatics::StaticClass(), TEXT("PlaySound2D"));
	UEdGraphPin* Pin = Normal->FindPin(TEXT("A"));
	if (!TestTrue(TEXT("Fixture linked"), Pin != nullptr && F.Link(Event, TEXT("then"), Print, TEXT("execute")))) return false;
	const TCHAR* const Good = TEXT("(X=1.5,Y=2)");
	const TCHAR* const Unknown = TEXT("(X=1,Q=2)");
	const TCHAR* const NotNumber = TEXT("(X=1,Y=abc)");
	const FString NoField = TEXT("has no field Q");
	auto AppendText = [&F](const TCHAR* Value)
	{
		return FString::Printf(TEXT("(\"Function|/Script/Engine.KismetMathLibrary:Normal2D\" ; label Added\n A \"%s\"\n)\n"), Value);
	};

	TestTrue(TEXT("Pin default accepts"), SetPin(F, Normal, TEXT("A"), Good).StartsWith(TEXT("changed:")) && Pin->DefaultValue == Good);
	const FString Before = F.State();
	TestTrue(TEXT("Pin default refuses an unknown member"), SetPin(F, Normal, TEXT("A"), Unknown).Contains(NoField));
	TestTrue(TEXT("Pin default refuses a bad member"), SetPin(F, Normal, TEXT("A"), NotNumber).Contains(TEXT("is not a number")));
	TestTrue(TEXT("Patch refuses"), Patch(F, Form(F, Normal, FString::Printf(TEXT(" A \"%s\""), Unknown))).Contains(NoField));
	TestTrue(TEXT("Append preview refuses"), AppendPreview(F, AppendText(Unknown)).Contains(NoField));
	TestTrue(TEXT("Append refuses"), Append(F, AppendText(Unknown)).Contains(NoField));
	const FString Document = UTurboMCPReadToolset::ReadTurboMCPGraphLoad(F.Asset(), F.Graph->GetName(), TEXT("edit"), TEXT("bodies"), 0, 24000);
	if (!TestTrue(TEXT("The document has the value"), Document.Contains(Good))) AddInfo(Document);
	const FString Replace = UTurboMCPPreviewToolset::PreviewTurboMCPGraphReplace(F.Asset(), F.Graph->GetName(), Document.Replace(Good, Unknown));
	if (!TestTrue(TEXT("Replace refuses"), Replace.Contains(NoField))) AddInfo(Replace);
	TestEqual(TEXT("The refusals change nothing"), F.State(), Before);
	TestTrue(TEXT("Patch accepts"), Patch(F, Form(F, Normal, TEXT(" A \"(X=3,Y=4)\""))).StartsWith(TEXT("changed:")));
	TestTrue(TEXT("Append accepts"), Append(F, AppendText(Good)).StartsWith(TEXT("changed:")));

	// A pin can have such a text from before. The text stays legal while it does not change.
	Pin = Normal->FindPin(TEXT("A"));
	Pin->DefaultValue = Unknown;
	TestTrue(TEXT("The present text is not a new value"), SetPin(F, Normal, TEXT("A"), Unknown).StartsWith(TEXT("unchanged:")) );
	const FString Kept = Patch(F, Form(F, Normal, FString::Printf(TEXT(" A \"%s\""), Unknown)) + Form(F, Print, TEXT(" InString \"other\"")));
	if (!TestTrue(TEXT("Patch keeps the present text"), Kept.StartsWith(TEXT("changed:")))) AddInfo(Kept);

	// The shared reader of the four tools. The compiler reads each of these forms.
	UEdGraphPin* Values = Print->CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Struct, FTurboMCPNameValues::StaticStruct(), TEXT("Values"));
	const FString Long = FString::ChrN(1100, TEXT('a'));
	TurboMCPPinLiteral::FValue Value;
	FString Error;
	auto Parse = [&](const UEdGraphPin& Target, const FString& Text, bool bKeepTextIdentity = false)
	{
		return TurboMCPPinLiteral::Parse(*F.Schema, Target, Text, Value, Error, bKeepTextIdentity);
	};
	for (const FString& Text : {FString(TEXT("(Title=NSLOCTEXT(\"Space\",\"Key\",\"Some text\"),Tag=\"b\")")), FString(TEXT("()")), FString(),
		TEXT("(Label=\"") + Long + TEXT("\",Lines[0]=\"") + Long + TEXT("\")"), FString(TEXT("(Path=\"/Game/TurboMCPMissing/Missing.Missing\",List=(\"a\",\"b\"))"))})
		for (const bool bKeep : {false, true})
			if (!TestTrue(TEXT("Accepted and kept exactly: ") + Text.Left(60), Parse(*Values, Text, bKeep) && Value.String.Equals(Text, ESearchCase::CaseSensitive))) AddInfo(Error);

	// Structs that read their own syntax, and a gameplay tag that the project does not declare.
	const TPair<const TCHAR*, const TCHAR*> Forms[] = {
		{TEXT("/Script/InputCore.Key"), TEXT("SpaceBar")},
		{TEXT("/Script/CoreUObject.Color"), TEXT("(R=1,G=2,B=3,A=4)")},
		{TEXT("/Script/CoreUObject.IntPoint"), TEXT("(X=1,Y=-2)")},
		{TEXT("/Script/CoreUObject.Guid"), TEXT("0123456789ABCDEF0123456789ABCDEF")},
		{TEXT("/Script/CoreUObject.DateTime"), TEXT("2026.01.02-03.04.05")},
		{TEXT("/Script/CoreUObject.SoftObjectPath"), TEXT("/Game/TurboMCPMissing/Missing.Missing")},
		{TEXT("/Script/CoreUObject.PrimaryAssetId"), TEXT("Map:Entry")},
		{TEXT("/Script/SlateCore.SlateColor"), TEXT("(SpecifiedColor=(R=1,G=0,B=0,A=1))")},
		{TEXT("/Script/GameplayTags.GameplayTag"), TEXT("(TagName=\"TurboMCP.Not.Declared\")")},
		{TEXT("/Script/Engine.DataTableRowHandle"), TEXT("(DataTable=None,RowName=\"Row\")")}};
	for (const TPair<const TCHAR*, const TCHAR*>& Form : Forms)
	{
		UScriptStruct* Struct = FindObject<UScriptStruct>(nullptr, Form.Key);
		if (!TestNotNull(Form.Key, Struct)) continue;
		UEdGraphPin* Own = Print->CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Struct, Struct, TEXT("Own"));
		if (!TestTrue(FString(TEXT("Accepted: ")) + Form.Key, Parse(*Own, Form.Value))) AddInfo(Error);
		Print->RemovePin(Own);
	}

	// Each of these names stops the editor, some of them only at the next compile.
	const FString Limit = TurboMCPNameLength::Limit();
	TestTrue(TEXT("Long name in a struct"), !Parse(*Values, TEXT("(Tag=\"") + Long + TEXT("\")")) && Error.Contains(Limit));
	UEdGraphPin* Names = Print->CreatePin(EGPD_Input, F.Type(UEdGraphSchema_K2::PC_Name, nullptr, EPinContainerType::Array), TEXT("NameList"));
	TestTrue(TEXT("Long name in a container"), !Parse(*Names, TEXT("(\"") + Long + TEXT("\")")) && Error.Contains(Limit));
	UEdGraphPin* Text = Print->CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Text, TEXT("Title"));
	TestTrue(TEXT("Long string table name"), !Parse(*Text, TEXT("LOCTABLE(\"") + Long + TEXT("\",\"Key\")")) && Error.Contains(Limit));
	TestTrue(TEXT("Long text"), Parse(*Text, Long) && Value.Text.ToString() == Long);
	TestTrue(TEXT("Long string"), Parse(*Print->FindPinChecked(TEXT("InString")), Long) && Value.String == Long);
	for (UEdGraphPin* Added : {Values, Names, Text}) Print->RemovePin(Added);
	// Append reads the value of an existing node only to compare it.
	const FString Existing = AppendPreview(F, Form(F, Sound, TEXT(" Sound \"/Game/") + Long + TEXT("\"")) + AppendText(Good));
	TestTrue(TEXT("Append refuses a long path on an existing node"), Existing.Contains(TEXT("Append does not support a new value")));
	return !HasAnyErrors();
}

// The engine replaces an old name when it imports a value, so the imported value differs from the text.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPRedirectedLiteralTest, "TurboMCP.GraphLiterals.RedirectedNames",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPRedirectedLiteralTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGraphLiteralTest;
	FTurboMCPGraphTestFixture F(TEXT("RedirectedNames"));
	if (!TestTrue(TEXT("Fixture"), F.IsValid())) return false;
	UK2Node_CallFunction* Print = F.AddPrint();
	FString Error;
	auto Accepts = [&](UScriptStruct* Struct, const TCHAR* Text)
	{
		UEdGraphPin* Pin = Print->CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Struct, Struct, TEXT("Redirected"));
		TurboMCPPinLiteral::FValue Value;
		Error.Reset();
		const bool bAccepted = TurboMCPPinLiteral::Parse(*F.Schema, *Pin, Text, Value, Error, false) && Value.String == Text;
		Print->RemovePin(Pin);
		return bAccepted;
	};
	auto TestAccepted = [&](const TCHAR* What, UScriptStruct* Struct, const TCHAR* Text)
	{
		const bool bAccepted = Accepts(Struct, Text);
		TestTrue(FString::Printf(TEXT("%s: %s"), What, *Error), bAccepted);
	};

	UScriptStruct* Tag = FindObject<UScriptStruct>(nullptr, TEXT("/Script/GameplayTags.GameplayTag"));
	UScriptStruct* Tags = FindObject<UScriptStruct>(nullptr, TEXT("/Script/GameplayTags.GameplayTagContainer"));
	UObject* Settings = FindObject<UObject>(nullptr, TEXT("/Script/GameplayTags.Default__GameplayTagsSettings"));
	const FProperty* TagProperty = Tag ? Tag->FindPropertyByName(TEXT("TagName")) : nullptr;
	FProperty* Redirects = Settings ? Settings->GetClass()->FindPropertyByName(TEXT("GameplayTagRedirects")) : nullptr;
	if (!TestTrue(TEXT("Gameplay tag types"), Tags != nullptr && TagProperty != nullptr && Redirects != nullptr)) return false;
	void* List = Redirects->ContainerPtrToValuePtr<void>(Settings);
	const TurboMCPDataAssetValues::FValue Before(Redirects, List);
	auto Refresh = [Settings, Redirects]
	{
		FPropertyChangedEvent Event(Redirects);
		Settings->PostEditChangeProperty(Event);
	};
	{
		ON_SCOPE_EXIT
		{
			Redirects->CopyCompleteValue(List, Before.Get());
			Refresh();
		};
		TestTrue(TEXT("Tag redirects"), TurboMCPDataAssetValues::ImportValue(Redirects,
			TEXT("((OldTagName=\"TurboMCP.Old\",NewTagName=\"TurboMCP.New\"),(OldTagName=\"TurboMCP.Lost\",NewTagName=\"None\"))"), List, nullptr, Error));
		Refresh();
		FStructOnScope Read(Tag);
		Tag->ImportText(TEXT("(TagName=\"TurboMCP.Old\")"), Read.GetStructMemory(), nullptr, PPF_SerializedAsImportText, nullptr, Tag->GetName());
		TestEqual(TEXT("The engine redirects the tag"), *TagProperty->ContainerPtrToValuePtr<FName>(Read.GetStructMemory()), FName(TEXT("TurboMCP.New")));

		TestAccepted(TEXT("A redirected tag is accepted"), Tag, TEXT("(TagName=\"TurboMCP.Old\")"));
		TestAccepted(TEXT("A redirected tag in a container is accepted"), Tags, TEXT("(GameplayTags=((TagName=\"TurboMCP.Old\"),(TagName=\"TurboMCP.Other\")))"));
		TestTrue(TEXT("A redirect to no tag loses the value"), !Accepts(Tag, TEXT("(TagName=\"TurboMCP.Lost\")")) && Error.Contains(TEXT("TurboMCP.Lost")));
		TestTrue(TEXT("An unknown member stays refused"), !Accepts(Tag, TEXT("(TagName=\"TurboMCP.Old\",Q=1)")) && Error.Contains(TEXT("has no field Q")));
	}
	TestTrue(TEXT("No tag is a legal value"), Accepts(Tag, TEXT("(TagName=\"None\")")));

	// The engine cannot remove a value change, so this one stays until the editor closes. Only this test uses the old name.
	FCoreRedirect Kind(ECoreRedirectFlags::Type_Enum, TEXT("/Script/TurboMCP.ETurboMCPValueKind"), TEXT("/Script/TurboMCP.ETurboMCPValueKind"));
	Kind.ValueChanges.Add(TEXT("TurboMCPOldSecond"), TEXT("Second"));
	FCoreRedirects::AddRedirectList(MakeArrayView(&Kind, 1), TEXT("TurboMCPTest"));
	const FCoreRedirect Package(ECoreRedirectFlags::Type_Package, TEXT("/Script/TurboMCPOldModule"), TEXT("/Script/TurboMCP"));
	FCoreRedirects::AddRedirectList(MakeArrayView(&Package, 1), TEXT("TurboMCPTest"));
	TestAccepted(TEXT("A redirected enum value is accepted"), FTurboMCPValueRow::StaticStruct(), TEXT("(Kind=TurboMCPOldSecond)"));
	TestAccepted(TEXT("A redirected class path is accepted"), FTurboMCPValueRow::StaticStruct(), TEXT("(Icon=\"/Script/TurboMCPOldModule.TurboMCPValueAsset\")"));
	FCoreRedirects::RemoveRedirectList(MakeArrayView(&Package, 1), TEXT("TurboMCPTest"));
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
