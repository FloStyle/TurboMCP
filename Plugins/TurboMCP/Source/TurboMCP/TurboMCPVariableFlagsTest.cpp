// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Misc/Guid.h"
#include "TurboMCPVarsAdd.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "Kismet2/CompilerResultsLog.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPVariableFlagsTest,
    "TurboMCP.Variables.PrivateFlags",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPVariableFlagsTest::RunTest(const FString& Parameters)
{
    const FString Leaf = TEXT("BP_VariableFlags_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    UPackage* Package = CreatePackage(*(TEXT("/Temp/TurboMCP/") + Leaf));
    Package->SetFlags(RF_Transient);
    UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
        AActor::StaticClass(), Package, FName(*Leaf), BPTYPE_Normal,
        UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("VariableFlagsTest"));
    ON_SCOPE_EXIT
    {
        if (Blueprint)
        {
            if (Blueprint->GeneratedClass) Blueprint->GeneratedClass->MarkAsGarbage();
            if (Blueprint->SkeletonGeneratedClass) Blueprint->SkeletonGeneratedClass->MarkAsGarbage();
            Blueprint->ClearFlags(RF_Standalone);
            Blueprint->MarkAsGarbage();
        }
        Package->SetDirtyFlag(false);
        Package->MarkAsGarbage();
    };
    if (!TestNotNull(TEXT("Disposable Blueprint"), Blueprint)) return false;
    Blueprint->SetFlags(RF_Transient);
    FTurboMCPVarsAdd::FPlan Plan;
    FString Error;
    if (!TestTrue(TEXT("Production plan accepts private and public variables"),
        FTurboMCPVarsAdd::Plan(Blueprint->GetPathName(),
            TEXT("PrivateProbe: int private=true instanceEditable=true tooltip=PrivateCounter, PublicProbe: int private=false instanceEditable=true"),
            Plan, Error))) { AddError(Error); return false; }
    FTurboMCPVarsAdd::FPlan ReusedPlan;
    TestTrue(TEXT("First reusable plan"), FTurboMCPVarsAdd::Plan(Blueprint->GetPathName(), TEXT("OldProbe: int"), ReusedPlan, Error));
    TestTrue(TEXT("Second reusable plan"), FTurboMCPVarsAdd::Plan(Blueprint->GetPathName(), TEXT("NewProbe: bool"), ReusedPlan, Error));
    TestEqual(TEXT("Replanning replaces previous declarations"), ReusedPlan.Variables.Num(), 1);
    if (ReusedPlan.Variables.Num() == 1) TestEqual(TEXT("Only new declaration remains"), ReusedPlan.Variables[0].Name, FString(TEXT("NewProbe")));
    TestFalse(TEXT("Empty request refuses"), FTurboMCPVarsAdd::Plan(Blueprint->GetPathName(), TEXT(""), ReusedPlan, Error));
    TestEqual(TEXT("Refused empty request retains no old declarations"), ReusedPlan.Variables.Num(), 0);
    for (const TCHAR* Declaration : {TEXT("Bad: int default=banana"), TEXT("Bad: bool default=banana"), TEXT("Bad: int default=12garbage"), TEXT("Bad: int default=2147483648"), TEXT("Bad: byte default=256"), TEXT("Bad: int64 default=999999999999999999999999999")})
    {
        TestFalse(FString(TEXT("Invalid default refuses: ")) + Declaration,
            FTurboMCPVarsAdd::Plan(Blueprint->GetPathName(), Declaration, ReusedPlan, Error));
    }
    for (const TCHAR* Declaration : {TEXT("Good: int default=12"), TEXT("Good: float default=1.25"), TEXT("Good: double default=-0.5"), TEXT("Good: int default=-2147483648"), TEXT("Good: Vector default=(X=1,Y=2,Z=3)"), TEXT("Good: Array<int> default=(1,2,3)"), TEXT("Good: Set<int> default=(1,2)"), TEXT("Good: Map<int,int> default=((1,2),(3,4))"), TEXT("Good: Map<int,double> default=((1,2.5))")})
    {
        TestTrue(FString(TEXT("Valid default accepts: ")) + Declaration,
            FTurboMCPVarsAdd::Plan(Blueprint->GetPathName(), Declaration, ReusedPlan, Error));
    }
    const FString Result = FTurboMCPVarsAdd::Apply(Plan);
    TestTrue(TEXT("Fresh creation reports two variables"), Result.StartsWith(TEXT("changed: added 2 variable(s)")));
    FString Tooltip;
    TestTrue(TEXT("Tooltip metadata exists"), FBlueprintEditorUtils::GetBlueprintVariableMetaData(Blueprint, TEXT("PrivateProbe"), nullptr, TEXT("tooltip"), Tooltip));
    TestEqual(TEXT("Tooltip does not acquire literal quotation marks"), Tooltip, FString(TEXT("PrivateCounter")));
    FString PrivateValue;
    TestTrue(TEXT("Private metadata exists on Blueprint description"),
        FBlueprintEditorUtils::GetBlueprintVariableMetaData(Blueprint, TEXT("PrivateProbe"), nullptr,
            FBlueprintMetadata::MD_Private, PrivateValue));
    TestEqual(TEXT("Private metadata value"), PrivateValue, FString(TEXT("true")));
    FString PublicValue;
    TestFalse(TEXT("Public variable has no private metadata"),
        FBlueprintEditorUtils::GetBlueprintVariableMetaData(Blueprint, TEXT("PublicProbe"), nullptr,
            FBlueprintMetadata::MD_Private, PublicValue));
    for (const TCHAR* Name : {TEXT("PrivateProbe"), TEXT("PublicProbe")})
    {
        FProperty* Property = FindFProperty<FProperty>(Blueprint->SkeletonGeneratedClass, Name);
        if (!TestNotNull(FString::Printf(TEXT("Skeleton property %s"), Name), Property)) continue;
        TestEqual(FString::Printf(TEXT("Private access %s"), Name),
            Property->GetBoolMetaData(FBlueprintMetadata::MD_Private), FString(Name) == TEXT("PrivateProbe"));
        TestFalse(FString::Printf(TEXT("Private option does not force EditConst: %s"), Name),
            Property->HasAnyPropertyFlags(CPF_EditConst));
        TestFalse(FString::Printf(TEXT("Instance editability remains enabled: %s"), Name),
            Property->HasAnyPropertyFlags(CPF_DisableEditOnInstance));
    }

    // F03: another Blueprint that reads the private variable fails to compile. The same read of the public one compiles.
    FKismetEditorUtilities::CompileBlueprint(Blueprint);
    for (const TCHAR* Name : {TEXT("PublicProbe"), TEXT("PrivateProbe")})
    {
        const FString ReaderLeaf = TEXT("BP_VariableReader_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
        UPackage* ReaderPackage = CreatePackage(*(TEXT("/Temp/TurboMCP/") + ReaderLeaf));
        ReaderPackage->SetFlags(RF_Transient);
        UBlueprint* Reader = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), ReaderPackage, FName(*ReaderLeaf), BPTYPE_Normal,
            UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass(), TEXT("VariableFlagsTest"));
        if (!TestNotNull(TEXT("External Blueprint"), Reader)) return false;
        ON_SCOPE_EXIT
        {
            Reader->ClearFlags(RF_Standalone | RF_Public);
            Reader->MarkAsGarbage();
            ReaderPackage->SetDirtyFlag(false);
            ReaderPackage->MarkAsGarbage();
        };
        FEdGraphPinType Integer, Object;
        Integer.PinCategory = UEdGraphSchema_K2::PC_Int;
        Object.PinCategory = UEdGraphSchema_K2::PC_Object;
        Object.PinSubCategoryObject = Blueprint->GeneratedClass;
        TestTrue(TEXT("External target variable"), FBlueprintEditorUtils::AddMemberVariable(Reader, TEXT("Other"), Object)
            && FBlueprintEditorUtils::AddMemberVariable(Reader, TEXT("Copy"), Integer));
        UEdGraph* Graph = FBlueprintEditorUtils::CreateNewGraph(Reader, TEXT("ReadOther"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
        FBlueprintEditorUtils::AddFunctionGraph<UClass>(Reader, Graph, true, nullptr);
        auto Place = [Graph](UK2Node* Node)
        {
            Graph->AddNode(Node, false, false);
            Node->CreateNewGuid();
            Node->PostPlacedNewNode();
            Node->AllocateDefaultPins();
        };
        UK2Node_VariableGet* Other = NewObject<UK2Node_VariableGet>(Graph);
        Other->VariableReference.SetSelfMember(TEXT("Other"));
        Place(Other);
        UK2Node_VariableGet* Read = NewObject<UK2Node_VariableGet>(Graph);
        Read->VariableReference.SetExternalMember(Name, Blueprint->GeneratedClass);
        Place(Read);
        UK2Node_VariableSet* Copy = NewObject<UK2Node_VariableSet>(Graph);
        Copy->VariableReference.SetSelfMember(TEXT("Copy"));
        Place(Copy);
        const UEdGraphSchema* Schema = Graph->GetSchema();
        TestTrue(TEXT("External read is wired"),
            Schema->TryCreateConnection(Other->FindPinChecked(TEXT("Other")), Read->FindPinChecked(UEdGraphSchema_K2::PN_Self))
            && Schema->TryCreateConnection(Read->FindPinChecked(Name), Copy->FindPinChecked(TEXT("Copy")))
            && Schema->TryCreateConnection(Graph->Nodes[0]->FindPinChecked(UEdGraphSchema_K2::PN_Then), Copy->FindPinChecked(UEdGraphSchema_K2::PN_Execute)));
        FCompilerResultsLog Log;
        Log.bSilentMode = true;
        FKismetEditorUtilities::CompileBlueprint(Reader, EBlueprintCompileOptions::SkipGarbageCollection, &Log);
        const bool bPrivate = FString(Name) == TEXT("PrivateProbe");
        TestEqual(FString::Printf(TEXT("F03: external read of %s compiles"), Name), Reader->Status != BS_Error && Log.NumErrors == 0, !bPrivate);
        if (bPrivate)
            TestTrue(TEXT("F03: the compiler names the private access"), Log.Messages.ContainsByPredicate([](const TSharedRef<FTokenizedMessage>& Message)
                { return Message->ToText().ToString().Contains(TEXT("private")); }));
    }
    return !HasAnyErrors();
}
#endif
