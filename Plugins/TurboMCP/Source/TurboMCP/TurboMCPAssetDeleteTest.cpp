// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/PackageName.h"
#include "Misc/SecureHash.h"
#include "Misc/FileHelper.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformMisc.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "UObject/LinkerLoad.h"
#include "InputAction.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "TurboMCPAssetDeleteFixture.h"
#include "TurboMCPTestAssets.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "BlueprintActionDatabase.h"
#include "BlueprintNodeSignature.h"
#include "BlueprintNodeSpawner.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/StrongObjectPtr.h"
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPAssetDeleteTest,
    "TurboMCP.DataAsset.CheckedDelete", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPAssetDeleteTest::RunTest(const FString& Parameters)
{
    const FTurboMCPTestAssets TestAssets;
    // Use the same live-ancestor/token validation as the Python supervisor tools.
    // An environment flag alone is not sufficient admission for disk recovery.
    const FString Repo = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT(".."));
    const FString Helper = Repo / TEXT("Tools/execution_runtime.py");
    FString Output, Error;
    int32 ExitCode = -1;
    const FString Args = FString::Printf(TEXT("-X utf8 \"%s\" --authorize \"%s\" \"%s\""),
        *Helper, *Repo, *FPaths::ConvertRelativePathToFull(FPaths::RootDir()));
    if (FPlatformMisc::GetEnvironmentVariable(TEXT("TURBOMCP_RUNNER_OWNS_FIXTURES")) != TEXT("1")
        || !FPaths::GetBaseFilename(FPaths::GetProjectFilePath()).Equals(TEXT("TurboMCPTest"))
        || !FPaths::FileExists(Helper)
        || !FPlatformProcess::ExecProcess(TEXT("python.exe"), *Args, &ExitCode, &Output, &Error)
        || ExitCode != 0)
    {
        AddError(TEXT("Recovery fixture admission refused: require a live supervisor-owned TestProject. ") + Error + Output);
        return false;
    }

    const FString Name = TEXT("Delete_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString PackageName = TEXT("/Game/Tests/") + Name;
    const FString Filename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
    if (FPaths::FileExists(Filename) || FindPackage(nullptr, *PackageName)) { AddError(TEXT("Owned fixture collision.")); return false; }
    UPackage* Package = CreatePackage(*PackageName);
    UInputAction* Asset = NewObject<UInputAction>(Package, *Name, RF_Public | RF_Standalone);
    FAssetRegistryModule::AssetCreated(Asset);
    const FString AssetPath = Asset->GetPathName();
    FSavePackageArgs SaveArgs; SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
    if (!UPackage::SavePackage(Package, Asset, *Filename, SaveArgs)) { AddError(TEXT("Cannot save owned deletion fixture.")); return false; }
    const FMD5Hash OriginalHash = FMD5Hash::HashFile(*Filename);
    const FString NeighborFile = Filename + TEXT(".neighbor");
    if (!FFileHelper::SaveStringToFile(TEXT("preserve neighbor"), *NeighborFile)) { AddError(TEXT("Cannot create owned neighbor.")); return false; }
    const FMD5Hash NeighborHash = FMD5Hash::HashFile(*NeighborFile);
    Package->SetDirtyFlag(true);
    TestTrue(TEXT("dirty asset refuses"), UTurboMCPPreviewToolset::PreviewTurboMCPAssetDelete(AssetPath).Contains(TEXT("unsaved changes")));
    Package->SetDirtyFlag(false); // Restore the fixture's saved state, not a production recovery policy.
    TestTrue(TEXT("missing confirmation refuses"), UTurboMCPEditToolset::EditTurboMCPAssetDelete(AssetPath, TEXT("")).Contains(TEXT("refused:")));
    if (FPlatformFileManager::Get().GetPlatformFile().SetReadOnly(*Filename, true))
    {
        const FString ReadOnlyResult = UTurboMCPPreviewToolset::PreviewTurboMCPAssetDelete(AssetPath);
        FPlatformFileManager::Get().GetPlatformFile().SetReadOnly(*Filename, false);
        TestTrue(TEXT("read-only asset refuses"), ReadOnlyResult.Contains(TEXT("read-only")));
        TestTrue(TEXT("read-only refusal names the checkout step"), ReadOnlyResult.Contains(TEXT("EditTurboMCPVcsCheckout")));
    }
    else AddError(TEXT("Could not establish read-only fixture control."));
    {
        TStrongObjectPtr<UObject> LiveReference(Asset);
        TestTrue(TEXT("live reference refuses"), UTurboMCPPreviewToolset::PreviewTurboMCPAssetDelete(AssetPath).Contains(TEXT("references")));
    }
    {
        UObject* Child = NewObject<UTurboMCPAssetDeleteFixture>(Asset);
        TStrongObjectPtr<UObject> ChildReference(Child);
        TestTrue(TEXT("strong subobject reference refuses"), UTurboMCPPreviewToolset::PreviewTurboMCPAssetDelete(AssetPath).Contains(TEXT("references")));
    }
    UObject* UnregisteredAsset = NewObject<UInputAction>(Package, TEXT("UnregisteredNeighbor"), RF_Public | RF_Standalone);
    const FString MultipleAssetsResult = UTurboMCPPreviewToolset::PreviewTurboMCPAssetDelete(AssetPath);
    AddInfo(MultipleAssetsResult);
    TestTrue(TEXT("multiple loaded assets refuse"), MultipleAssetsResult.Contains(TEXT("Another loaded asset"))
        || MultipleAssetsResult.Contains(TEXT("exactly one asset")));
    TestTrue(TEXT("multiple-asset refusal preserves file"), OriginalHash == FMD5Hash::HashFile(*Filename));
    UnregisteredAsset->ClearFlags(RF_Public | RF_Standalone);
    // The later checks need one asset in the package.
    UnregisteredAsset->Rename(nullptr, GetTransientPackage(), REN_DontCreateRedirectors | REN_DoNotDirty | REN_NonTransactional);
    const FString HolderName = Name + TEXT("_References");
    const FString HolderPackageName = TEXT("/Game/Tests/") + HolderName;
    UPackage* HolderPackage = CreatePackage(*HolderPackageName);
    UTurboMCPAssetDeleteFixture* Holder = NewObject<UTurboMCPAssetDeleteFixture>(HolderPackage, *HolderName, RF_Public | RF_Standalone);
    FAssetRegistryModule::AssetCreated(Holder);
    const FString HolderFile = FPackageName::LongPackageNameToFilename(HolderPackageName, FPackageName::GetAssetPackageExtension());
    auto SaveHolder = [&]()
    {
        const bool Saved = UPackage::SavePackage(HolderPackage, Holder, *HolderFile, SaveArgs);
        FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get().ScanModifiedAssetFiles(TArray<FString>{HolderFile});
        return Saved;
    };
    Holder->HardReference = Asset;
    if (!SaveHolder()) { AddError(TEXT("Cannot save hard-reference control.")); return false; }
    TestTrue(TEXT("saved hard reference refuses"), UTurboMCPPreviewToolset::PreviewTurboMCPAssetDelete(AssetPath).Contains(TEXT("references")));
    Holder->HardReference = nullptr;
    Holder->SoftReference = FSoftObjectPath(AssetPath);
    if (!SaveHolder()) { AddError(TEXT("Cannot save soft-reference control.")); return false; }
    TestTrue(TEXT("saved soft reference refuses"), UTurboMCPPreviewToolset::PreviewTurboMCPAssetDelete(AssetPath).Contains(TEXT("references")));
    Holder->SoftReference.Reset();
    if (!SaveHolder()) { AddError(TEXT("Cannot clear owned reference controls.")); return false; }
    UAssetEditorSubsystem* Editors = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>();
    if (!Editors || !Editors->OpenEditorForAsset(Asset)) { AddError(TEXT("Cannot establish open-editor control.")); return false; }
    const FString OpenResult = UTurboMCPPreviewToolset::PreviewTurboMCPAssetDelete(AssetPath);
    Editors->CloseAllEditorsForAsset(Asset);
    TestTrue(TEXT("open editor refuses"), OpenResult.Contains(TEXT("Close the asset editor")));
    const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPAssetDelete(AssetPath);
    AddInfo(Preview);
    FString Before, Tail, Token;
    if (!Preview.Split(TEXT("confirmation: "), &Before, &Tail)) { AddError(TEXT("No delete confirmation: ") + Preview); return false; }
    Tail.Split(TEXT("\n"), &Token, &Before);
    TestTrue(TEXT("preview preserves package bytes"), OriginalHash == FMD5Hash::HashFile(*Filename));
    TArray<uint8> SavedBytes;
    if (!FFileHelper::LoadFileToArray(SavedBytes, *Filename)) { AddError(TEXT("Cannot read owned fixture bytes.")); return false; }
    ResetLoaders(Package);
    TArray<uint8> ChangedBytes = SavedBytes; ChangedBytes.Add(0);
    if (!FFileHelper::SaveArrayToFile(ChangedBytes, *Filename)) { AddError(TEXT("Cannot prepare stale confirmation.")); return false; }
    const FString StaleResult = UTurboMCPEditToolset::EditTurboMCPAssetDelete(AssetPath, Token);
    if (!FFileHelper::SaveArrayToFile(SavedBytes, *Filename)) { AddError(TEXT("Owned fixture restoration failed; supervisor must restore.")); return false; }
    TestTrue(TEXT("changed bytes refuse old confirmation"), StaleResult.Contains(TEXT("stale")));
    TestTrue(TEXT("stale refusal retained file"), OriginalHash == FMD5Hash::HashFile(*Filename));

    const FString Result = UTurboMCPEditToolset::EditTurboMCPAssetDelete(AssetPath, Token);
    AddInfo(Result);
    TestTrue(TEXT("deletion verified"), Result.Contains(TEXT("Verified: registry entry and package file are absent")));
    TestFalse(TEXT("file independently absent"), FPaths::FileExists(Filename));
    TArray<FAssetData> RemainingAssets;
    FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get().GetAssetsByPackageName(FName(*PackageName), RemainingAssets);
    TestEqual(TEXT("registry independently empty"), RemainingAssets.Num(), 0);
    TestTrue(TEXT("neighbor bytes preserved"), NeighborHash == FMD5Hash::HashFile(*NeighborFile));
    TestTrue(TEXT("replay refuses"), UTurboMCPEditToolset::EditTurboMCPAssetDelete(AssetPath, Token).Contains(TEXT("refused:")));
    for (const FString Tool : {TEXT("PreviewTurboMCPAssetDelete"), TEXT("EditTurboMCPAssetDelete")})
    {
        const FString Toolset = Tool.StartsWith(TEXT("Preview")) ? TEXT("TurboMCP.TurboMCPPreviewToolset") : TEXT("TurboMCP.TurboMCPEditToolset");
        const FString Help = UTurboMCPReadToolset::ReadTurboMCPToolHelp(Toolset, Tool);
        TestTrue(TEXT("delete help identifies exact target"), Help.Contains(TEXT("AssetPath")) && Help.Contains(TEXT("/Game/Tests/Unused.Unused")));
    }
    // AD-05: a Blueprint package also holds the generated and skeleton classes of the Blueprint.
    // These classes belong to the target, so they must not refuse the delete as another asset.
    {
        const FString BPName = TEXT("DeleteBP_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
        const FString BPPackageName = TEXT("/Game/Tests/") + BPName;
        const FString BPFile = FPackageName::LongPackageNameToFilename(BPPackageName, FPackageName::GetAssetPackageExtension());
        if (FPaths::FileExists(BPFile) || FindPackage(nullptr, *BPPackageName)) { AddError(TEXT("Owned Blueprint fixture collision.")); return false; }
        UPackage* BPPackage = CreatePackage(*BPPackageName);
        UBlueprint* BP = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), BPPackage, *BPName,
            BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
        if (!BP) { AddError(TEXT("Cannot create owned Blueprint fixture.")); return false; }
        FKismetEditorUtilities::CompileBlueprint(BP);
        FAssetRegistryModule::AssetCreated(BP);
        if (!UPackage::SavePackage(BPPackage, BP, *BPFile, SaveArgs)) { AddError(TEXT("Cannot save owned Blueprint fixture.")); return false; }
        BPPackage->SetDirtyFlag(false);
        const FString BPPath = BP->GetPathName();
        const UClass* GeneratedClass = BP->GeneratedClass.Get();
        TestTrue(TEXT("Blueprint package holds its generated class as an asset"),
            GeneratedClass && GeneratedClass->GetOutermost() == BPPackage && GeneratedClass->IsAsset());
        // An open graph editor or a node search creates the node menu database, which then holds the Blueprint.
        // Create it here, so this test does not depend on the tests before it.
        FBlueprintActionDatabase& Actions = FBlueprintActionDatabase::Get();
        Actions.RefreshAssetActions(BP);
        const FObjectKey ActionKey(BP);
        auto CountActions = [&]()
        {
            const FBlueprintActionDatabase::FActionList* const List = Actions.GetAllActions().Find(ActionKey);
            return List ? List->Num() : 0;
        };
        const int32 ActionsBefore = CountActions();
        TestTrue(TEXT("The node menu database holds the Blueprint"), ActionsBefore > 0);
        const FString BPPreview = UTurboMCPPreviewToolset::PreviewTurboMCPAssetDelete(BPPath);
        TestEqual(TEXT("the preview keeps the node menu entries"), CountActions(), ActionsBefore);
        AddInfo(BPPreview);
        TestFalse(TEXT("generated classes do not count as another asset"), BPPreview.Contains(TEXT("Another loaded asset")));
        FString BPBefore, BPTail, BPToken;
        if (BPPreview.Split(TEXT("confirmation: "), &BPBefore, &BPTail))
        {
            BPTail.Split(TEXT("\n"), &BPToken, &BPBefore);
            // G1: a refused delete of a loaded Blueprint must leave the node menu database as it was.
            auto Entries = [&]()
            {
                TMap<FObjectKey, TArray<FString>> Out;
                for (const TPair<FObjectKey, FBlueprintActionDatabase::FActionList>& Pair : Actions.GetAllActions())
                {
                    // The reference scan collects garbage, so an entry of a dead object can go away.
                    if (!Pair.Key.ResolveObjectPtr()) continue;
                    TArray<FString>& Names = Out.Add(Pair.Key);
                    for (const UBlueprintNodeSpawner* Spawner : Pair.Value)
                        Names.Add(Spawner ? Spawner->GetSpawnerSignature().ToString() : FString());
                    Names.Sort();
                }
                return Out;
            };
            const TMap<FObjectKey, TArray<FString>> EntriesBefore = Entries();
            TestTrue(TEXT("The node menu database has entries of other objects"), EntriesBefore.Num() > 1);
            Holder->HardReference = BP;
            const FString RefusedDelete = UTurboMCPEditToolset::EditTurboMCPAssetDelete(BPPath, BPToken);
            Holder->HardReference = nullptr;
            AddInfo(RefusedDelete);
            // This text comes from the reference scan, which runs after the release of the node menu entries.
            TestTrue(TEXT("A loaded reference refuses the Blueprint delete"), RefusedDelete.Contains(TEXT("refused:"))
                && RefusedDelete.Contains(TEXT("Live, disk or undo references prevent deletion")));
            TestTrue(TEXT("The refused delete keeps the Blueprint file"), FPaths::FileExists(BPFile));
            const TMap<FObjectKey, TArray<FString>> EntriesAfter = Entries();
            const TArray<FString>* const TargetEntries = EntriesAfter.Find(ActionKey);
            TestTrue(TEXT("The refused delete keeps each node menu entry of the Blueprint"), TargetEntries && *TargetEntries == EntriesBefore.FindRef(ActionKey));
            TestTrue(TEXT("The database still follows the changes of the Blueprint"),
                BP->OnChanged().IsBoundToObject(&Actions) && BP->OnCompiled().IsBoundToObject(&Actions));
            for (const TPair<FObjectKey, TArray<FString>>& Pair : EntriesBefore)
            {
                const UObject* const Owner = Pair.Key.ResolveObjectPtr();
                const TArray<FString>* const After = EntriesAfter.Find(Pair.Key);
                if (Owner && (!After || *After != Pair.Value))
                    AddError(TEXT("The refused delete changed the node menu entries of ") + Owner->GetPathName());
            }
            BP = nullptr; // The delete collects garbage; never dereference the fixture after it.
            const FString BPResult = UTurboMCPEditToolset::EditTurboMCPAssetDelete(BPPath, BPToken);
            AddInfo(BPResult);
            TestTrue(TEXT("Blueprint deletion verified"), BPResult.Contains(TEXT("Verified: registry entry and package file are absent")));
            TestFalse(TEXT("Blueprint file independently absent"), FPaths::FileExists(BPFile));
            TestFalse(TEXT("The delete leaves no node menu entry"), Actions.GetAllActions().Contains(ActionKey));
        }
        else AddError(TEXT("No Blueprint delete confirmation: ") + BPPreview);
    }
    // Saving clears dirty state but must not authorize deletion of an object
    // still retained by undo. Leave cleanup to the owned supervisor.
    Holder->SetFlags(RF_Transactional);
    {
        const FScopedTransaction Transaction(FText::FromString(TEXT("Deletion undo refusal fixture")));
        Holder->Modify();
        Holder->SoftReference = FSoftObjectPath(TEXT("/Game/Tests/Absent.Absent"));
    }
    if (!SaveHolder()) { AddError(TEXT("Cannot save undo-reference control.")); return false; }
    const FMD5Hash UndoHash = FMD5Hash::HashFile(*HolderFile);
    const FString UndoResult = UTurboMCPPreviewToolset::PreviewTurboMCPAssetDelete(Holder->GetPathName());
    AddInfo(UndoResult);
    TestTrue(TEXT("saved asset retained by undo refuses"), UndoResult.Contains(TEXT("undo references prevent deletion")));
    TestTrue(TEXT("undo refusal preserves package bytes"), UndoHash == FMD5Hash::HashFile(*HolderFile));
    return true;
}
#endif
