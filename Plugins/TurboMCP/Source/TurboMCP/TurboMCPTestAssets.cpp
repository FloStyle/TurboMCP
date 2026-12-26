// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPTestAssets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "AutomationTestExcludelist.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "HAL/FileManager.h"
#include "Logging.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "UObject/Linker.h"
#include "UObject/ObjectKey.h"
#include "UObject/Package.h"
#include "UObject/UObjectHash.h"
#include "UObject/UObjectIterator.h"

namespace
{
	const TCHAR* const TestGroup = TEXT("TurboMCP");
	bool GSkipsTests = false;
	/** The entry of the project that the exclusion of the session replaces. */
	TOptional<FAutomationTestExcludelistEntry> GReplacedEntry;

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

	/** The transient Blueprints that a play start would compile. */
	TArray<UBlueprint*> StaleTransientBlueprints()
	{
		TArray<UBlueprint*> Result;
		for (UBlueprint* Blueprint : TObjectRange<UBlueprint>())
		{
			if (IsValid(Blueprint) && Blueprint->GetPackage() == GetTransientPackage() && !Blueprint->IsUpToDate())
			{
				Result.Add(Blueprint);
			}
		}
		return Result;
	}

	/** Reports the assets that a TurboMCP test leaves, then releases them for the next test. */
	struct FLeakCheck
	{
		TUniquePtr<FTurboMCPTestAssets> Assets;
		TSet<FObjectKey> EarlierBlueprints;

		FLeakCheck()
		{
			FAutomationTestFramework& Framework = FAutomationTestFramework::Get();
			// The worker sends this event before it decides which tests to skip. The exclusion list is slow to load,
			// so an editor that runs no test must not load it.
			Framework.OnBeforeAllTestsEvent.AddStatic(&TurboMCPTestProject::SkipTests);
			Framework.OnAfterAllTestsEvent.AddStatic(&TurboMCPTestProject::AllowTests);
			Framework.OnTestStartEvent.AddLambda([this](FAutomationTestBase* Test)
			{
				if (Test->GetTestFullName().StartsWith(TEXT("TurboMCP.")))
				{
					Assets = MakeUnique<FTurboMCPTestAssets>();
					EarlierBlueprints.Reset();
					for (const UBlueprint* Blueprint : StaleTransientBlueprints())
					{
						EarlierBlueprints.Add(Blueprint);
					}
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
				// Not an error: the next collection can still remove it.
				for (const UBlueprint* Blueprint : StaleTransientBlueprints())
				{
					if (!EarlierBlueprints.Contains(Blueprint))
					{
						UE_LOG(LogTurboMCP, Log, TEXT("%s leaves a transient Blueprint that is not up to date: %s"),
							*Test->GetTestFullName(), *Blueprint->GetName());
					}
				}
				Assets.Reset();
			});
		}
	};
	FLeakCheck GLeakCheck;
}

bool TurboMCPTestProject::IsCurrent()
{
	return FCString::Stricmp(FApp::GetProjectName(), TEXT("TurboMCPTest")) == 0;
}

void TurboMCPTestProject::SkipTests()
{
	if (IsCurrent())
	{
		return;
	}
	UAutomationTestExcludelist* const Exclusions = UAutomationTestExcludelist::Get();
	const FAutomationTestExcludelistEntry* const Existing = Exclusions->GetExcludeTestEntry(TestGroup);
	if (Existing && !Existing->HasConditions())
	{
		return;
	}
	// An entry for one platform or one rendering interface does not skip the tests everywhere.
	GReplacedEntry = Existing ? TOptional<FAutomationTestExcludelistEntry>(*Existing) : NullOpt;
	FAutomationTestExcludelistEntry Entry;
	Entry.Reason = TEXT("The TurboMCP tests change assets and reset the undo buffer, so they run only in the project TurboMCPTest");
	Entry.Warn = true;
	Exclusions->AddToExcludeTest(TestGroup, Entry);
	GSkipsTests = true;
}

void TurboMCPTestProject::AllowTests()
{
	if (GSkipsTests)
	{
		UAutomationTestExcludelist* const Exclusions = UAutomationTestExcludelist::Get();
		Exclusions->RemoveFromExcludeTest(TestGroup);
		if (GReplacedEntry)
		{
			Exclusions->AddToExcludeTest(TestGroup, *GReplacedEntry);
			GReplacedEntry.Reset();
		}
		GSkipsTests = false;
	}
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
	if (!TurboMCPTestProject::IsCurrent())
	{
		return;
	}
	// The undo buffer keeps a released asset in memory. An empty list still resets, for a test that releases its own assets.
	if (GEditor != nullptr && !GEditor->IsTransactionActive())
	{
		GEditor->ResetTransaction(NSLOCTEXT("TurboMCP", "ReleaseTestAssets", "Release the assets of a test"));
	}
	UAssetEditorSubsystem* const Editors = GEditor != nullptr ? GEditor->GetEditorSubsystem<UAssetEditorSubsystem>() : nullptr;
	for (UPackage* Package : NewPackages())
	{
		UE_LOG(LogTurboMCP, Log, TEXT("Test asset released: %s"), *Package->GetName());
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
