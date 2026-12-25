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
#include "TurboMCPTestAssets.h"

// Member and local names ignore letter case. Two declarations that differ only in
// letter case are refused with a hint that names both.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPNodeIdMemberNameCaseTest, "TurboMCP.NodeId.MemberNameCase",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPNodeIdMemberNameCaseTest::RunTest(const FString& Parameters)
{
    const FTurboMCPTestAssets TestAssets;
    UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/MemberNameCase_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    UBlueprint* BP = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, TEXT("BP_MemberNameCase"),
        BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
    if (!TestNotNull(TEXT("Fixture Blueprint"), BP)) return false;
    FEdGraphPinType Type;
    Type.PinCategory = UEdGraphSchema_K2::PC_Int;
    FBlueprintEditorUtils::AddMemberVariable(BP, TEXT("Health"), Type, TEXT("5"));
    FBlueprintEditorUtils::AddMemberVariable(BP, TEXT("Stamina"), Type, TEXT("7"));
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
    FBPVariableDescription Extra = Local;
    Extra.VarName = TEXT("Extra");
    Extra.VarGuid = FGuid::NewGuid();
    Entries[0]->LocalVariables.Add(Extra);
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

    // A new name that differs only in letter case is not the present name. The rename tools refuse it with this reason.
    auto ExpectCaseOnly = [&](const TCHAR* Tool, const FString& Present, const FString& CaseOnly)
    {
        TestTrue(FString::Printf(TEXT("%s finds the present name: %s"), Tool, *Present), Present.StartsWith(TEXT("unchanged: The ")) && Present.Contains(TEXT("already has that name")));
        TestTrue(FString::Printf(TEXT("%s refuses a case-only rename: %s"), Tool, *CaseOnly), CaseOnly.StartsWith(TEXT("error: Case-only renames are not supported.")));
    };
    ExpectCaseOnly(TEXT("PreviewTurboMCPVariableRename"), UTurboMCPPreviewToolset::PreviewTurboMCPVariableRename(Asset, TEXT("Health"), TEXT("Health")),
        UTurboMCPPreviewToolset::PreviewTurboMCPVariableRename(Asset, TEXT("Health"), TEXT("HEALTH")));
    ExpectCaseOnly(TEXT("PreviewTurboMCPLocalVariableRename"), UTurboMCPPreviewToolset::PreviewTurboMCPLocalVariableRename(Asset, FunctionName, TEXT("count"), TEXT("Count")),
        UTurboMCPPreviewToolset::PreviewTurboMCPLocalVariableRename(Asset, FunctionName, TEXT("Count"), TEXT("COUNT")));
    ExpectCaseOnly(TEXT("PreviewTurboMCPFunctionRename"), UTurboMCPPreviewToolset::PreviewTurboMCPFunctionRename(Asset, FunctionName.ToLower(), FunctionName),
        UTurboMCPPreviewToolset::PreviewTurboMCPFunctionRename(Asset, FunctionName, FunctionName.ToUpper()));

    // A token holds the declared name, so the edit can use another letter case than the preview.
    auto TokenOf = [&](const FString& Preview)
    {
        FString Before, After, Token, Rest;
        TestTrue(TEXT("The preview gives a token"), Preview.Split(TEXT("confirm: "), &Before, &After));
        return After.Split(TEXT("\n"), &Token, &Rest) ? Token : After;
    };
    auto ExpectEdited = [&](const TCHAR* Tool, const FString& Result, const TCHAR* Declared)
    {
        AddInfo(FString::Printf(TEXT("%s: %s"), Tool, *Result.Left(400)));
        TestTrue(FString::Printf(TEXT("%s accepts the token and prints the declared name"), Tool),
            Result.StartsWith(TEXT("edited:")) && Result.Contains(Declared, ESearchCase::CaseSensitive));
    };
    const FString LowerFunction = FunctionName.ToLower();
    ExpectEdited(TEXT("EditTurboMCPLocalVariableRename"), UTurboMCPEditToolset::EditTurboMCPLocalVariableRename(Asset, LowerFunction, TEXT("extra"), TEXT("Total"),
        TokenOf(UTurboMCPPreviewToolset::PreviewTurboMCPLocalVariableRename(Asset, FunctionName, TEXT("EXTRA"), TEXT("Total")))), TEXT("CaseFunction.Extra to Total"));
    ExpectEdited(TEXT("EditTurboMCPLocalVariableRemove"), UTurboMCPEditToolset::EditTurboMCPLocalVariableRemove(Asset, LowerFunction, TEXT("total"),
        TokenOf(UTurboMCPPreviewToolset::PreviewTurboMCPLocalVariableRemove(Asset, FunctionName, TEXT("TOTAL")))), TEXT("CaseFunction.Total"));
    ExpectEdited(TEXT("EditTurboMCPVariableRemove"), UTurboMCPEditToolset::EditTurboMCPVariableRemove(Asset, TEXT("STAMINA"),
        TokenOf(UTurboMCPPreviewToolset::PreviewTurboMCPVariableRemove(Asset, TEXT("stamina")))), TEXT("Stamina"));

    // The token of one non-ASCII name is not valid for another one of the same length.
    const FString FirstName = FString::Printf(TEXT("%c%c"), TCHAR(0x00E9), TCHAR(0x00E0));
    const FString SecondName = FString::Printf(TEXT("%c%c"), TCHAR(0x00E8), TCHAR(0x00F9));
    auto ExpectStale = [&](const TCHAR* Tool, const FString& Result)
    { TestTrue(FString::Printf(TEXT("%s refuses the token of another non-ASCII name: %s"), Tool, *Result.Left(200)), Result.Contains(TEXT("Confirmation is missing or stale"))); };
    ExpectStale(TEXT("EditTurboMCPVariableRename"), UTurboMCPEditToolset::EditTurboMCPVariableRename(Asset, TEXT("Health"), SecondName,
        TokenOf(UTurboMCPPreviewToolset::PreviewTurboMCPVariableRename(Asset, TEXT("Health"), FirstName))));
    ExpectStale(TEXT("EditTurboMCPLocalVariableRename"), UTurboMCPEditToolset::EditTurboMCPLocalVariableRename(Asset, FunctionName, TEXT("Count"), SecondName,
        TokenOf(UTurboMCPPreviewToolset::PreviewTurboMCPLocalVariableRename(Asset, FunctionName, TEXT("Count"), FirstName))));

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
