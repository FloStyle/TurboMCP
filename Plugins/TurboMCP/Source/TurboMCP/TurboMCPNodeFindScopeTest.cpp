// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Dom/JsonObject.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "K2Node_CustomEvent.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Package.h"
#include "TurboMCPTestAssets.h"

// Field report 2026-12-19 item NF-18: the documented folder and project scopes,
// and a phrase that must match as written.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPNodeFindScopeTest, "TurboMCP.Read.NodeFindScopeAndPhrase",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPNodeFindScopeTest::RunTest(const FString& Parameters)
{
    const FTurboMCPTestAssets TestAssets;
    // The project scope search loads every Blueprint of the test project. Some shared fixtures are broken
    // on purpose, and their first load logs compile errors that do not belong to this test.
    AddExpectedErrorPlain(TEXT("[Compiler]"), EAutomationExpectedErrorFlags::Contains, -1);
    const FString Folder = TEXT("/Game/Tests/NodeFindScope_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    TArray<UPackage*> Packages;
    ON_SCOPE_EXIT { for (UPackage* Package : Packages) Package->SetDirtyFlag(false); };
    auto MakeBlueprint = [&](const TCHAR* Name, const TCHAR* EventName, const TCHAR* Comment) -> UBlueprint*
    {
        UPackage* Package = CreatePackage(*(Folder + TEXT("/") + Name));
        Packages.Add(Package);
        UBlueprint* BP = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, Name,
            BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
        if (!BP) return nullptr;
        FAssetRegistryModule::AssetCreated(BP);
        UEdGraph* Graph = FBlueprintEditorUtils::CreateNewGraph(BP, TEXT("ScopeGraph"), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
        BP->UbergraphPages.Add(Graph);
        UK2Node_CustomEvent* Event = NewObject<UK2Node_CustomEvent>(Graph);
        Event->CustomFunctionName = EventName;
        Event->NodeComment = Comment;
        Graph->AddNode(Event, false, false);
        Event->CreateNewGuid();
        Event->AllocateDefaultPins();
        return BP;
    };
    UBlueprint* Alpha = MakeBlueprint(TEXT("BP_ScopeAlpha"), TEXT("ScopeProbeAlpha"), TEXT("alpha print string probe"));
    UBlueprint* Beta = MakeBlueprint(TEXT("BP_ScopeBeta"), TEXT("ScopeProbeBeta"), TEXT("string then print probe"));
    if (!TestNotNull(TEXT("Alpha fixture"), Alpha) || !TestNotNull(TEXT("Beta fixture"), Beta)) return false;

    auto Search = [&](const FString& Asset, const FString& Words, const FString& Mode, const FString& Scope)
    {
        const FString Output = UTurboMCPReadToolset::ReadTurboMCPNodeFind(Asset, Words, TEXT(""), Mode, false,
            TEXT("any"), Scope, true, 40, TEXT("first"), false, TEXT("json"));
        TSharedPtr<FJsonObject> Parsed;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Output), Parsed) || !Parsed.IsValid())
        {
            AddError(TEXT("Node search did not return one JSON document: ") + Output);
            return TSharedPtr<FJsonObject>();
        }
        AddInfo(Output.Left(2048));
        return Parsed;
    };
    auto HitAssets = [](const TSharedPtr<FJsonObject>& Page)
    {
        TSet<FString> Assets;
        if (Page.IsValid() && Page->HasTypedField<EJson::Array>(TEXT("hits")))
            for (const TSharedPtr<FJsonValue>& Hit : Page->GetArrayField(TEXT("hits")))
                if (Hit->AsObject().IsValid()) Assets.Add(Hit->AsObject()->GetStringField(TEXT("asset")));
        return Assets;
    };

    // Default scope auto: a content folder path searches the folder, with or without a trailing slash.
    for (const FString& FolderForm : {Folder, Folder + TEXT("/")})
    {
        const TSharedPtr<FJsonObject> Page = Search(FolderForm, TEXT("ScopeProbe"), TEXT("all"), TEXT("auto"));
        if (!Page.IsValid()) continue;
        TestEqual(TEXT("Auto scope selects the folder"), Page->GetStringField(TEXT("scope")), FString(TEXT("folder")));
        const TSet<FString> Assets = HitAssets(Page);
        TestTrue(TEXT("Folder search finds both Blueprints"), Assets.Contains(Alpha->GetPathName()) && Assets.Contains(Beta->GetPathName()));
    }
    const TSharedPtr<FJsonObject> Explicit = Search(Folder, TEXT("ScopeProbe"), TEXT("all"), TEXT("folder"));
    TestEqual(TEXT("Explicit folder scope finds both Blueprints"), HitAssets(Explicit).Num(), 2);
    const TSharedPtr<FJsonObject> WrongScope = Search(Folder, TEXT("ScopeProbe"), TEXT("all"), TEXT("asset"));
    if (WrongScope.IsValid())
        TestTrue(TEXT("Asset scope on a folder names the folder scope"), WrongScope->GetStringField(TEXT("message")).Contains(TEXT("Scope=folder")));
    const TSharedPtr<FJsonObject> Project = Search(TEXT(""), TEXT("ScopeProbeNoSuchTerm"), TEXT("all"), TEXT("auto"));
    if (Project.IsValid())
    {
        TestEqual(TEXT("Empty Asset selects project scope"), Project->GetStringField(TEXT("scope")), FString(TEXT("project")));
        TestEqual(TEXT("Project scope answers"), Project->GetStringField(TEXT("status")), FString(TEXT("ok")));
    }
    const TSharedPtr<FJsonObject> AssetPage = Search(Alpha->GetPathName(), TEXT("ScopeProbe"), TEXT("all"), TEXT("auto"));
    if (AssetPage.IsValid()) TestEqual(TEXT("An object path selects asset scope"), AssetPage->GetStringField(TEXT("scope")), FString(TEXT("asset")));

    // A quoted phrase matches as written; the same words without quotes match each word alone.
    TestEqual(TEXT("Unquoted words in any mode match both comments"), HitAssets(Search(Folder, TEXT("print string"), TEXT("any"), TEXT("folder"))).Num(), 2);
    const TSet<FString> PhraseAny = HitAssets(Search(Folder, TEXT("\"print  string\""), TEXT("any"), TEXT("folder")));
    TestTrue(TEXT("A phrase in any mode matches only the exact phrase"), PhraseAny.Num() == 1 && PhraseAny.Contains(Alpha->GetPathName()));
    const TSet<FString> PhraseAll = HitAssets(Search(Folder, TEXT("probe \"print string\""), TEXT("all"), TEXT("folder")));
    TestTrue(TEXT("A phrase in all mode is one required term"), PhraseAll.Num() == 1 && PhraseAll.Contains(Alpha->GetPathName()));
    const TSharedPtr<FJsonObject> Unterminated = Search(Folder, TEXT("\"print string"), TEXT("any"), TEXT("folder"));
    if (Unterminated.IsValid())
        TestEqual(TEXT("An unterminated quote is refused"), Unterminated->GetStringField(TEXT("status")), FString(TEXT("error")));
    return !HasAnyErrors();
}
#endif
