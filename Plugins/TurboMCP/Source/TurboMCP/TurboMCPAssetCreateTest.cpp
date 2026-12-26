// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/PackageName.h"
#include "Misc/ScopeExit.h"
#include "Blueprint/UserWidget.h"
#include "Engine/Blueprint.h"
#include "GameFramework/Actor.h"
#include "UObject/Package.h"
#include "WidgetBlueprint.h"
#include "TurboMCPTestAssets.h"

// FT-177: create a Blueprint or Widget Blueprint from a native parent, and duplicate an asset,
// in memory only. Existing targets, unsupported parents and paths outside /Game refuse first.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPAssetCreateTest,
    "TurboMCP.Asset.BlueprintCreateAndDuplicate", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPAssetCreateTest::RunTest(const FString& Parameters)
{
    const FTurboMCPTestAssets TestAssets;
    const FString Root = TEXT("/Game/Tests/TurboMCPAssetCreate_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString ActorPath = Root + TEXT("/BP_Created");
    const FString WidgetPath = Root + TEXT("/WBP_Created");
    const FString CopyPath = Root + TEXT("/BP_Copy");
    ON_SCOPE_EXIT
    {
        for (const FString& Path : {ActorPath, WidgetPath, CopyPath})
            if (UPackage* Package = FindPackage(nullptr, *Path))
                Package->SetDirtyFlag(false);
    };
    auto Refused = [](const FString& Result) { return Result.StartsWith(TEXT("unchanged\nrefused:")); };

    const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPBlueprintCreate(TEXT("/Script/Engine.Actor"), ActorPath);
    AddInfo(Preview);
    TestTrue(TEXT("Native actor parent previews"), Preview.Contains(TEXT("preview: create Blueprint")));
    TestNull(TEXT("Preview creates no package"), FindPackage(nullptr, *ActorPath));
    const FString Abstract = UTurboMCPPreviewToolset::PreviewTurboMCPBlueprintCreate(TEXT("/Script/Engine.Texture"), ActorPath);
    TestTrue(TEXT("Abstract class that is not Blueprintable refuses"), Refused(Abstract) && Abstract.Contains(TEXT("abstract")));
    TestTrue(TEXT("Class that is not Blueprintable refuses"), Refused(UTurboMCPPreviewToolset::PreviewTurboMCPBlueprintCreate(TEXT("/Script/Engine.StaticMesh"), ActorPath)));
    TestTrue(TEXT("Function library parent refuses"), Refused(UTurboMCPPreviewToolset::PreviewTurboMCPBlueprintCreate(TEXT("/Script/Engine.BlueprintFunctionLibrary"), ActorPath)));
    TestTrue(TEXT("Unknown parent refuses"), Refused(UTurboMCPPreviewToolset::PreviewTurboMCPBlueprintCreate(TEXT("/Script/Engine.NoSuchParent"), ActorPath)));
    TestTrue(TEXT("Path outside /Game refuses"), Refused(UTurboMCPEditToolset::EditTurboMCPBlueprintCreate(TEXT("/Script/Engine.Actor"), TEXT("/Engine/Tests/BP_Outside"))));
    TestNull(TEXT("Refusals create no package"), FindPackage(nullptr, *ActorPath));

    const FString Created = UTurboMCPEditToolset::EditTurboMCPBlueprintCreate(TEXT("/Script/Engine.Actor"), ActorPath);
    AddInfo(Created);
    TestTrue(TEXT("Actor Blueprint created"), Created.StartsWith(TEXT("changed\nCreated Blueprint:")));
    const FString ActorObject = ActorPath + TEXT(".") + FPackageName::GetLongPackageAssetName(ActorPath);
    UBlueprint* Actor = FindObject<UBlueprint>(nullptr, *ActorObject);
    if (!TestNotNull(TEXT("Created Blueprint found"), Actor)) return false;
    TestTrue(TEXT("Native parent kept"), Actor->ParentClass.Get() == AActor::StaticClass());
    TestNotNull(TEXT("Generated class exists"), Actor->GeneratedClass.Get());
    TestTrue(TEXT("Created package is unsaved"), Actor->GetPackage()->IsDirty() && !FPackageName::DoesPackageExist(ActorPath));
    const FString Existing = UTurboMCPEditToolset::EditTurboMCPBlueprintCreate(TEXT("/Script/Engine.Actor"), ActorPath);
    TestTrue(TEXT("Existing target refuses"), Refused(Existing) && Existing.Contains(TEXT("already exists")));

    const FString Widget = UTurboMCPEditToolset::EditTurboMCPBlueprintCreate(TEXT("/Script/UMG.UserWidget"), WidgetPath);
    AddInfo(Widget);
    const FString WidgetObject = WidgetPath + TEXT(".") + FPackageName::GetLongPackageAssetName(WidgetPath);
    UWidgetBlueprint* WidgetBlueprint = FindObject<UWidgetBlueprint>(nullptr, *WidgetObject);
    TestTrue(TEXT("Abstract Blueprintable widget parent gives a Widget Blueprint"),
        WidgetBlueprint && WidgetBlueprint->ParentClass.Get() == UUserWidget::StaticClass() && WidgetBlueprint->GeneratedClass.Get());

    const FString DuplicatePreview = UTurboMCPPreviewToolset::PreviewTurboMCPAssetDuplicate(ActorObject, CopyPath);
    AddInfo(DuplicatePreview);
    TestTrue(TEXT("Duplicate previews"), DuplicatePreview.Contains(TEXT("preview: duplicate to")) && DuplicatePreview.Contains(TEXT("/Script/Engine.Actor")));
    TestNull(TEXT("Duplicate preview creates no package"), FindPackage(nullptr, *CopyPath));
    TestTrue(TEXT("Duplicate onto an existing package refuses"), Refused(UTurboMCPEditToolset::EditTurboMCPAssetDuplicate(ActorObject, WidgetPath)));
    TestTrue(TEXT("Duplicate outside /Game refuses"), Refused(UTurboMCPEditToolset::EditTurboMCPAssetDuplicate(ActorObject, TEXT("/Engine/Tests/BP_Copy"))));
    const FString Copied = UTurboMCPEditToolset::EditTurboMCPAssetDuplicate(ActorObject, CopyPath);
    AddInfo(Copied);
    TestTrue(TEXT("Duplicate succeeds"), Copied.StartsWith(TEXT("changed\nDuplicated asset:")));
    UBlueprint* Copy = FindObject<UBlueprint>(nullptr, *(CopyPath + TEXT(".") + FPackageName::GetLongPackageAssetName(CopyPath)));
    if (TestNotNull(TEXT("Copy found"), Copy))
    {
        TestTrue(TEXT("Copy is a separate Blueprint with the same parent"), Copy != Actor && Copy->ParentClass.Get() == AActor::StaticClass());
        TestTrue(TEXT("Copy has its own generated class"), Copy->GeneratedClass.Get() && Copy->GeneratedClass.Get() != Actor->GeneratedClass.Get());
    }
    TestTrue(TEXT("Source is kept"), IsValid(Actor) && FindObject<UBlueprint>(nullptr, *ActorObject) == Actor);

    const FString Help = UTurboMCPReadToolset::ReadTurboMCPToolHelp(TEXT("TurboMCPEditToolset"), TEXT("EditTurboMCPBlueprintCreate"));
    TestTrue(TEXT("Help names the native parent input"), Help.Contains(TEXT("ParentClass")));
    return !HasAnyErrors();
}
#endif
