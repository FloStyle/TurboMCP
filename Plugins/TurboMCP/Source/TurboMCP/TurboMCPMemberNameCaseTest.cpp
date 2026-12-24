// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "K2Node_FunctionEntry.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/Package.h"

// Issue #64, item 3: member and local names ignore letter case. Two declarations that differ only in
// letter case are refused with a hint that names both.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPNodeIdMemberNameCaseTest, "TurboMCP.NodeId.MemberNameCase",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPNodeIdMemberNameCaseTest::RunTest(const FString& Parameters)
{
    UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/MemberNameCase_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    ON_SCOPE_EXIT { Package->SetDirtyFlag(false); };
    UBlueprint* BP = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, TEXT("BP_MemberNameCase"),
        BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
    if (!TestNotNull(TEXT("Fixture Blueprint"), BP)) return false;
    FEdGraphPinType Type;
    Type.PinCategory = UEdGraphSchema_K2::PC_Int;
    FBlueprintEditorUtils::AddMemberVariable(BP, TEXT("Health"), Type, TEXT("5"));
    UEdGraph* Function = FBlueprintEditorUtils::CreateNewGraph(BP, TEXT("CaseFunction"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
    FBlueprintEditorUtils::AddFunctionGraph<UClass>(BP, Function, /*bIsUserCreated=*/true, nullptr);
    TArray<UK2Node_FunctionEntry*> Entries;
    Function->GetNodesOfClass(Entries);
    if (!TestEqual(TEXT("Function entry"), Entries.Num(), 1)) return false;
    FBPVariableDescription Local;
    Local.VarName = TEXT("Count");
    Local.VarGuid = FGuid::NewGuid();
    Local.VarType = Type;
    Entries[0]->LocalVariables.Add(Local);
    FKismetEditorUtilities::CompileBlueprint(BP);
    const FString Asset = BP->GetPathName();
    const FString FunctionName = Function->GetName();

    // Another letter case finds the one declaration, so the tool gives its normal preview.
    auto ExpectFound = [&](const TCHAR* Tool, const FString& Result, const TCHAR* Start)
    {
        AddInfo(FString::Printf(TEXT("%s: %s"), Tool, *Result.Left(400)));
        TestTrue(FString::Printf(TEXT("%s finds a name in another letter case"), Tool), Result.StartsWith(Start));
    };
    ExpectFound(TEXT("PreviewTurboMCPVariableRemove"), UTurboMCPPreviewToolset::PreviewTurboMCPVariableRemove(Asset, TEXT("health")), TEXT("preview: Remove one unused owned variable"));
    TestTrue(TEXT("Variable remove previews the member"), UTurboMCPPreviewToolset::PreviewTurboMCPVariableRemove(Asset, TEXT("HEALTH")).StartsWith(TEXT("preview:")));
    ExpectFound(TEXT("PreviewTurboMCPVariableRename"), UTurboMCPPreviewToolset::PreviewTurboMCPVariableRename(Asset, TEXT("hEALTH"), TEXT("Vitality")), TEXT("preview: Rename one owned member"));
    ExpectFound(TEXT("PreviewTurboMCPVariableFlags"), UTurboMCPPreviewToolset::PreviewTurboMCPVariableFlags(Asset, TEXT("health"), TEXT("true"), TEXT(""), TEXT("")),
        TEXT("unchanged\npreview: declaration flag changes"));
    ExpectFound(TEXT("PreviewTurboMCPLocalVariableRemove"), UTurboMCPPreviewToolset::PreviewTurboMCPLocalVariableRemove(Asset, FunctionName, TEXT("count")), TEXT("preview: Remove one unused local declaration"));
    ExpectFound(TEXT("PreviewTurboMCPLocalVariableRename"), UTurboMCPPreviewToolset::PreviewTurboMCPLocalVariableRename(Asset, FunctionName, TEXT("COUNT"), TEXT("Total")), TEXT("preview: Rename local "));

    // Two declarations that differ only in letter case: every tool refuses and names both spellings.
    FBPVariableDescription Twin = BP->NewVariables[0];
    Twin.VarName = FName(TEXT("health"), FNAME_Add);
    Twin.VarGuid = FGuid::NewGuid();
    BP->NewVariables.Add(Twin);
    FBPVariableDescription LocalTwin = Local;
    LocalTwin.VarName = FName(TEXT("count"), FNAME_Add);
    LocalTwin.VarGuid = FGuid::NewGuid();
    Entries[0]->LocalVariables.Add(LocalTwin);
    ON_SCOPE_EXIT { BP->NewVariables.Pop(); Entries[0]->LocalVariables.Pop(); };
    auto ExpectHint = [&](const TCHAR* Tool, const FString& Result, const TCHAR* Name)
    {
        AddInfo(FString::Printf(TEXT("%s: %s"), Tool, *Result.Left(400)));
        TestTrue(FString::Printf(TEXT("%s refuses names that differ only in letter case"), Tool),
            Result.Contains(TEXT("differ only in letter case")) && Result.Contains(Name));
    };
    ExpectHint(TEXT("PreviewTurboMCPVariableRemove"), UTurboMCPPreviewToolset::PreviewTurboMCPVariableRemove(Asset, TEXT("Health")), TEXT("Health, health"));
    ExpectHint(TEXT("PreviewTurboMCPVariableRename"), UTurboMCPPreviewToolset::PreviewTurboMCPVariableRename(Asset, TEXT("Health"), TEXT("Vitality")), TEXT("Health, health"));
    ExpectHint(TEXT("PreviewTurboMCPVariableFlags"), UTurboMCPPreviewToolset::PreviewTurboMCPVariableFlags(Asset, TEXT("health"), TEXT("true"), TEXT(""), TEXT("")), TEXT("Health, health"));
    ExpectHint(TEXT("PreviewTurboMCPLocalVariableRemove"), UTurboMCPPreviewToolset::PreviewTurboMCPLocalVariableRemove(Asset, FunctionName, TEXT("Count")), TEXT("Count, count"));
    ExpectHint(TEXT("PreviewTurboMCPLocalVariableRename"), UTurboMCPPreviewToolset::PreviewTurboMCPLocalVariableRename(Asset, FunctionName, TEXT("count"), TEXT("Total")), TEXT("Count, count"));
    return !HasAnyErrors();
}
#endif
