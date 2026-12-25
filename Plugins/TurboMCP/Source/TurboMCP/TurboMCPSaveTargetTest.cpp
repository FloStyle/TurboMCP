// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Tools/TurboMCPToolsets.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "EdGraph/EdGraph.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/AutomationTest.h"
#include "Misc/PackageName.h"
#include "Misc/ScopeExit.h"
#include "UObject/Package.h"
#include "TurboMCPTestAssets.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPSaveTargetRefusalTest, "TurboMCP.Save.TargetRefusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPSaveTargetRefusalTest::RunTest(const FString& Parameters)
{
	const FTurboMCPTestAssets TestAssets;
	IFileManager& Files = IFileManager::Get();
	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits);

	// A level: a direct save would write a `.uasset` file beside the `.umap` file and clear the dirty flag.
	const FString MapName = TEXT("SaveTargetMap_") + Suffix;
	const FString MapPackageName = TEXT("/Game/Tests/") + MapName;
	const FString MapFile = FPackageName::LongPackageNameToFilename(MapPackageName, FPackageName::GetMapPackageExtension());
	const FString WrongFile = FPackageName::LongPackageNameToFilename(MapPackageName, FPackageName::GetAssetPackageExtension());
	UPackage* MapPackage = CreatePackage(*MapPackageName);
	UWorld* World = UWorld::CreateWorld(EWorldType::Inactive, /*bInformEngineOfWorld=*/false, *MapName, MapPackage);
	World->SetFlags(RF_Public | RF_Standalone);
	FAssetRegistryModule::AssetCreated(World);
	MapPackage->SetDirtyFlag(true);
	ON_SCOPE_EXIT
	{
		Files.Delete(*MapFile, false, /*bEvenReadOnly=*/true, /*bQuiet=*/true);
		Files.Delete(*WrongFile, false, /*bEvenReadOnly=*/true, /*bQuiet=*/true);
		FAssetRegistryModule::AssetDeleted(World);
		World->ClearFlags(RF_Public | RF_Standalone);
		World->DestroyWorld(/*bInformEngineOfWorld=*/false);
		MapPackage->SetDirtyFlag(false);
	};
	const FString Level = UTurboMCPEditToolset::EditTurboMCPSaveWithoutThumbnail(World->GetPathName());
	AddInfo(Level);
	TestTrue(TEXT("a level is refused"), Level.StartsWith(TEXT("unchanged:")));
	TestTrue(TEXT("the refusal names the tool that saves a level"), Level.Contains(TEXT("Save it with EditTurboMCPSave.")));
	TestTrue(TEXT("the refusal has the kind code"), Level.Contains(TEXT("\"refusal\": \"unsupported_kind\"")));
	TestFalse(TEXT("no file appears"), Files.FileExists(*WrongFile) || Files.FileExists(*MapFile));
	TestTrue(TEXT("the level stays unsaved"), MapPackage->IsDirty());

	const FString Saved = UTurboMCPEditToolset::EditTurboMCPSave(World->GetPathName());
	AddInfo(Saved);
	TestTrue(TEXT("the named tool saves the level"), Saved.StartsWith(TEXT("changed:")));
	TestTrue(TEXT("the level has the map file only"), Files.FileExists(*MapFile) && !Files.FileExists(*WrongFile));

	// An object inside an asset: the save would give it the flags of an asset.
	const FString BlueprintName = TEXT("SaveTargetBlueprint_") + Suffix;
	UPackage* BlueprintPackage = CreatePackage(*(TEXT("/Game/Tests/") + BlueprintName));
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), BlueprintPackage, *BlueprintName,
		BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	if (!TestTrue(TEXT("the Blueprint has a graph"), Blueprint != nullptr && !Blueprint->UbergraphPages.IsEmpty()))
	{
		return false;
	}
	const FString BlueprintFile = FPackageName::LongPackageNameToFilename(BlueprintPackage->GetName(), FPackageName::GetAssetPackageExtension());
	ON_SCOPE_EXIT
	{
		Files.Delete(*BlueprintFile, false, /*bEvenReadOnly=*/true, /*bQuiet=*/true);
		Blueprint->ClearFlags(RF_Public | RF_Standalone);
		BlueprintPackage->SetDirtyFlag(false);
	};
	UEdGraph* Graph = Blueprint->UbergraphPages[0];
	Graph->ClearFlags(RF_Public | RF_Standalone);
	BlueprintPackage->SetDirtyFlag(true);
	for (const FString& Inner : { UTurboMCPEditToolset::EditTurboMCPSaveWithoutThumbnail(Graph->GetPathName()),
		UTurboMCPEditToolset::EditTurboMCPSave(Graph->GetPathName()) })
	{
		AddInfo(Inner);
		TestTrue(TEXT("an inner object is refused"), Inner.StartsWith(TEXT("unchanged:")));
		TestTrue(TEXT("the refusal names the asset"), Inner.Contains(TEXT("Save its asset ") + BlueprintPackage->GetName()));
	}
	TestFalse(TEXT("the inner object keeps its flags"), Graph->HasAnyFlags(RF_Public | RF_Standalone));
	TestTrue(TEXT("the asset stays unsaved"), BlueprintPackage->IsDirty() && !Files.FileExists(*BlueprintFile));

	// No write starts for a name that does not exist, so the answer must not say that a file can be different.
	const FString Unknown = TEXT("SaveTargetUnknown_") + Suffix;
	for (const FString& Name : { Unknown, TEXT("/Game/Tests/") + Unknown + TEXT(".") + Unknown })
	{
		for (const FString& Missing : { UTurboMCPEditToolset::EditTurboMCPSave(Name), UTurboMCPEditToolset::EditTurboMCPSaveWithoutThumbnail(Name) })
		{
			AddInfo(Missing);
			TestTrue(TEXT("an unknown name is refused"), Missing.StartsWith(TEXT("unchanged: nothing was saved, 1 asset(s) refused before the write")));
			TestTrue(TEXT("the refusal has the code of a missing asset"), Missing.Contains(TEXT("\"refusal\": \"not_found\"")) && Missing.Contains(TEXT("\"changed\": false")));
			TestFalse(TEXT("the answer does not say that the disk changed"), Missing.Contains(TEXT("disk may have changed")));
		}
	}
	const FString Mixed = UTurboMCPEditToolset::EditTurboMCPSave(World->GetPathName() + TEXT(",") + Unknown);
	AddInfo(Mixed);
	TestTrue(TEXT("a save beside an unknown name counts one refusal"), Mixed.StartsWith(TEXT("changed: saved 1 of 2 asset(s)"))
		&& Mixed.Contains(TEXT("\n1 saved, 0 failed, 1 refused")));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPSaveExternalPackagesTest, "TurboMCP.Save.ExternalPackages",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPSaveExternalPackagesTest::RunTest(const FString& Parameters)
{
	const FTurboMCPTestAssets TestAssets;
	IFileManager& Files = IFileManager::Get();
	const FString MapName = TEXT("SaveExternalMap_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	const FString MapPackageName = TEXT("/Game/Tests/") + MapName;
	const FString MapFile = FPackageName::LongPackageNameToFilename(MapPackageName, FPackageName::GetMapPackageExtension());
	const FString ActorsFolder = FPackageName::LongPackageNameToFilename(ULevel::GetExternalActorsPath(MapPackageName));
	UPackage* MapPackage = CreatePackage(*MapPackageName);
	UWorld* World = UWorld::CreateWorld(EWorldType::Inactive, /*bInformEngineOfWorld=*/false, *MapName, MapPackage);
	World->SetFlags(RF_Public | RF_Standalone);
	FAssetRegistryModule::AssetCreated(World);
	ON_SCOPE_EXIT
	{
		Files.Delete(*MapFile, false, /*bEvenReadOnly=*/true, /*bQuiet=*/true);
		Files.DeleteDirectory(*ActorsFolder, /*bRequireExists=*/false, /*bTree=*/true);
		FAssetRegistryModule::AssetDeleted(World);
		for (UPackage* External : MapPackage->GetExternalPackages())
		{
			External->SetDirtyFlag(false);
		}
		World->ClearFlags(RF_Public | RF_Standalone);
		World->DestroyWorld(/*bInformEngineOfWorld=*/false);
		MapPackage->SetDirtyFlag(false);
	};
	World->PersistentLevel->SetUseExternalActors(true);
	AActor* Actor = World->SpawnActor<AActor>();
	if (!TestNotNull(TEXT("the fixture has an actor"), Actor))
	{
		return false;
	}
	Actor->SetPackageExternal(true);
	UPackage* ActorPackage = Actor->GetExternalPackage();
	if (!TestTrue(TEXT("the actor has its own package"), ActorPackage != nullptr && ActorPackage != MapPackage))
	{
		return false;
	}
	ActorPackage->SetDirtyFlag(true);
	MapPackage->SetDirtyFlag(true);

	const FString Saved = UTurboMCPEditToolset::EditTurboMCPSave(World->GetPathName());
	AddInfo(Saved);
	TestTrue(TEXT("the level is saved"), Saved.StartsWith(TEXT("changed:")) && Files.FileExists(*MapFile));
	TestFalse(TEXT("the save also writes the actor package"), ActorPackage->IsDirty());
	TestTrue(TEXT("the answer names the actor package"), Saved.Contains(TEXT("also wrote 1 other package(s): ") + ActorPackage->GetName()));
	return !HasAnyErrors();
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
