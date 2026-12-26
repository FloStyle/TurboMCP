// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPTestAssets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "UObject/Linker.h"
#include "UObject/Package.h"
#include "UObject/UObjectHash.h"
#include "UObject/UObjectIterator.h"

namespace
{
	bool IsTestPackage(const FString& Name)
	{
		return Name.StartsWith(TEXT("/Game/Tests/")) || Name.StartsWith(TEXT("/Temp/TurboMCP/"));
	}

	TArray<UObject*> LiveAssets(const UPackage* Package)
	{
		TArray<UObject*> Result;
		ForEachObjectWithPackage(Package, [&Result](UObject* Object)
		{
			// The play start also compiles a Blueprint without the asset flags, but not an up-to-date one. The class of a
			// released Blueprint stays an asset until the next collection, but nothing compiles it.
			const UBlueprint* const Blueprint = Cast<UBlueprint>(Object);
			if (IsValid(Object) && !Object->IsA<UClass>() && (Object->IsAsset() || (Blueprint != nullptr && !Blueprint->IsUpToDate())))
			{
				Result.Add(Object);
			}
			return true;
		}, EGetObjectsFlags::None);
		return Result;
	}

	/** Reports the assets that a TurboMCP test leaves, then releases them for the next test. */
	struct FLeakCheck
	{
		TUniquePtr<FTurboMCPTestAssets> Assets;

		FLeakCheck()
		{
			FAutomationTestFramework& Framework = FAutomationTestFramework::Get();
			Framework.OnTestStartEvent.AddLambda([this](FAutomationTestBase* Test)
			{
				if (Test->GetTestFullName().StartsWith(TEXT("TurboMCP.")))
				{
					Assets = MakeUnique<FTurboMCPTestAssets>();
				}
			});
			Framework.OnTestEndEvent.AddLambda([this](FAutomationTestBase* Test)
			{
				if (!Assets.IsValid())
				{
					return;
				}
				for (const UPackage* Package : Assets->NewPackages())
				{
					Test->AddError(TEXT("The test leaves an asset loaded. Release it with FTurboMCPTestAssets: ") + Package->GetName());
				}
				Assets.Reset();
			});
		}
	};
	FLeakCheck GLeakCheck;
}

FTurboMCPTestAssets::FTurboMCPTestAssets()
{
	for (const UPackage* Package : TObjectRange<UPackage>())
	{
		if (IsTestPackage(Package->GetName()))
		{
			Before.Add(Package->GetFName());
		}
	}
	const FString Root = FPaths::ProjectContentDir() / TEXT("Tests");
	for (const TCHAR* Extension : { TEXT("*.uasset"), TEXT("*.umap") })
	{
		TArray<FString> Files;
		IFileManager::Get().FindFilesRecursive(Files, *Root, Extension, true, false);
		for (const FString& File : Files)
		{
			FString Name;
			if (FPackageName::TryConvertFilenameToLongPackageName(File, Name))
			{
				Before.Add(*Name);
			}
		}
	}
}

TArray<UPackage*> FTurboMCPTestAssets::NewPackages() const
{
	TArray<UPackage*> Result;
	for (UPackage* Package : TObjectRange<UPackage>())
	{
		// The end of the play session releases its own copy of a map.
		if (IsTestPackage(Package->GetName()) && !Before.Contains(Package->GetFName())
			&& !Package->HasAnyPackageFlags(PKG_PlayInEditor) && !LiveAssets(Package).IsEmpty())
		{
			Result.Add(Package);
		}
	}
	return Result;
}

FTurboMCPTestAssets::~FTurboMCPTestAssets()
{
	// The undo buffer keeps a released asset in memory. An empty list still resets, for a test that releases its own assets.
	if (GEditor != nullptr && !GEditor->IsTransactionActive())
	{
		GEditor->ResetTransaction(NSLOCTEXT("TurboMCP", "ReleaseTestAssets", "Release the assets of a test"));
	}
	UAssetEditorSubsystem* const Editors = GEditor != nullptr ? GEditor->GetEditorSubsystem<UAssetEditorSubsystem>() : nullptr;
	for (UPackage* Package : NewPackages())
	{
		FString Filename;
		const bool bSaved = FPackageName::DoesPackageExist(Package->GetName(), &Filename);
		for (UObject* Asset : LiveAssets(Package))
		{
			if (Editors != nullptr)
			{
				Editors->CloseAllEditorsForAsset(Asset);
			}
			if (!bSaved)
			{
				FAssetRegistryModule::AssetDeleted(Asset);
			}
			Asset->ClearFlags(RF_Public | RF_Standalone);
			// The next collection removes the asset. Do not mark it as garbage: the collector reads the Blueprint of each class
			// on two threads, and the editor stops when one of them clears that reference for a class that is still in use.
			if (UBlueprint* const Blueprint = Cast<UBlueprint>(Asset))
			{
				Blueprint->Status = BS_UpToDate; // The play start skips it until the collection.
			}
		}
		Package->SetDirtyFlag(false); // A disposable fixture.
		if (bSaved)
		{
			// The directory watcher removes the asset from the registry. An earlier AssetDeleted makes the late event of
			// the save log a warning.
			ResetLoaders(Package);
			IFileManager::Get().Delete(*Filename, false, true, true);
		}
	}
}
#endif
