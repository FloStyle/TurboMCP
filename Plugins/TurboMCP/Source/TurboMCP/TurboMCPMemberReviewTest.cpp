// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "TurboMCPAssetResolver.h"
#include "TurboMCPNameLength.h"
#include "TurboMCPToolsetsInternal.h"
#include "TurboMCPTypeParser.h"
#include "JsonObjectConverter.h"
#include "BlueprintEditorLibrary.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "K2Node_CallFunction.h"
#include "K2Node_VariableSet.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

namespace TurboMCPMemberReview
{
// Unsaved Blueprints of one test. The end of the test makes their packages clean and removes them from later scans.
struct FFixture
{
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
        TEXT("Offset: vector default=(X=100), Turn: rotator default=(Pitch=90), Tint: linearcolor default=(R=1,G=0.5,B=0,A=0.25), Count: int default=010, Kind: name default=Plain"));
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
        TestEqual(Blueprint->GetName() + TEXT(" vector"), Value(TEXT("Offset"), FVector::ZeroVector), FVector(100, 0, 0));
        TestEqual(Blueprint->GetName() + TEXT(" rotator"), Value(TEXT("Turn"), FRotator::ZeroRotator), FRotator(90, 0, 0));
        TestEqual(Blueprint->GetName() + TEXT(" color"), Value(TEXT("Tint"), FLinearColor::Transparent), FLinearColor(1, 0.5f, 0, 0.25f));
        TestEqual(Blueprint->GetName() + TEXT(" decimal integer"), Value(TEXT("Count"), int32(0)), 10);
        TestEqual(Blueprint->GetName() + TEXT(" name"), Value(TEXT("Kind"), FName()), FName(TEXT("Plain")));
    }
    for (const TCHAR* Bad : {TEXT("Bad: vector default=(X=abc)"), TEXT("Bad: object</Script/Engine.StaticMesh> default=/Game/Typo.Typo"), TEXT("Bad: vector default=(X=0.0000001)")})
        TestTrue(FString::Printf(TEXT("Refused: %s"), Bad), UTurboMCPPreviewToolset::PreviewTurboMCPVarsAdd(Source->GetPathName(), Bad).StartsWith(TEXT("error:")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMemberNameLengthTest, "TurboMCP.Members.NameLength",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPMemberNameLengthTest::RunTest(const FString&)
{
    const FString Long = FString::ChrN(1100, TEXT('a'));
    FString Error;
    int32 Names = 0;
    TSet<FString> Text;
    for (const TSubclassOf<UToolsetDefinition>& Toolset : TurboMCPToolsets::GetToolsetClasses())
        for (TFieldIterator<UFunction> Function(Toolset.Get(), EFieldIteratorFlags::ExcludeSuper); Function; ++Function)
        {
            if (!Function->HasMetaData(TEXT("AICallable"))) continue;
            for (TFieldIterator<FProperty> It(*Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
            {
                if (It->HasAnyPropertyFlags(CPF_ReturnParm)) continue;
                const bool bArray = CastField<FArrayProperty>(*It) != nullptr;
                if (!bArray && !CastField<FStrProperty>(*It)) continue;
                auto Check = [&](const FString& Value)
                {
                    return TurboMCPNameLength::CheckArguments(**Function, FString::Printf(TEXT("{\"%s\":%s\"%s\"%s}"),
                        *FJsonObjectConverter::StandardizeCase(It->GetName()), bArray ? TEXT("[") : TEXT(""), *Value, bArray ? TEXT("]") : TEXT("")), Error);
                };
                if (Check(Long)) Text.Add(It->GetName()); else ++Names;
            }
        }
    AddInfo(FString::Printf(TEXT("name arguments checked: %d; free text: %s"), Names, *FString::Join(Text.Array(), TEXT(", "))));
    TestTrue(TEXT("Most arguments are names"), Names > 300);
    for (const TCHAR* Name : {TEXT("Asset"), TEXT("Function"), TEXT("NewName"), TEXT("Name"), TEXT("PackagePath"), TEXT("ClassPath"), TEXT("Widget"), TEXT("GraphName"), TEXT("Type"), TEXT("NodeIds"), TEXT("Property")})
        TestFalse(FString::Printf(TEXT("%s has a limit"), Name), Text.Contains(Name));

    // A list can be longer than one name, and free text has no limit.
    const UFunction* Rename = UTurboMCPPreviewToolset::StaticClass()->FindFunctionByName(TEXT("PreviewTurboMCPLocalVars"));
    const UFunction* Append = UTurboMCPPreviewToolset::StaticClass()->FindFunctionByName(TEXT("PreviewTurboMCPGraphAppend"));
    if (!TestNotNull(TEXT("List tool"), Rename) || !TestNotNull(TEXT("Text tool"), Append)) return false;
    FString List;
    for (int32 Index = 0; Index < 300; ++Index) List += FString::Printf(TEXT("Name%d,"), Index);
    TestTrue(TEXT("A long list is accepted"), TurboMCPNameLength::CheckArguments(*Rename, FString::Printf(TEXT("{\"names\":\"%s\"}"), *List), Error));
    TestFalse(TEXT("A long name in a list is refused"), TurboMCPNameLength::CheckArguments(*Rename, FString::Printf(TEXT("{\"names\":\"A,%s\"}"), *Long), Error));
    TestTrue(TEXT("Long text is accepted"), TurboMCPNameLength::CheckArguments(*Append, FString::Printf(TEXT("{\"text\":\"%s\"}"), *Long), Error));

    // The shared readers of names inside free text.
    FTurboMCPAssetResolver::FResolved Resolved;
    TestTrue(TEXT("Resolver refuses a long path"), FTurboMCPAssetResolver::Resolve(TEXT("/Game/") + Long, Resolved).Contains(TEXT("too long")));
    FEdGraphPinType PinType;
    TestFalse(TEXT("Type parser refuses a long type"), FTurboMCPTypeParser::Resolve(TEXT("/Script/") + Long, PinType, Error));
    FString Default = Long;
    TestFalse(TEXT("A long name default is refused"), FTurboMCPTypeParser::NormalizeDefault(TurboMCPMemberReview::Type(UEdGraphSchema_K2::PC_Name), Default).IsEmpty());
    TestTrue(TEXT("A long string default is accepted"), FTurboMCPTypeParser::NormalizeDefault(TurboMCPMemberReview::Type(UEdGraphSchema_K2::PC_String), Default).IsEmpty());
    TestTrue(TEXT("A long enumerator is refused"), UTurboMCPPreviewToolset::PreviewTurboMCPEnumAdd(TEXT("/Game/Tests/E_Long"), Long).StartsWith(TEXT("error:")));
    return true;
}
#endif
