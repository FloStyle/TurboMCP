// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPTestAssets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/AutomationTest.h"
#include "Misc/PackageName.h"
#include "ScopedTransaction.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPTestAssetsTest, "TurboMCP.Workflow.TestAssets",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPTestAssetsTest::RunTest(const FString& Parameters)
{
	const FString Prefix = TEXT("/Game/Tests/TestAssets_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	auto Make = [&Prefix](const TCHAR* Name)
	{
		return FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), CreatePackage(*(Prefix + Name)), Name, BPTYPE_Normal,
			UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	};
	const FTurboMCPTestAssets Outer;
	UBlueprint* const Earlier = Make(TEXT("Earlier"));
	UBlueprint* Clean = nullptr;
	UBlueprint* Saved = nullptr;
	const FString File = FPackageName::LongPackageNameToFilename(Prefix + TEXT("Saved"), FPackageName::GetAssetPackageExtension());
	{
		const FTurboMCPTestAssets Inner;
		TestEqual(TEXT("an asset of an earlier test is not reported"), Inner.NewPackages().Num(), 0);
		Clean = Make(TEXT("Clean"));
		{
			const FScopedTransaction Transaction(NSLOCTEXT("TurboMCPTest", "TestAssets", "Test assets"));
			Clean->Modify();
		}
		TestTrue(TEXT("the undo buffer holds the Blueprint"), GEditor->Trans->GetQueueLength() > 0);
		Clean->GetPackage()->SetDirtyFlag(false);
		Saved = Make(TEXT("Saved"));
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		TestTrue(TEXT("the file is saved"), UPackage::SavePackage(Saved->GetPackage(), Saved, *File, SaveArgs));
		const TArray<UPackage*> Leaks = Inner.NewPackages();
		TestTrue(TEXT("a clean asset is reported"), Leaks.Contains(Clean->GetPackage()));
		TestTrue(TEXT("a saved asset is reported"), Leaks.Contains(Saved->GetPackage()));
		TestEqual(TEXT("each asset is reported once"), Leaks.Num(), 2);
	}
	TestEqual(TEXT("the undo buffer is empty"), GEditor->Trans->GetQueueLength(), 0);
	TestFalse(TEXT("the clean Blueprint is released"), IsValid(Clean));
	TestFalse(TEXT("the saved Blueprint is released"), IsValid(Saved));
	TestFalse(TEXT("the file is deleted"), IFileManager::Get().FileExists(*File));
	TestTrue(TEXT("the asset of the earlier test stays"), IsValid(Earlier));
	return !HasAnyErrors();
}
#endif
