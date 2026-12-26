// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "TurboMCPAssetResolver.h"
#include "TurboMCPDataAssetValues.h"
#include "TurboMCPFunctionDependencyScan.h"
#include "TurboMCPNameLength.h"
#include "TurboMCPNodeId.h"
#include "TurboMCPToolsetsInternal.h"
#include "TurboMCPTestAssets.h"
#include "TurboMCPTypeParser.h"
#include "Dom/JsonObject.h"
#include "JsonObjectConverter.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "BlueprintEditorLibrary.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/TimelineTemplate.h"
#include "Engine/UserDefinedEnum.h"
#include "K2Node_CallFunction.h"
#include "K2Node_ComponentBoundEvent.h"
#include "K2Node_Composite.h"
#include "K2Node_CreateDelegate.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_Event.h"
#include "K2Node_Timeline.h"
#include "K2Node_VariableSet.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Layout/Margin.h"
#include "Misc/PackageName.h"
#include "ScopedTransaction.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

namespace TurboMCPMemberReview
{
// Unsaved Blueprints of one test. The end of the test makes their packages clean and removes them from later scans.
struct FFixture
{
    FTurboMCPTestAssets TestAssets;
    TArray<UBlueprint*> Assets;
    UBlueprint* Make(const TCHAR* Name, UClass* Parent = AActor::StaticClass())
    {
        UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/Member_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
        UBlueprint* Result = FKismetEditorUtilities::CreateBlueprint(Parent, Package, Name, BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
        if (Result) Assets.Add(Result);
        return Result;
    }
    ~FFixture()
    {
        for (UBlueprint* Asset : Assets)
        {
            Asset->GetOutermost()->SetDirtyFlag(false);
            Asset->ClearFlags(RF_Public | RF_Standalone);
            Asset->SetFlags(RF_Transient);
        }
    }
};
FEdGraphPinType Type(FName Category, UObject* Object = nullptr)
{
    FEdGraphPinType Result; Result.PinCategory = Category; Result.PinSubCategoryObject = Object; return Result;
}
template <typename T> T* AddNode(UEdGraph* Graph, TFunctionRef<void(T&)> Setup)
{
    T* Node = NewObject<T>(Graph, NAME_None, RF_Transactional);
    Graph->AddNode(Node, false, false); Node->CreateNewGuid(); Setup(*Node); Node->AllocateDefaultPins();
    return Node;
}
bool Compiles(UBlueprint* Blueprint)
{
    FKismetEditorUtilities::CompileBlueprint(Blueprint);
    return Blueprint->Status != BS_Error;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMemberRenameUsersTest, "TurboMCP.Members.FunctionRenameUsers",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPMemberRenameUsersTest::RunTest(const FString&)
{
    using namespace TurboMCPMemberReview;
    FFixture Fixture;
    UBlueprint* Owner = Fixture.Make(TEXT("BP_RenameOwner"));
    if (!TestNotNull(TEXT("Owner"), Owner)) return false;
    UBlueprintEditorLibrary::AddFunctionGraph(Owner, TEXT("OnRep_Health"));
    FBlueprintEditorUtils::AddMemberVariable(Owner, TEXT("Health"), Type(UEdGraphSchema_K2::PC_Int));
    Owner->NewVariables[0].PropertyFlags |= CPF_Net | CPF_RepNotify;
    Owner->NewVariables[0].RepNotifyFunc = TEXT("OnRep_Health");
    AddNode<UK2Node_CallFunction>(Owner->UbergraphPages[0], [](UK2Node_CallFunction& Node)
        { Node.SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(TEXT("K2_SetTimer"))); })
        ->FindPinChecked(TEXT("FunctionName"))->DefaultValue = TEXT("OnRep_Health");
    if (!TestTrue(TEXT("Owner compiles"), Compiles(Owner))) return false;

    // A child override with one local variable that its own graph writes.
    UBlueprint* Child = Fixture.Make(TEXT("BP_RenameChild"), Owner->GeneratedClass);
    if (!TestNotNull(TEXT("Child"), Child)) return false;
    UEdGraph* Override = FBlueprintEditorUtils::CreateNewGraph(Child, TEXT("OnRep_Health"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
    FBlueprintEditorUtils::AddFunctionGraph<UClass>(Child, Override, false, Owner->GeneratedClass);
    if (!TestTrue(TEXT("Child compiles"), Compiles(Child))) return false;
    FBlueprintEditorUtils::AddLocalVariable(Child, Override, TEXT("Count"), Type(UEdGraphSchema_K2::PC_Int));
    UStruct* Scope = Child->SkeletonGeneratedClass->FindFunctionByName(TEXT("OnRep_Health"));
    AddNode<UK2Node_VariableSet>(Override, [&](UK2Node_VariableSet& Node)
        { Node.VariableReference.SetLocalMember(TEXT("Count"), Scope, FBlueprintEditorUtils::FindLocalVariableGuidByName(Child, Scope, TEXT("Count"))); });
    if (!TestTrue(TEXT("Child with a local variable compiles"), Compiles(Child))) return false;

    const FString Asset = Owner->GetPathName();
    const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPFunctionRename(Asset, TEXT("OnRep_Health"), TEXT("OnRep_Life"));
    AddInfo(Preview);
    TestTrue(TEXT("Preview lists the RepNotify variable"), Preview.Contains(TEXT("RepNotify variable: ") + Asset + TEXT(":Health")));
    TestTrue(TEXT("Preview lists the child override"), Preview.Contains(TEXT("child override: ") + Override->GetPathName()));
    TestTrue(TEXT("Preview lists the function name text"), Preview.Contains(TEXT("function name text not updated: ")));
    const FString Edit = UTurboMCPEditToolset::EditTurboMCPFunctionRename(Asset, TEXT("OnRep_Health"), TEXT("OnRep_Life"));
    AddInfo(Edit);
    TestTrue(TEXT("Rename succeeds"), Edit.StartsWith(TEXT("edited:")));
    TestEqual(TEXT("The variable names the new function"), Owner->NewVariables[0].RepNotifyFunc, FName(TEXT("OnRep_Life")));
    TestEqual(TEXT("The override has the new name"), Override->GetFName(), FName(TEXT("OnRep_Life")));
    TestTrue(TEXT("Owner compiles after the rename"), Compiles(Owner));
    TestTrue(TEXT("Child compiles after the rename"), Compiles(Child));
    const FProperty* Property = FindFProperty<FProperty>(Owner->GeneratedClass, TEXT("Health"));
    TestEqual(TEXT("The compiled property calls the new function"), Property ? Property->RepNotifyFunc : NAME_None, FName(TEXT("OnRep_Life")));
    return true;
}

// "Convert Function to Event" gives a child an event node in place of an override graph.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMemberChildEventTest, "TurboMCP.Members.ChildEvent",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPMemberChildEventTest::RunTest(const FString&)
{
    using namespace TurboMCPMemberReview;
    FFixture Fixture;
    UBlueprint* Owner = Fixture.Make(TEXT("BP_EventOwner"));
    if (!TestNotNull(TEXT("Owner"), Owner)) return false;
    const UEdGraph* Function = UBlueprintEditorLibrary::AddFunctionGraph(Owner, TEXT("OpenDoor"));
    if (!TestTrue(TEXT("Owner compiles"), Function && Compiles(Owner))) return false;
    UBlueprint* Child = Fixture.Make(TEXT("BP_EventChild"), Owner->GeneratedClass);
    if (!TestNotNull(TEXT("Child"), Child)) return false;
    UK2Node_Event* Event = AddNode<UK2Node_Event>(Child->UbergraphPages[0], [Owner](UK2Node_Event& Node)
        { Node.EventReference.SetExternalMember(TEXT("OpenDoor"), Owner->GeneratedClass); Node.bOverrideFunction = true; });
    if (!TestTrue(TEXT("Child compiles"), Compiles(Child))) return false;
    const FString Asset = Owner->GetPathName();
    for (const FString& Answer : {UTurboMCPPreviewToolset::PreviewTurboMCPFunctionRename(Asset, TEXT("OpenDoor"), TEXT("OpenGate")),
            UTurboMCPEditToolset::EditTurboMCPFunctionRename(Asset, TEXT("OpenDoor"), TEXT("OpenGate")),
            UTurboMCPPreviewToolset::PreviewTurboMCPFunctionFlags(Asset, TEXT("OpenDoor"), TEXT("keep"), TEXT("true")),
            UTurboMCPEditToolset::EditTurboMCPFunctionFlags(Asset, TEXT("OpenDoor"), TEXT("keep"), TEXT("true"))})
    {
        AddInfo(Answer);
        TestTrue(TEXT("The child event is refused by name"), Answer.StartsWith(TEXT("error:")) && Answer.Contains(Event->GetPathName()));
    }
    TestEqual(TEXT("The function keeps its name"), Function->GetFName(), FName(TEXT("OpenDoor")));
    TestTrue(TEXT("The child still compiles"), Compiles(Child));
    FBlueprintEditorUtils::RemoveNode(Child, Event, true);
    TestTrue(TEXT("Child without the event compiles"), Compiles(Child));
    TestTrue(TEXT("The rename runs without the event"), UTurboMCPEditToolset::EditTurboMCPFunctionRename(Asset, TEXT("OpenDoor"), TEXT("OpenGate")).StartsWith(TEXT("edited:")));
    return true;
}

// A removal must name what it breaks before it changes a graph.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMemberRemoveUsesTest, "TurboMCP.Members.FunctionRemoveUses",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPMemberRemoveUsesTest::RunTest(const FString&)
{
    using namespace TurboMCPMemberReview;
    FFixture Fixture;
    UBlueprint* Owner = Fixture.Make(TEXT("BP_RemoveOwner"));
    if (!TestNotNull(TEXT("Owner"), Owner)) return false;
    UEdGraph* Shared = UBlueprintEditorLibrary::AddFunctionGraph(Owner, TEXT("Shared"));
    UEdGraph* Alone = UBlueprintEditorLibrary::AddFunctionGraph(Owner, TEXT("Alone"));
    UEdGraph* OpenDoor = UBlueprintEditorLibrary::AddFunctionGraph(Owner, TEXT("OpenDoor"));
    if (!TestTrue(TEXT("Owner compiles"), Shared && Alone && OpenDoor && Compiles(Owner))) return false;
    auto Call = [Owner](UEdGraph* Graph, const TCHAR* Function)
    {
        return AddNode<UK2Node_CallFunction>(Graph, [&](UK2Node_CallFunction& Node) { Node.SetFromFunction(Owner->GeneratedClass->FindFunctionByName(Function)); });
    };
    Call(Alone, TEXT("Alone"));
    UBlueprint* User = Fixture.Make(TEXT("BP_RemoveUser"));
    UBlueprint* Child = Fixture.Make(TEXT("BP_RemoveChild"), Owner->GeneratedClass);
    if (!TestNotNull(TEXT("User"), User) || !TestNotNull(TEXT("Child"), Child)) return false;
    const UK2Node_CallFunction* Outside = Call(User->UbergraphPages[0], TEXT("Shared"));
    AddNode<UK2Node_CallFunction>(Child->UbergraphPages[0], [](UK2Node_CallFunction& Node)
        { Node.SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(TEXT("K2_SetTimer"))); })
        ->FindPinChecked(TEXT("FunctionName"))->DefaultValue = TEXT("Shared");
    UK2Node_Event* Event = AddNode<UK2Node_Event>(Child->UbergraphPages[0], [Owner](UK2Node_Event& Node)
        { Node.EventReference.SetExternalMember(TEXT("OpenDoor"), Owner->GeneratedClass); Node.bOverrideFunction = true; });
    if (!TestTrue(TEXT("Child compiles"), Compiles(Child))) return false;
    const FString Asset = Owner->GetPathName();
    Owner->GetOutermost()->SetDirtyFlag(false);

    const FString Refused = UTurboMCPEditToolset::EditTurboMCPFunctionRemove(Asset, TEXT("Shared")); AddInfo(Refused);
    TestTrue(TEXT("Callers refuse the removal"), Refused.StartsWith(TEXT("unchanged:")) && Refused.Contains(TEXT("AcceptCallers")));
    TestTrue(TEXT("The refusal names the caller"), Refused.Contains(TEXT("call node: ") + Outside->GetPathName() + TEXT(" | ") + Outside->NodeGuid.ToString()));
    TestTrue(TEXT("The refusal names the function name text"), Refused.Contains(TEXT("function name text: ") + Child->UbergraphPages[0]->GetPathName()));
    TestTrue(TEXT("The refusal states what was not searched"), Refused.Contains(TEXT("property access paths, view model bindings"))
        && Refused.Contains(TEXT("were not searched")));
    for (const bool bAccept : {false, true})
    {
        const FString Overridden = UTurboMCPEditToolset::EditTurboMCPFunctionRemove(Asset, TEXT("OpenDoor"), bAccept); AddInfo(Overridden);
        TestTrue(TEXT("A child event always refuses the removal"), Overridden.StartsWith(TEXT("unchanged:")) && Overridden.Contains(Event->GetPathName()));
    }
    TestTrue(TEXT("A refusal keeps the functions"), Owner->FunctionGraphs.Contains(Shared) && Owner->FunctionGraphs.Contains(OpenDoor));
    TestFalse(TEXT("A refusal keeps the package clean"), Owner->GetOutermost()->IsDirty());

    // Above the candidate limit, only an accepted removal runs, and an override in a child still refuses it.
    {
        const TGuardValue<int32> Limit(FTurboMCPFunctionPackageScan::MaxCandidates, 1);
        const FString Over = UTurboMCPEditToolset::EditTurboMCPFunctionRemove(Asset, TEXT("Shared")); AddInfo(Over);
        TestTrue(TEXT("Above the limit the removal is refused"), Over.StartsWith(TEXT("error:")) && Over.Contains(TEXT("AcceptCallers")) && Owner->FunctionGraphs.Contains(Shared));
        TestTrue(TEXT("Above the limit a child event refuses the removal"), UTurboMCPEditToolset::EditTurboMCPFunctionRemove(Asset, TEXT("OpenDoor"), true).Contains(Event->GetPathName()));
        const FString Partial = UTurboMCPEditToolset::EditTurboMCPFunctionRemove(Asset, TEXT("Shared"), true); AddInfo(Partial);
        TestTrue(TEXT("Above the limit the accepted removal runs"), Partial.StartsWith(TEXT("changed:")) && Partial.Contains(TEXT("The search is not complete"))
            && Partial.Contains(Outside->GetPathName()));
        TestTrue(TEXT("Undo of that removal"), GEditor->UndoTransaction() && Owner->FunctionGraphs.Contains(Shared));
    }
    const FName OneUser(TEXT("/Game/Tests/OneUser"));
    const FTurboMCPFunctionPackageScan Placed = FTurboMCPFunctionDependencyScan::CollectPackages({Owner->GetPackage()->GetFName()},
        [OneUser](FName Package, TArray<FName>& Out)
        {
            for (int32 Index = 0; Index < 5000; ++Index) Out.Add(FName(TEXT("/Game/Tests/PlacedActor"), Index));
            Out.Add(OneUser);
        },
        [](FName, FString&) { return false; }, [OneUser](FName Package) { return Package != OneUser; });
    TestTrue(TEXT("A package that holds no Blueprint does not count for the limit"), Placed.Error.IsEmpty() && Placed.Candidates.Num() == 2);

    const FString Accepted = UTurboMCPEditToolset::EditTurboMCPFunctionRemove(Asset, TEXT("Shared"), true); AddInfo(Accepted);
    TestTrue(TEXT("The accepted removal runs and names the caller"), Accepted.StartsWith(TEXT("changed:")) && Accepted.Contains(Outside->GetPathName()));
    TestFalse(TEXT("The function is gone"), Owner->FunctionGraphs.Contains(Shared));
    TestTrue(TEXT("One undo restores the function"), GEditor->UndoTransaction() && Owner->FunctionGraphs.Contains(Shared));
    // A source control diff loads an old revision of a child, and this copy still overrides the function.
    UBlueprint* Old = Fixture.Make(TEXT("BP_RemoveOldRevision"), Owner->GeneratedClass);
    if (!TestNotNull(TEXT("Old revision"), Old)) return false;
    Old->GetPackage()->SetPackageFlags(PKG_ForDiffing);
    FBlueprintEditorUtils::AddFunctionGraph<UClass>(Old, FBlueprintEditorUtils::CreateNewGraph(Old, TEXT("Alone"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass()),
        false, Owner->GeneratedClass);
    const FString Recursive = UTurboMCPEditToolset::EditTurboMCPFunctionRemove(Asset, TEXT("Alone")); AddInfo(Recursive);
    TestTrue(TEXT("A call in the function itself is not a caller"), Recursive.StartsWith(TEXT("changed:")) && Recursive.Contains(TEXT("broken uses found before the removal: 0")));

    // A child override graph is refused in the parent. In the child, its removal leaves the function of the parent.
    FBlueprintEditorUtils::RemoveNode(Child, Event, true);
    UEdGraph* Override = FBlueprintEditorUtils::CreateNewGraph(Child, TEXT("OpenDoor"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
    FBlueprintEditorUtils::AddFunctionGraph<UClass>(Child, Override, false, Owner->GeneratedClass);
    AddNode<UK2Node_CallFunction>(Child->UbergraphPages[0], [](UK2Node_CallFunction& Node) { Node.FunctionReference.SetSelfMember(TEXT("OpenDoor")); });
    if (!TestTrue(TEXT("Child with an override graph compiles"), Compiles(Child))) return false;
    TestTrue(TEXT("The override graph refuses the removal in the parent"),
        UTurboMCPEditToolset::EditTurboMCPFunctionRemove(Asset, TEXT("OpenDoor"), true).Contains(TEXT("override graph: ") + Override->GetPathName()));
    const FString Inherited = UTurboMCPEditToolset::EditTurboMCPFunctionRemove(Child->GetPathName(), TEXT("OpenDoor")); AddInfo(Inherited);
    TestTrue(TEXT("The override itself can go, because its callers use the parent"), Inherited.StartsWith(TEXT("changed:")) && Inherited.Contains(TEXT("parent class also has this function")));
    TestTrue(TEXT("Child compiles after that"), Compiles(Child));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMemberDefaultsTest, "TurboMCP.Members.VariableDefaults",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPMemberDefaultsTest::RunTest(const FString&)
{
    using namespace TurboMCPMemberReview;
    FFixture Fixture;
    UBlueprint* Source = Fixture.Make(TEXT("BP_DefaultSource"));
    UBlueprint* Target = Fixture.Make(TEXT("BP_DefaultTarget"));
    if (!TestNotNull(TEXT("Source"), Source) || !TestNotNull(TEXT("Target"), Target)) return false;
    // Property text, which the compiler does not read for these types without a conversion.
    const FString Added = UTurboMCPEditToolset::EditTurboMCPVarsAdd(Source->GetPathName(), TEXT("Place: transform default=(Translation=(X=100,Y=2,Z=3),Scale3D=(X=2,Y=2,Z=2)), ")
        TEXT("Offset: vector default=(X=100), Turn: rotator default=(Pitch=90), Tint: linearcolor default=(R=1,G=0.5,B=0,A=0.25), Count: int default=010, Kind: name default=Plain, ")
        TEXT("Spun: transform default=(Rotation=(X=0,Y=0,Z=0.7071068,W=0.7071068),Translation=(X=1,Y=2,Z=3),Scale3D=(X=1,Y=1,Z=1))"));
    AddInfo(Added);
    if (!TestTrue(TEXT("Variables added"), Added.StartsWith(TEXT("changed")))) return false;
    TestTrue(TEXT("Source compiles"), Compiles(Source));
    const FString Merged = UTurboMCPEditToolset::EditTurboMCPMergeMembers(Source->GetPathName(), Target->GetPathName(), FString());
    AddInfo(Merged);
    TestTrue(TEXT("Members merged"), Merged.StartsWith(TEXT("edited:")));
    TestTrue(TEXT("Target compiles"), Compiles(Target));
    for (UBlueprint* Blueprint : {Source, Target})
    {
        UObject* Defaults = Blueprint->GeneratedClass->GetDefaultObject();
        auto Value = [&]<typename T>(const TCHAR* Name, const T& Fallback)
        {
            const FProperty* Property = FindFProperty<FProperty>(Blueprint->GeneratedClass, Name);
            return Property ? *Property->ContainerPtrToValuePtr<T>(Defaults) : Fallback;
        };
        const FTransform Place = Value(TEXT("Place"), FTransform::Identity);
        TestEqual(Blueprint->GetName() + TEXT(" transform translation"), Place.GetTranslation(), FVector(100, 2, 3));
        TestEqual(Blueprint->GetName() + TEXT(" transform scale"), Place.GetScale3D(), FVector(2));
        // The rotation is stored in degrees with six decimals, so it has a tolerance.
        const FTransform Spun = Value(TEXT("Spun"), FTransform::Identity);
        TestTrue(Blueprint->GetName() + TEXT(" transform with a rotation"), Spun.GetRotation().Equals(FQuat(0, 0, 0.7071068, 0.7071068))
            && Spun.GetTranslation() == FVector(1, 2, 3) && Spun.GetScale3D() == FVector::OneVector);
        TestEqual(Blueprint->GetName() + TEXT(" vector"), Value(TEXT("Offset"), FVector::ZeroVector), FVector(100, 0, 0));
        TestEqual(Blueprint->GetName() + TEXT(" rotator"), Value(TEXT("Turn"), FRotator::ZeroRotator), FRotator(90, 0, 0));
        TestEqual(Blueprint->GetName() + TEXT(" color"), Value(TEXT("Tint"), FLinearColor::Transparent), FLinearColor(1, 0.5f, 0, 0.25f));
        TestEqual(Blueprint->GetName() + TEXT(" decimal integer"), Value(TEXT("Count"), int32(0)), 10);
        TestEqual(Blueprint->GetName() + TEXT(" name"), Value(TEXT("Kind"), FName()), FName(TEXT("Plain")));
    }
    for (const TCHAR* Bad : {TEXT("Bad: vector default=(X=abc)"), TEXT("Bad: object</Script/Engine.StaticMesh> default=/Game/Typo.Typo"), TEXT("Bad: vector default=(X=0.0000001)"),
        // The compiler reads these complete texts and stores zero for the bad member.
        TEXT("Bad: vector default=(X=abc,Y=1,Z=2)"), TEXT("Bad: vector default=(X=,Y=1,Z=2)"), TEXT("Bad: rotator default=(Pitch=1,Yaw=abc,Roll=2)"),
        TEXT("Bad: transform default=(Rotation=(X=0,Y=0,Z=0.7071068,W=0.7071068),Translation=(X=0.0000001,Y=2,Z=3),Scale3D=(X=1,Y=1,Z=1))"),
        TEXT("Bad: linearcolor default=(R=abc,G=1,B=1,A=1)"), TEXT("Bad: linearcolor default=(R=1,G=1,B=1,A=x)")})
        TestTrue(FString::Printf(TEXT("Refused: %s"), Bad), UTurboMCPPreviewToolset::PreviewTurboMCPVarsAdd(Source->GetPathName(), Bad).StartsWith(TEXT("error:")));
    for (const TCHAR* Good : {TEXT("Good: vector default=(X=1,Y=-2.5,Z=3e2)"), TEXT("Good: rotator default=(Pitch=1, Yaw=2, Roll=3)"), TEXT("Good: linearcolor default=(R=1.0f,G=1,B=1)")})
        TestTrue(FString::Printf(TEXT("Accepted: %s"), Good), UTurboMCPPreviewToolset::PreviewTurboMCPVarsAdd(Source->GetPathName(), Good).StartsWith(TEXT("preview:")));
    // The other forms that the compiler reads. The list of variables cannot hold them, because a space or a comma ends a field there.
    const struct { UScriptStruct* Struct; const TCHAR* Text; bool bGood; } Forms[] = {
        {TBaseStructure<FLinearColor>::Get(), TEXT("R=1 G=0 B=0 A=1"), true}, {TBaseStructure<FLinearColor>::Get(), TEXT("R=1 G=abc B=0 A=1"), false},
        {TBaseStructure<FRotator>::Get(), TEXT("P=10 Y=20 R=30"), true}, {TBaseStructure<FRotator>::Get(), TEXT("P=1 Y= R=3"), false},
        {TBaseStructure<FVector>::Get(), TEXT("X=1 abc Y=2 Z=3"), false},
        {TBaseStructure<FTransform>::Get(), TEXT("X=1,Y=2,Z=3|P=0,Y=90,R=0|X=1,Y=1,Z=1"), true},
        {TBaseStructure<FTransform>::Get(), TEXT("X=1,Y=2,Z=abc|P=0,Y=0,R=0|X=1,Y=1,Z=1"), false},
        {TBaseStructure<FTransform>::Get(), TEXT("X=1,Y=2,Z=|P=0,Y=0,R=0|X=1,Y=1,Z=1"), false}};
    for (const auto& Form : Forms)
    {
        FString Text = Form.Text;
        const FString Error = FTurboMCPTypeParser::NormalizeDefault(Type(UEdGraphSchema_K2::PC_Struct, Form.Struct), Text);
        if (Form.bGood) TestTrue(FString::Printf(TEXT("Accepted without a change: %s: %s"), Form.Text, *Error), Error.IsEmpty() && Text == Form.Text);
        else TestTrue(FString::Printf(TEXT("Refused: %s: %s"), Form.Text, *Error), Error.Contains(TEXT("is not a number")));
    }
    const FString StructPreview = UTurboMCPPreviewToolset::PreviewTurboMCPStructNew(TEXT("/Game/Tests/S_CompilerForms"), TEXT("Tint: linearcolor, default=R=1 G=0 B=0 A=1, Turn: rotator, default=P=10 Y=20 R=30"));
    if (!TestFalse(TEXT("A struct field accepts the forms with spaces"), StructPreview.StartsWith(TEXT("error:")))) AddInfo(StructPreview);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMemberStructDefaultsTest, "TurboMCP.Members.StructDefaults",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPMemberStructDefaultsTest::RunTest(const FString&)
{
    using namespace TurboMCPMemberReview;
    FFixture Fixture;
    UBlueprint* Blueprint = Fixture.Make(TEXT("BP_StructDefaults"));
    if (!TestNotNull(TEXT("Blueprint"), Blueprint)) return false;
    const FString Asset = Blueprint->GetPathName();
    // The engine importer gives no message for these texts and leaves out the bad part.
    for (const TCHAR* Bad : {TEXT("vector2d default=(X=1,Q=2)"), TEXT("vector2d default=(X=abc,Y=1)"), TEXT("vector2d default=(X=,Y=1)"), TEXT("vector default=(X=1,Q=2)"),
        TEXT("/Script/SlateCore.Margin default=(Left=4,Topp=8)"), TEXT("color default=(R=300,G=0,B=0,A=255)"), TEXT("array<vector> default=((X=1,Y=2,Z=abc))"),
        TEXT("array<int> default=(1,abc)"), TEXT("map<name,int> default=((One,1),(One,2))"), TEXT("array<object</Script/Engine.StaticMesh>> default=(\"/Game/Typo.Typo\")")})
    {
        const FString Answer = UTurboMCPPreviewToolset::PreviewTurboMCPVarsAdd(Asset, FString(TEXT("Bad: ")) + Bad);
        TestTrue(FString::Printf(TEXT("Refused: %s: %s"), Bad, *Answer), Answer.StartsWith(TEXT("error:")));
    }
    TestTrue(TEXT("The answer names the member"), UTurboMCPPreviewToolset::PreviewTurboMCPVarsAdd(Asset, TEXT("Bad: vector2d default=(X=1,Q=2)")).Contains(TEXT("no field Q")));
    const FString Added = UTurboMCPEditToolset::EditTurboMCPVarsAdd(Asset, TEXT("Size: vector2d default=(X=1.5f,Y=2e1), Half: vector2d default=(Y=3), Tint: color default=(R=1,G=2,B=3,A=4), ")
        TEXT("Edge: /Script/SlateCore.Margin default=(Left=4), Numbers: array<int> default=(1,2,3), Nothing: array<int> default=(), Words: array<string> default=(\"a,b\",\"c\"), ")
        TEXT("Points: array<vector> default=((X=1,Y=2,Z=3),(X=4)), Counts: map<name,int> default=((One,1),(Two,2))"));
    if (!TestTrue(TEXT("Correct texts are accepted: ") + Added, Added.StartsWith(TEXT("changed")))) return false;
    TestTrue(TEXT("The Blueprint compiles"), Compiles(Blueprint));
    auto Default = [Blueprint]<typename T>(const TCHAR* Name, const T& Fallback)
    {
        const FProperty* Property = FindFProperty<FProperty>(Blueprint->GeneratedClass, Name);
        return Property ? *Property->ContainerPtrToValuePtr<T>(Blueprint->GeneratedClass->GetDefaultObject()) : Fallback;
    };
    TestEqual(TEXT("Size"), Default(TEXT("Size"), FVector2D::ZeroVector), FVector2D(1.5, 20));
    TestEqual(TEXT("Half"), Default(TEXT("Half"), FVector2D::ZeroVector), FVector2D(0, 3));
    TestEqual(TEXT("Tint"), Default(TEXT("Tint"), FColor::Transparent), FColor(1, 2, 3, 4));
    TestTrue(TEXT("Edge"), Default(TEXT("Edge"), FMargin()) == FMargin(4, 0, 0, 0));
    TestTrue(TEXT("Numbers"), Default(TEXT("Numbers"), TArray<int32>()) == TArray<int32>({1, 2, 3}));
    TestTrue(TEXT("Nothing"), Default(TEXT("Nothing"), TArray<int32>({1})).IsEmpty());
    TestTrue(TEXT("Words"), Default(TEXT("Words"), TArray<FString>()) == TArray<FString>({TEXT("a,b"), TEXT("c")}));
    TestTrue(TEXT("Points"), Default(TEXT("Points"), TArray<FVector>()) == TArray<FVector>({FVector(1, 2, 3), FVector(4, 0, 0)}));
    const TMap<FName, int32> Counts = Default(TEXT("Counts"), TMap<FName, int32>());
    TestTrue(TEXT("Counts"), Counts.Num() == 2 && Counts.FindRef(TEXT("One")) == 1 && Counts.FindRef(TEXT("Two")) == 2);
    return true;
}

namespace TurboMCPMemberReview
{
FString Repeat(const TCHAR* Item, const TCHAR* Separator)
{
    TArray<FString> Items;
    for (int32 Index = 0; Index < 64; ++Index) Items.Add(FString::Printf(TEXT("%s%02d"), Item, Index));
    return FString::Join(Items, Separator);
}

/** The help text of one tool argument. */
FString ArgumentHelp(const UFunction& Function, const FString& Argument)
{
    const FString Help = Function.GetMetaData(TEXT("ToolTip"));
    const int32 Start = Help.Find(TEXT("@param ") + Argument + TEXT(" "), ESearchCase::CaseSensitive);
    if (Start == INDEX_NONE) return FString();
    const int32 End = Help.Find(TEXT("@"), ESearchCase::CaseSensitive, ESearchDir::FromStart, Start + 1);
    return Help.Mid(Start, End == INDEX_NONE ? MAX_int32 : End - Start);
}
}

// The check at the tool entry must know what each argument holds. A list that it reads as one name refuses normal calls.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPArgumentLengthTest, "TurboMCP.Members.ArgumentLength",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPArgumentLengthTest::RunTest(const FString&)
{
    using namespace TurboMCPMemberReview;
    const FString Long = FString::ChrN(1100, TEXT('a'));
    struct FCase { FString Legal; TArray<FString> Refused; };
    TMap<FString, FCase> Cases;
    auto Add = [&Cases](std::initializer_list<const TCHAR*> Names, const FString& Legal, const TArray<FString>& Refused)
    {
        for (const TCHAR* Name : Names) Cases.Add(Name, FCase{Legal, Refused});
    };
    const TCHAR* const Path = TEXT("/Game/Some/Folder/BP_AssetNumber");
    // The equal signs do not separate names, so the complete text is one name.
    const FString Equals = FString::ChrN(550, TEXT('a')) + TEXT("=") + FString::ChrN(550, TEXT('b'));
    Add({TEXT("Assets"), TEXT("Exclude"), TEXT("GraphFilter"), TEXT("MainPath"), TEXT("NodeIds"), TEXT("PreviewTurboMCPComment.Nodes"),
        TEXT("EditTurboMCPComment.Nodes"), TEXT("Toolsets"), TEXT("Widgets"), TEXT("WrapAfter"), TEXT("ReadTurboMCPDataAssetProperty.Asset"),
        TEXT("ReadTurboMCPDataAssetProperty.Property"), TEXT("EditTurboMCPTrace.NodeId"), TEXT("LookTurboMCPCapture.Target")},
        Repeat(Path, TEXT(",")) + TEXT("|") + Repeat(Path, TEXT(" | ")), {Long, TEXT("A,") + Long, Long + TEXT("|A"), Equals});
    Add({TEXT("Checks"), TEXT("Columns"), TEXT("Inputs"), TEXT("Kinds"), TEXT("Outputs"), TEXT("ReadTurboMCPBPLint.Assets")},
        Repeat(Path, TEXT(", ")), {TEXT("A,") + Long, Repeat(Path, TEXT("|"))});
    Add({TEXT("LookTurboMCPGraphPositions.NodeIds")}, Repeat(Path, TEXT("\n")), {TEXT("A\n") + Long, Repeat(Path, TEXT(","))});
    Add({TEXT("Query"), TEXT("Words")}, Repeat(TEXT("SomeSearchWord"), TEXT(" ")), {TEXT("A ") + Long});
    Add({TEXT("Values")}, Repeat(TEXT("Name=Some display name"), TEXT(",")), {TEXT("A,") + Long});
    Add({TEXT("Groups"), TEXT("Links"), TEXT("MovableNodeIdsJson"), TEXT("Names"), TEXT("Operations"), TEXT("Options"), TEXT("Positions"),
        TEXT("Rules"), TEXT("PreviewTurboMCPGraphRemove.Nodes"), TEXT("EditTurboMCPGraphRemove.Nodes")},
        TEXT("[{\"id\":\"") + Repeat(Path, TEXT("\",\"x\":4},{\"id\":\"")) + TEXT("\"}]"),
        {TEXT("[[\"") + Long + TEXT("\"]]"), TEXT("{\"") + Long + TEXT("\":\"A\"}")});
    Add({TEXT("Arguments"), TEXT("InitialFieldsJSON"), TEXT("QueryJSON"), TEXT("SampleValuesJson"), TEXT("SlotFieldsJSON")},
        TEXT("{\"Label\":\"") + Long + TEXT("\"}"), {TEXT("{\"") + Long + TEXT("\":\"A\"}")});
    Add({TEXT("PreviewTurboMCPGraphCheck.Text"), TEXT("PreviewTurboMCPGraphAppend.Text"), TEXT("EditTurboMCPGraphAppend.Text"),
        TEXT("PreviewTurboMCPGraphPatch.Text"), TEXT("EditTurboMCPGraphPatch.Text"), TEXT("PreviewTurboMCPGraphReplace.Text"), TEXT("EditTurboMCPGraphReplace.Text")},
        TEXT("; a remark ") + Long + TEXT("\n(\"Development|PrintString\" ; label A\n InString \"") + Long + TEXT("; (-> x:y)\" ; in 3\n)\n"),
        {TEXT("(\"") + Long + TEXT("\"\n)\n"), TEXT("(") + Long + TEXT("\n)\n"), TEXT("(Type ; label ") + Long + TEXT("\n)\n"),
        TEXT("(Type ; BP_A:EventGraph") + Long + TEXT(":0123456789abcdef0123456789abcdef\n)\n"),
        TEXT("(Type\n ") + Long + TEXT(" 1\n)\n"), TEXT("(Type\n In (-> ") + Long + TEXT(":Out)\n)\n"), TEXT("(Type\n In (-> A:") + Long + TEXT(")\n)\n"),
        TEXT("; tmcp-unlink-v1: {\"fromNode\":\"") + Long + TEXT("\"}\n")});
    Add({TEXT("Changes"), TEXT("Command"), TEXT("Confirm"), TEXT("Confirmation"), TEXT("Contains"), TEXT("Cursor"), TEXT("Default"), TEXT("EntryFilter"),
        TEXT("Fields"), TEXT("Filter"), TEXT("Key"), TEXT("Overrides[]"), TEXT("PreviewToken"), TEXT("Revision"), TEXT("RowFilter"), TEXT("Rows[]"), TEXT("Text"),
        TEXT("Value"), TEXT("Values[]"), TEXT("Variables")}, Long, {});

    // Each argument that holds one name. Add a new argument here, or give it a legal long text above.
    TArray<FString> NameList;
    FString(TEXT("Action AnchorNodeId Asset AssetPath Box ButtonFilter Cap Category ClassFilter ClassPath Color Const ContainingCommentId Continuation Count DestinationBox ")
        TEXT("Detail Direction Enabled EventName Execution ExpectedParent ExposeOnSpawn Folder Force Format Function FunctionName FunctionOrEvent GraphName Include InstanceEditable ")
        TEXT("Interface KeepOld KeepSource Kind LayoutMode Limit Map MatchMode MemberKind MemberName Mode Name NewClass NewName NewParent NodeClass NodeId NodeIds[] ObjectNodeId ")
        TEXT("ObjectPath ObjectPin Operation OutputProperty PackagePath Parent ParentClass Path PinName Placement Private Property Pure Reader ReplacementTypeId RouteWires Scope ")
        TEXT("Seconds Since Size Source SourceAsset SourceGraph SourceNodeId SourcePin SourceWidget Struct Target TargetAsset TargetGraph TargetNodeId TargetPin TargetTypeId ")
        TEXT("TextMode TokenBudget Tool ToolName Toolset ToolsetName Type TypeId Widget WidgetClass WidgetName WorldPath PreviewTurboMCPNodeType.Words"))
        .ParseIntoArray(NameList, TEXT(" "));
    const TSet<FString> Names(NameList);

    int32 Checked = 0;
    FString Error;
    for (const TSubclassOf<UToolsetDefinition>& Toolset : TurboMCPToolsets::GetToolsetClasses())
        for (TFieldIterator<UFunction> Function(Toolset.Get(), EFieldIteratorFlags::ExcludeSuper); Function; ++Function)
        {
            if (!Function->HasMetaData(TEXT("AICallable"))) continue;
            for (TFieldIterator<FProperty> It(*Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
            {
                if (It->HasAnyPropertyFlags(CPF_ReturnParm)) continue;
                const bool bArray = CastField<FArrayProperty>(*It) != nullptr;
                if (!bArray && !CastField<FStrProperty>(*It)) continue;
                auto Accepts = [&](const FString& Value)
                {
                    const TSharedRef<FJsonObject> Input = MakeShared<FJsonObject>();
                    const FString Key = FJsonObjectConverter::StandardizeCase(It->GetName());
                    if (bArray) Input->SetArrayField(Key, {MakeShared<FJsonValueString>(Value)});
                    else Input->SetStringField(Key, Value);
                    FString Json;
                    FJsonSerializer::Serialize(Input, TJsonWriterFactory<>::Create(&Json));
                    const bool bAccepted = TurboMCPNameLength::CheckArguments(**Function, Json, Error);
                    if (!bAccepted) TestTrue(Function->GetName() + TEXT(": the refusal gives the limit"), Error.Contains(TEXT("is too long")) && Error.Contains(TurboMCPNameLength::Limit()));
                    return bAccepted;
                };
                ++Checked;
                const FString Argument = It->GetName() + (bArray ? TEXT("[]") : TEXT(""));
                const FString Full = Function->GetName() + TEXT(".") + Argument;
                const FCase* Case = Names.Contains(Full) ? nullptr : Cases.Find(Full);
                if (!Case && !Names.Contains(Full)) Case = Cases.Find(Argument);
                if (Case)
                {
                    TestTrue(Full + TEXT(" accepts a legal long text"), Accepts(Case->Legal));
                    for (const FString& Refused : Case->Refused) TestFalse(Full + TEXT(" refuses a long name: ") + Refused.Left(40), Accepts(Refused));
                    continue;
                }
                if (!Names.Contains(Full) && !Names.Contains(Argument)) AddError(Full + TEXT(" is not classified. Add it to TurboMCPNameLength.cpp and to this test."));
                TestFalse(Full + TEXT(" refuses a long name"), Accepts(Long));
                // An old argument name can hold a list in a new tool.
                const FString Help = ArgumentHelp(**Function, It->GetName());
                if (Argument != TEXT("Color") && (Help.Contains(TEXT("separated")) || Help.Contains(TEXT("JSON array")) || Help.Contains(TEXT("JSON object"))))
                    AddError(Full + TEXT(" is a list in its help text, but the check reads it as one name."));
            }
        }
    AddInfo(FString::Printf(TEXT("arguments checked: %d"), Checked));
    TestTrue(TEXT("Most tools were checked"), Checked > 500);
    const UFunction* DataAsset = UTurboMCPReadToolset::StaticClass()->FindFunctionByName(TEXT("ReadTurboMCPDataAssetProperty"));
    TestTrue(TEXT("The help text is available"), DataAsset && ArgumentHelp(*DataAsset, TEXT("Asset")).Contains(TEXT("separated by commas")));
    return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMemberNameLengthTest, "TurboMCP.Members.NameLength",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPMemberNameLengthTest::RunTest(const FString&)
{
    const FString Long = FString::ChrN(1100, TEXT('a'));
    FString Error;
    FString List;
    for (int32 Index = 0; Index < 300; ++Index) List += FString::Printf(TEXT("Name%d,"), Index);

    // The shared readers of names inside free text.
    FTurboMCPAssetResolver::FResolved Resolved;
    TestTrue(TEXT("Resolver refuses a long path"), FTurboMCPAssetResolver::Resolve(TEXT("/Game/") + Long, Resolved).Contains(TEXT("too long")));
    FEdGraphPinType PinType;
    TestFalse(TEXT("Type parser refuses a long type"), FTurboMCPTypeParser::Resolve(TEXT("/Script/") + Long, PinType, Error));
    FString Default = Long;
    TestFalse(TEXT("A long name default is refused"), FTurboMCPTypeParser::NormalizeDefault(TurboMCPMemberReview::Type(UEdGraphSchema_K2::PC_Name), Default).IsEmpty());
    TestTrue(TEXT("A long string default is accepted"), FTurboMCPTypeParser::NormalizeDefault(TurboMCPMemberReview::Type(UEdGraphSchema_K2::PC_String), Default).IsEmpty());
    TestTrue(TEXT("A long enumerator is refused"), UTurboMCPPreviewToolset::PreviewTurboMCPEnumAdd(TEXT("/Game/Tests/E_Long"), Long).StartsWith(TEXT("error:")));

    // The importer makes a name from each part of a struct value, and no name from a string.
    const UScriptStruct* Description = FBPVariableDescription::StaticStruct();
    const FProperty* NameValue = Description->FindPropertyByName(GET_MEMBER_NAME_CHECKED(FBPVariableDescription, VarName));
    const FProperty* StringValue = Description->FindPropertyByName(GET_MEMBER_NAME_CHECKED(FBPVariableDescription, FriendlyName));
    const FProperty* TextValue = Description->FindPropertyByName(GET_MEMBER_NAME_CHECKED(FBPVariableDescription, Category));
    const FProperty* ArrayValue = Description->FindPropertyByName(GET_MEMBER_NAME_CHECKED(FBPVariableDescription, MetaDataArray));
    if (!TestTrue(TEXT("Import properties"), NameValue && StringValue && TextValue && ArrayValue)) return false;
    auto Imports = [](const FProperty* Property, const FString& Text) { return TurboMCPDataAssetValues::LongTextIssue(Property, Text, nullptr).IsEmpty(); };
    TestFalse(TEXT("Long name value"), Imports(NameValue, Long));
    TestTrue(TEXT("Long string value"), Imports(StringValue, Long));
    TestTrue(TEXT("Long text value"), Imports(TextValue, Long));
    TestFalse(TEXT("Long string table name"), Imports(TextValue, TEXT("LOCTABLE(\"") + Long + TEXT("\",\"Key\")")));
    TestFalse(TEXT("Long name in a struct"), Imports(ArrayValue, TEXT("((DataKey=\"") + Long + TEXT("\"))")));
    FString Elements;
    for (int32 Index = 0; Index < 100; ++Index) Elements += FString::Printf(TEXT("%s(DataKey=\"Key%d\",DataValue=\"A, B\")"), Index ? TEXT(",") : TEXT(""), Index);
    TestTrue(TEXT("Long list of short names"), Imports(ArrayValue, TEXT("(") + Elements + TEXT(")")));

    // Defaults of containers and structs. Strings and texts inside them have no limit.
    auto DefaultError = [](FEdGraphPinType PinType, EPinContainerType Container, FString Value)
    {
        PinType.ContainerType = Container;
        return FTurboMCPTypeParser::NormalizeDefault(PinType, Value);
    };
    const FEdGraphPinType NameType = TurboMCPMemberReview::Type(UEdGraphSchema_K2::PC_Name);
    const FEdGraphPinType StringType = TurboMCPMemberReview::Type(UEdGraphSchema_K2::PC_String);
    const FEdGraphPinType TextType = TurboMCPMemberReview::Type(UEdGraphSchema_K2::PC_Text);
    const FEdGraphPinType StructType = TurboMCPMemberReview::Type(UEdGraphSchema_K2::PC_Struct, FBPVariableMetaDataEntry::StaticStruct());
    const FString Quoted = TEXT("(\"") + Long + TEXT("\")");
    TestTrue(TEXT("Long name in an array default"), DefaultError(NameType, EPinContainerType::Array, Quoted).Contains(TEXT("at most")));
    TestTrue(TEXT("Long name in a set default"), DefaultError(NameType, EPinContainerType::Set, Quoted).Contains(TEXT("at most")));
    TestTrue(TEXT("Long name in a struct default"), DefaultError(StructType, EPinContainerType::None, TEXT("(DataKey=\"") + Long + TEXT("\")")).Contains(TEXT("at most")));
    TestEqual(TEXT("Long string in an array default"), DefaultError(StringType, EPinContainerType::Array, Quoted), FString());
    TestEqual(TEXT("Long text in an array default"), DefaultError(TextType, EPinContainerType::Array, Quoted), FString());
    TestEqual(TEXT("Long string in a struct default"), DefaultError(StructType, EPinContainerType::None, TEXT("(DataKey=\"Key\",DataValue=\"") + Long + TEXT("\")")), FString());
    FEdGraphPinType MapType = NameType;
    MapType.PinValueType.TerminalCategory = UEdGraphSchema_K2::PC_String;
    TestTrue(TEXT("Long key in a map default"), DefaultError(MapType, EPinContainerType::Map, TEXT("((\"") + Long + TEXT("\", \"A\"))")).Contains(TEXT("at most")));
    TestEqual(TEXT("Long string in a map default"), DefaultError(MapType, EPinContainerType::Map, TEXT("((\"A\", \"") + Long + TEXT("\"))")), FString());
    // The engine reads all text up to an equal sign as one field name, with the commas.
    FString Fields = TEXT("(");
    for (int32 Index = 0; Index < 600; ++Index) Fields += TEXT("1,");
    Fields += TEXT("X=1)");
    TestFalse(TEXT("Many parts without a field name"), DefaultError(TurboMCPMemberReview::Type(UEdGraphSchema_K2::PC_Struct, TBaseStructure<FIntPoint>::Get()), EPinContainerType::None, Fields).IsEmpty());
    UScriptStruct* Tags = FindObject<UScriptStruct>(nullptr, TEXT("/Script/GameplayTags.GameplayTagContainer"));
    if (TestNotNull(TEXT("Tag container"), Tags))
        TestFalse(TEXT("Many tags without a field name"), DefaultError(TurboMCPMemberReview::Type(UEdGraphSchema_K2::PC_Struct, Tags), EPinContainerType::None, Fields).IsEmpty());
    TestFalse(TEXT("A long name with commas"), Imports(NameValue, List));

    // Long names in other text arguments get a refusal, not an engine name.
    TestTrue(TEXT("Bulk export refuses a long folder"), UTurboMCPReadToolset::ReadTurboMCPBulkExport(TEXT("ReadTurboMCPNodeFind"),
        FString::Printf(TEXT("{\"asset\":\"/Game/%s\",\"scope\":\"folder\",\"words\":\"x\"}"), *Long), 1, 5, 1).Contains(TEXT("too long")));
    TurboMCPMemberReview::FFixture Fixture;
    UBlueprint* Blueprint = Fixture.Make(TEXT("BP_LongPin"));
    if (!TestNotNull(TEXT("Blueprint"), Blueprint)) return false;
    const FString LongDefault = UTurboMCPPreviewToolset::PreviewTurboMCPVarsAdd(Blueprint->GetPathName(), TEXT("Names: array<name> default=") + Quoted);
    TestTrue(TEXT("Variable preview refuses a long array element: ") + LongDefault.Left(300), LongDefault.StartsWith(TEXT("error:")) && LongDefault.Contains(TEXT("at most")));
    UEdGraph* Graph = Blueprint->UbergraphPages[0];
    UK2Node_CallFunction* Call = TurboMCPMemberReview::AddNode<UK2Node_CallFunction>(Graph, [](UK2Node_CallFunction& Node)
    {
        Node.SetFromFunction(UKismetSystemLibrary::StaticClass()->FindFunctionByName(GET_FUNCTION_NAME_CHECKED(UKismetSystemLibrary, PrintString)));
    });
    const FString LongPin = UTurboMCPPreviewToolset::PreviewTurboMCPGraphAppend(Blueprint->GetPathName(), Graph->GetName(),
        FString::Printf(TEXT("(%s ; %s\n %s \"1\"\n)\n"), *TurboMCPNodeId::GetNodeTypeId(Call), *TurboMCPNodeId::MakeForNode(Call, true), *Long));
    TestTrue(TEXT("Append refuses a long pin name: ") + LongPin.Replace(*Long, TEXT("<long>")).Left(600), LongPin.Contains(TEXT("unchanged: 1 refusal(s)")) && LongPin.Contains(TEXT("line 2")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMemberBoundEventTest, "TurboMCP.Members.BoundEventUse",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPMemberBoundEventTest::RunTest(const FString&)
{
    using namespace TurboMCPMemberReview;
    FFixture Fixture;
    UBlueprint* Blueprint = Fixture.Make(TEXT("BP_BoundEvent"));
    if (!TestNotNull(TEXT("Blueprint"), Blueprint)) return false;
    FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("Hit"), Type(UEdGraphSchema_K2::PC_Object, UPrimitiveComponent::StaticClass()));
    FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("Free"), Type(UEdGraphSchema_K2::PC_Object, UPrimitiveComponent::StaticClass()));
    if (!TestTrue(TEXT("Blueprint compiles"), Compiles(Blueprint))) return false;
    UK2Node_ComponentBoundEvent* Event = AddNode<UK2Node_ComponentBoundEvent>(Blueprint->UbergraphPages[0], [&](UK2Node_ComponentBoundEvent& Node)
    {
        Node.InitializeComponentBoundEventParams(FindFProperty<FObjectProperty>(Blueprint->SkeletonGeneratedClass, TEXT("Hit")),
            FindFProperty<FMulticastDelegateProperty>(UPrimitiveComponent::StaticClass(), TEXT("OnComponentHit")));
    });
    if (!TestTrue(TEXT("Blueprint with the event compiles"), Compiles(Blueprint))) return false;
    const FString Asset = Blueprint->GetPathName();
    const FString Removal = UTurboMCPPreviewToolset::PreviewTurboMCPVariableRemove(Asset, TEXT("Hit"));
    TestTrue(TEXT("Removal names the event: ") + Removal, Removal.StartsWith(TEXT("error:")) && Removal.Contains(Event->GetName()));
    const FString Rename = UTurboMCPPreviewToolset::PreviewTurboMCPVariableRename(Asset, TEXT("Hit"), TEXT("Impact"));
    TestTrue(TEXT("Rename names the event: ") + Rename, Rename.StartsWith(TEXT("error:")) && Rename.Contains(Event->GetName()));
    TestTrue(TEXT("A variable without an event is accepted"), UTurboMCPPreviewToolset::PreviewTurboMCPVariableRemove(Asset, TEXT("Free")).StartsWith(TEXT("preview:")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMemberNodeDataTest, "TurboMCP.Members.RemovedNodeData",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPMemberNodeDataTest::RunTest(const FString&)
{
    using namespace TurboMCPMemberReview;
    FFixture Fixture;
    UBlueprint* Blueprint = Fixture.Make(TEXT("BP_NodeData"));
    if (!TestNotNull(TEXT("Blueprint"), Blueprint) || !GEditor) return false;
    UEdGraph* Graph = Blueprint->UbergraphPages[0];
    UTimelineTemplate* Template = FBlueprintEditorUtils::AddNewTimeline(Blueprint, TEXT("Fade"));
    UK2Node_Timeline* Timeline = AddNode<UK2Node_Timeline>(Graph, [&](UK2Node_Timeline& Node) { Node.TimelineName = TEXT("Fade"); Node.TimelineGuid = Template->TimelineGuid; });
    UK2Node_Composite* Collapsed = NewObject<UK2Node_Composite>(Graph, NAME_None, RF_Transactional);
    Graph->AddNode(Collapsed, false, false); Collapsed->CreateNewGuid(); Collapsed->PostPlacedNewNode(); Collapsed->AllocateDefaultPins();
    UK2Node_CustomEvent* Event = AddNode<UK2Node_CustomEvent>(Graph, [](UK2Node_CustomEvent& Node) { Node.CustomFunctionName = TEXT("Ping"); });
    if (!TestTrue(TEXT("Blueprint compiles"), Compiles(Blueprint))) return false;
    if (!TestEqual(TEXT("One timeline"), Blueprint->Timelines.Num(), 1) || !TestEqual(TEXT("One inner graph"), Graph->SubGraphs.Num(), 1)) return false;
    const FString Nodes = FString::Printf(TEXT("[\"%s\",\"%s\",\"%s\"]"), *Timeline->GetPathName(), *Collapsed->GetPathName(), *Event->GetPathName());
    const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPGraphRemove(Blueprint->GetPathName(), Graph->GetName(), Nodes, TEXT("[]"));
    AddInfo(Preview);
    TestTrue(TEXT("The preview keeps the timeline"), Blueprint->Timelines.Num() == 1 && Template->GetOuter() == Blueprint->GeneratedClass);
    TestTrue(TEXT("The preview keeps the inner graph"), Graph->SubGraphs.Num() == 1 && Collapsed->BoundGraph);
    const FString Edit = UTurboMCPEditToolset::EditTurboMCPGraphRemove(Blueprint->GetPathName(), Graph->GetName(), Nodes, TEXT("[]"));
    AddInfo(Edit);
    TestTrue(TEXT("Nodes removed"), Edit.StartsWith(TEXT("changed")));
    TestEqual(TEXT("The timeline template is removed"), Blueprint->Timelines.Num(), 0);
    TestEqual(TEXT("The inner graph is removed"), Graph->SubGraphs.Num(), 0);
    TestNull(TEXT("The skeleton has no event"), Blueprint->SkeletonGeneratedClass->FindFunctionByName(TEXT("Ping")));
    TestTrue(TEXT("Blueprint compiles after the removal"), Compiles(Blueprint));
    TestTrue(TEXT("One undo"), GEditor->UndoTransaction());
    TestEqual(TEXT("Undo restores the timeline"), Blueprint->Timelines.Num(), 1);
    TestEqual(TEXT("Undo restores the inner graph"), Graph->SubGraphs.Num(), 1);
    TestTrue(TEXT("Undo restores the nodes"), Graph->Nodes.Contains(Timeline) && Graph->Nodes.Contains(Collapsed) && Graph->Nodes.Contains(Event));
    TestTrue(TEXT("Blueprint compiles after the undo"), Compiles(Blueprint));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMemberGuardsTest, "TurboMCP.Members.Guards",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPMemberGuardsTest::RunTest(const FString&)
{
    using namespace TurboMCPMemberReview;
    FFixture Fixture;
    UBlueprint* Blueprint = Fixture.Make(TEXT("BP_Guards"));
    if (!TestNotNull(TEXT("Blueprint"), Blueprint)) return false;
    const FString Asset = Blueprint->GetPathName();
    FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("Score"), Type(UEdGraphSchema_K2::PC_Int));
    UEdGraph* Function = UBlueprintEditorLibrary::AddFunctionGraph(Blueprint, TEXT("Collapsed"));
    if (!TestNotNull(TEXT("Function"), Function) || !TestTrue(TEXT("Blueprint compiles"), Compiles(Blueprint))) return false;

    // The name of a variable or a graph is not free for an event or a function.
    for (const TCHAR* Name : {TEXT("Score"), TEXT("EventGraph")})
    {
        const FString Event = UTurboMCPPreviewToolset::PreviewTurboMCPCustomEventAdd(Asset, TEXT("EventGraph"), Name, FString());
        TestTrue(FString::Printf(TEXT("Event name %s is refused: %s"), Name, *Event), Event.StartsWith(TEXT("unchanged:")) && Event.Contains(TEXT("already the name")));
        TestTrue(FString::Printf(TEXT("Function name %s is refused"), Name), UTurboMCPEditToolset::EditTurboMCPFunctionAdd(Asset, Name).Contains(TEXT("already the name")));
    }
    const FString Free = UTurboMCPPreviewToolset::PreviewTurboMCPCustomEventAdd(Asset, TEXT("EventGraph"), TEXT("Scored"), FString());
    TestTrue(TEXT("A free event name is accepted: ") + Free, Free.StartsWith(TEXT("preview:")));

    // A member write inside a collapsed graph blocks the const flag.
    UK2Node_Composite* Collapsed = NewObject<UK2Node_Composite>(Function, NAME_None, RF_Transactional);
    Function->AddNode(Collapsed, false, false); Collapsed->CreateNewGuid(); Collapsed->PostPlacedNewNode(); Collapsed->AllocateDefaultPins();
    UK2Node_VariableSet* Write = AddNode<UK2Node_VariableSet>(Collapsed->BoundGraph, [](UK2Node_VariableSet& Node) { Node.VariableReference.SetSelfMember(TEXT("Score")); });
    TestTrue(TEXT("Blueprint with the collapsed graph compiles"), Compiles(Blueprint));
    const FString Const = UTurboMCPPreviewToolset::PreviewTurboMCPFunctionFlags(Asset, TEXT("Collapsed"), TEXT("keep"), TEXT("true"));
    TestTrue(TEXT("Collapsed member write is found: ") + Const, Const.Contains(TEXT("writes a member of this receiver")));
    Write->DestroyNode();
    TestTrue(TEXT("Without the write the flag is accepted"), UTurboMCPPreviewToolset::PreviewTurboMCPFunctionFlags(Asset, TEXT("Collapsed"), TEXT("keep"), TEXT("true")).StartsWith(TEXT("preview:")));

    {
        FScopedTransaction Transaction(NSLOCTEXT("TurboMCPTest", "OverrideGuard", "Override guard"));
        const FString Guarded = UTurboMCPEditToolset::EditTurboMCPOverrideAdd(Asset, TEXT("ReceiveDestroyed"));
        TestTrue(TEXT("Override add is refused inside a transaction: ") + Guarded, Guarded.StartsWith(TEXT("unchanged:")) && Guarded.Contains(TEXT("active transactions")));
        Transaction.Cancel();
    }

    // An enum value has one byte.
    FString Values;
    for (int32 Index = 0; Index < 255; ++Index) Values += FString::Printf(TEXT("V%d,"), Index);
    const FString EnumPath = TEXT("/Game/Tests/E_Member_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    TestTrue(TEXT("255 enum values are refused"), UTurboMCPPreviewToolset::PreviewTurboMCPEnumAdd(EnumPath, Values).Contains(TEXT("at most 254")));
    TestTrue(TEXT("Enum created"), UTurboMCPEditToolset::EditTurboMCPEnumAdd(EnumPath, TEXT("Red,Green=Dark Green")).StartsWith(TEXT("changed:")));
    UPackage* EnumPackage = FindPackage(nullptr, *EnumPath);
    const UUserDefinedEnum* Enum = FindObject<UUserDefinedEnum>(EnumPackage, *FPackageName::GetShortName(EnumPath));
    if (TestNotNull(TEXT("Enum exists"), Enum))
    {
        TestTrue(TEXT("A new enum supports undo"), Enum->HasAnyFlags(RF_Transactional));
        TestEqual(TEXT("Two values and the _MAX value"), Enum->NumEnums(), 3);
        TestEqual(TEXT("Display name"), Enum->GetDisplayNameTextByIndex(1).ToString(), FString(TEXT("Dark Green")));
        EnumPackage->SetDirtyFlag(false);
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMemberTransferTest, "TurboMCP.Members.TransferEvents",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPMemberTransferTest::RunTest(const FString&)
{
    using namespace TurboMCPMemberReview;
    FFixture Fixture;
    UBlueprint* Source = Fixture.Make(TEXT("BP_TransferSource"));
    UBlueprint* Target = Fixture.Make(TEXT("BP_TransferTarget"));
    if (!TestNotNull(TEXT("Source"), Source) || !TestNotNull(TEXT("Target"), Target)) return false;
    auto AddVariables = [](UBlueprint* Blueprint)
    {
        for (const TCHAR* Name : {TEXT("Left"), TEXT("Right")})
            FBlueprintEditorUtils::AddMemberVariable(Blueprint, Name, Type(UEdGraphSchema_K2::PC_Object, UPrimitiveComponent::StaticClass()));
        return Compiles(Blueprint);
    };
    auto AddPage = [&](const TCHAR* Name)
    {
        UEdGraph* Page = FBlueprintEditorUtils::CreateNewGraph(Source, Name, UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
        FBlueprintEditorUtils::AddUbergraphPage(Source, Page);
        return Page;
    };
    auto AddBound = [](UBlueprint* Blueprint, UEdGraph* Graph, const TCHAR* Component)
    {
        return AddNode<UK2Node_ComponentBoundEvent>(Graph, [&](UK2Node_ComponentBoundEvent& Node)
        {
            Node.InitializeComponentBoundEventParams(FindFProperty<FObjectProperty>(Blueprint->SkeletonGeneratedClass, Component),
                FindFProperty<FMulticastDelegateProperty>(UPrimitiveComponent::StaticClass(), TEXT("OnComponentHit")));
        });
    };
    auto AddTick = [](UEdGraph* Graph)
    {
        AddNode<UK2Node_Event>(Graph, [](UK2Node_Event& Node) { Node.EventReference.SetExternalMember(TEXT("ReceiveTick"), AActor::StaticClass()); Node.bOverrideFunction = true; });
    };
    auto Preview = [&](const TCHAR* Page, const TCHAR* TargetPage)
    {
        const FString Result = UTurboMCPPreviewToolset::PreviewTurboMCPGraphTransfer(Source->GetPathName(), Page, Target->GetPathName(), TargetPage);
        AddInfo(Result);
        return Result;
    };
    if (!TestTrue(TEXT("Source variables"), AddVariables(Source))) return false;
    AddTick(AddPage(TEXT("TickPage")));
    AddBound(Source, AddPage(TEXT("BoundPage")), TEXT("Left"));
    AddNode<UK2Node_CreateDelegate>(AddPage(TEXT("DelegatePage")), [](UK2Node_CreateDelegate& Node) { Node.SetFunction(TEXT("OnlyInSource")); });

    // The placeholder events of a new Blueprint are disabled, so they do not block a transfer to a new page.
    TestTrue(TEXT("A disabled target event is no duplicate"), Preview(TEXT("TickPage"), TEXT("NewTick")).StartsWith(TEXT("preview:")));
    UEdGraph* TargetEvents = Target->UbergraphPages[0];
    AddTick(TargetEvents);
    TestTrue(TEXT("A duplicate event on a new page is refused"), Preview(TEXT("TickPage"), TEXT("NewTick")).Contains(TEXT("matching event entry point")));

    TestTrue(TEXT("A missing bound component is listed"), Preview(TEXT("BoundPage"), TEXT("NewBound")).Contains(TEXT("bound event: Left")));
    if (!TestTrue(TEXT("Target variables"), AddVariables(Target))) return false;
    AddBound(Target, TargetEvents, TEXT("Right"));
    TestTrue(TEXT("The same delegate on another component is accepted"), Preview(TEXT("BoundPage"), TEXT("EventGraph")).StartsWith(TEXT("preview:")));
    AddBound(Target, TargetEvents, TEXT("Left"));
    TestTrue(TEXT("The same component and delegate are refused"), Preview(TEXT("BoundPage"), TEXT("EventGraph")).Contains(TEXT("matching event entry point")));
    TestTrue(TEXT("A missing delegate function is listed"), Preview(TEXT("DelegatePage"), TEXT("NewDelegate")).Contains(TEXT("delegate function: OnlyInSource")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMemberReparentTest, "TurboMCP.Members.ReparentComponent",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPMemberReparentTest::RunTest(const FString&)
{
    using namespace TurboMCPMemberReview;
    FFixture Fixture;
    UBlueprint* Child = Fixture.Make(TEXT("BP_ReparentChild"));
    UBlueprint* Free = Fixture.Make(TEXT("BP_ReparentFree"));
    UBlueprint* Taken = Fixture.Make(TEXT("BP_ReparentTaken"));
    if (!TestNotNull(TEXT("Child"), Child) || !TestNotNull(TEXT("Free"), Free) || !TestNotNull(TEXT("Taken"), Taken)) return false;
    Child->SimpleConstructionScript->AddNode(Child->SimpleConstructionScript->CreateNode(USceneComponent::StaticClass(), TEXT("Muzzle")));
    FBlueprintEditorUtils::AddMemberVariable(Taken, TEXT("Muzzle"), Type(UEdGraphSchema_K2::PC_Int));
    if (!TestTrue(TEXT("Blueprints compile"), Compiles(Child) && Compiles(Free) && Compiles(Taken))) return false;
    auto Preview = [&](UBlueprint* Parent) { return UTurboMCPPreviewToolset::PreviewTurboMCPBlueprintReparent(Child->GetPathName(), Parent->GeneratedClass->GetPathName()); };
    const FString Refused = Preview(Taken);
    TestTrue(TEXT("A component name of the new parent is refused: ") + Refused, Refused.Contains(TEXT("Owned component conflicts")) && Refused.Contains(TEXT("Muzzle")));
    const FString Accepted = Preview(Free);
    TestTrue(TEXT("Another parent is accepted: ") + Accepted, Accepted.Contains(TEXT("preview: reparent")));
    return true;
}
#endif
