// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Misc/AutomationTest.h"

#include "Curves/CurveFloat.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/ScopeExit.h"
#include "UObject/Package.h"

#include "TurboMCPFixturePackage.h"
#include "TurboMCPTestAssets.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTurboMCPFixturePackageTest,
	"TurboMCP.Workflow.FixturePackage",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPFixturePackageTest::RunTest(const FString& Parameters)
{
	const FTurboMCPTestAssets TestAssets;
	if (!TestTrue(TEXT("the open project is the test project"), TurboMCPFixturePackage::IsTestProject()))
	{
		return false;
	}
	const FString Name = TEXT("FixturePackage_") + FGuid::NewGuid().ToString();
	UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/") + Name));
	UCurveFloat* Curve = NewObject<UCurveFloat>(Package, *Name, RF_Public | RF_Standalone);

	IFileManager& Files = IFileManager::Get();
	FString FileName;
	FString Why;
	ON_SCOPE_EXIT
	{
		Files.Delete(*FileName, false, /*bEvenReadOnly=*/true, true);
		Curve->ClearFlags(RF_Public | RF_Standalone);
		Package->SetDirtyFlag(false);
	};
	if (!TestTrue(TEXT("the first save writes the file"), TurboMCPFixturePackage::Save(*Package, Curve, FileName, Why)))
	{
		AddError(Why);
		return false;
	}
	TArray64<uint8> Before;
	TestTrue(TEXT("the file exists"), FFileHelper::LoadFileToArray(Before, *FileName) && Before.Num() > 0);

	// The engine refuses to replace a read-only file.
	IPlatformFile& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();
	PlatformFile.SetReadOnly(*FileName, true);
	AddExpectedMessagePlain(TEXT("as it is read only"), ELogVerbosity::Error, EAutomationExpectedMessageFlags::Contains, 1);
	AddExpectedMessagePlain(TEXT("Error saving"), ELogVerbosity::Error, EAutomationExpectedMessageFlags::Contains, 1);
	Curve->FloatCurve.AddKey(1.0f, 2.0f);
	FString Ignored;
	TestFalse(TEXT("a blocked save reports a failure"), TurboMCPFixturePackage::Save(*Package, Curve, Ignored, Why));
	TestTrue(TEXT("the reason names the file"), Why.Contains(Name));
	TArray64<uint8> After;
	TestTrue(TEXT("a failed save keeps the old file"), FFileHelper::LoadFileToArray(After, *FileName) && After == Before);

	PlatformFile.SetReadOnly(*FileName, false);
	TestTrue(TEXT("a second save replaces the file"), TurboMCPFixturePackage::Save(*Package, Curve, Ignored, Why));
	TestTrue(TEXT("the file has the new content"), FFileHelper::LoadFileToArray(After, *FileName) && After != Before);

	const FString MapName = Name + TEXT("_Map");
	UPackage* MapPackage = CreatePackage(*(TEXT("/Game/Tests/") + MapName));
	UWorld* World = UWorld::CreateWorld(EWorldType::Inactive, /*bInformEngineOfWorld=*/false, *MapName, MapPackage);
	World->SetFlags(RF_Public | RF_Standalone);
	FString MapFileName;
	TestTrue(TEXT("a map package saves"), TurboMCPFixturePackage::Save(*MapPackage, World, MapFileName, Why));
	TestTrue(TEXT("a map package has the map extension"), MapFileName.EndsWith(TEXT(".umap")) && Files.FileExists(*MapFileName));
	Files.Delete(*MapFileName, false, false, true);
	World->ClearFlags(RF_Public | RF_Standalone);
	World->DestroyWorld(/*bInformEngineOfWorld=*/false);
	MapPackage->SetDirtyFlag(false);
	return true;
}

#endif
