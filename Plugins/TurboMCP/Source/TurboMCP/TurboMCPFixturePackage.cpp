// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPFixturePackage.h"

#include "HAL/FileManager.h"
#include "Logging.h"
#include "Misc/App.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/StringOutputDevice.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

bool TurboMCPFixturePackage::IsTestProject()
{
	if (FCString::Stricmp(FApp::GetProjectName(), TEXT("TurboMCPTest")) == 0)
	{
		return true;
	}
	UE_LOG(LogTurboMCP, Error,
		TEXT("TurboMCP: this developer commandlet runs only in the TurboMCPTest project, not in '%s'. Nothing was changed."),
		FApp::GetProjectName());
	return false;
}

bool TurboMCPFixturePackage::Save(UPackage& Package, UObject* Asset, FString& OutFileName, FString& OutWhy)
{
	OutWhy.Reset();
	FString RelativePath = Package.GetName();
	if (!RelativePath.RemoveFromStart(TEXT("/Game/")))
	{
		OutWhy = FString::Printf(TEXT("%s is not below /Game"), *Package.GetName());
		return false;
	}
	// `FPackageName::LongPackageNameToFilename` gives a path relative to the engine directory in a
	// commandlet, and the save of that path fails.
	OutFileName = FPaths::ConvertRelativePathToFull(FPaths::ProjectContentDir()) / RelativePath
		+ (Package.ContainsMap() ? FPackageName::GetMapPackageExtension() : FPackageName::GetAssetPackageExtension());
	const FString TempFileName = OutFileName + TEXT(".writing");

	Package.MarkPackageDirty();
	// `UPackage::SavePackage` refuses a package that has a file on disk and is not marked as fully loaded.
	// The commandlet made the package in memory, so the process holds all of its content.
	Package.MarkAsFullyLoaded();

	// The default error device is `GError`, which stops the process on a failed save. `SAVE_NoError`
	// removes the reason of the failure.
	FStringOutputDevice SaveErrors;
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.Error = &SaveErrors;
	if (!UPackage::SavePackage(&Package, Asset, *TempFileName, SaveArgs))
	{
		IFileManager::Get().Delete(*TempFileName, /*bRequireExists=*/false, /*bEvenReadOnly=*/false, /*bQuiet=*/true);
		OutWhy = FString::Printf(TEXT("could not save %s, so an existing file was not changed. %s"), *OutFileName, *SaveErrors);
		return false;
	}
	if (!IFileManager::Get().Move(*OutFileName, *TempFileName))
	{
		OutWhy = FString::Printf(TEXT("saved %s but could not replace %s with it"), *TempFileName, *OutFileName);
		return false;
	}
	return true;
}
