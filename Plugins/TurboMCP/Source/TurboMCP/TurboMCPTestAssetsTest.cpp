// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPTestAssets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "AutomationTestExcludelist.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "Misc/PackageName.h"
#include "Misc/ScopeExit.h"
#include "ScopedTransaction.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/WeakObjectPtr.h"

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
			Clean->BlueprintDescription = TEXT("The buffer drops a transaction without a change");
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
	TestFalse(TEXT("the clean Blueprint is released"), Clean->IsAsset());
	TestFalse(TEXT("the saved Blueprint is released"), Saved->IsAsset());
	TestTrue(TEXT("the play start skips the released Blueprints"), Clean->IsUpToDate() && Saved->IsUpToDate());
	TestEqual(TEXT("only the asset of the earlier test is live"), Outer.NewPackages().Num(), 1);
	const TWeakObjectPtr<UBlueprint> Released[] = { Clean, Saved };
	const TWeakObjectPtr<UClass> Classes[] = { Clean->GeneratedClass.Get(), Clean->SkeletonGeneratedClass.Get(), Saved->GeneratedClass.Get() };
	CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
	for (const TWeakObjectPtr<UBlueprint>& Blueprint : Released)
	{
		TestFalse(TEXT("a collection removes the released Blueprint"), Blueprint.IsValid(true));
	}
	for (const TWeakObjectPtr<UClass>& Class : Classes)
	{
		TestFalse(TEXT("a collection removes the class of the released Blueprint"), Class.IsValid(true));
	}
	TestFalse(TEXT("the file is deleted"), IFileManager::Get().FileExists(*File));
	TestTrue(TEXT("the asset of the earlier test stays"), IsValid(Earlier));

	// In the project of a user, the release does nothing and the session skips the tests.
	UAutomationTestExcludelist* const Exclusions = UAutomationTestExcludelist::Get();
	TurboMCPTestProject::SkipTests();
	TestFalse(TEXT("the test project runs the tests"), Exclusions->IsTestExcluded(GetTestFullName()));
	TOptional<FTurboMCPTestAssets> Foreign{InPlace};
	UBlueprint* const Kept = Make(TEXT("Kept"));
	const FString KeptFile = FPackageName::LongPackageNameToFilename(Prefix + TEXT("Kept"), FPackageName::GetAssetPackageExtension());
	FSavePackageArgs KeptArgs;
	KeptArgs.TopLevelFlags = RF_Public | RF_Standalone;
	TestTrue(TEXT("the file of the user is saved"), UPackage::SavePackage(Kept->GetPackage(), Kept, *KeptFile, KeptArgs));
	{
		const FScopedTransaction Transaction(NSLOCTEXT("TurboMCPTest", "KeptAsset", "Edit of the user"));
		Kept->Modify();
		Kept->BlueprintDescription = TEXT("The buffer drops a transaction without a change");
	}
	const int32 UndoSteps = GEditor->Trans->GetQueueLength();
	TestTrue(TEXT("the user has an undo step"), UndoSteps > 0);
	{
		const FString Project = FApp::GetProjectName();
		FApp::SetProjectName(TEXT("ProjectOfTheUser"));
		ON_SCOPE_EXIT { FApp::SetProjectName(*Project); };
		Foreign.Reset();
		TurboMCPTestProject::SkipTests();
		FName Reason;
		TestTrue(TEXT("another project skips the tests"), Exclusions->IsTestExcluded(GetTestFullName(), {}, &Reason, nullptr));
		TestTrue(TEXT("the reason names the test project"), Reason.ToString().Contains(TEXT("TurboMCPTest")));
		TestFalse(TEXT("the tests of the user run"), Exclusions->IsTestExcluded(TEXT("TurboMCPGame.Test")));
		TurboMCPTestProject::AllowTests();
		TestFalse(TEXT("the exclusion ends with the session"), Exclusions->IsTestExcluded(GetTestFullName()));

		FAutomationTestExcludelistEntry OtherPlatform;
		OtherPlatform.Platforms.Add(TEXT("OtherPlatform"));
		OtherPlatform.Reason = TEXT("Reason of the user");
		Exclusions->AddToExcludeTest(TEXT("TurboMCP"), OtherPlatform);
		ON_SCOPE_EXIT { Exclusions->RemoveFromExcludeTest(TEXT("TurboMCP")); };
		TestFalse(TEXT("the exclusion of the user is for another platform"), Exclusions->IsTestExcluded(GetTestFullName(), {}, nullptr, nullptr));
		TurboMCPTestProject::SkipTests();
		TestTrue(TEXT("the tests are skipped on this platform also"), Exclusions->IsTestExcluded(GetTestFullName(), {}, nullptr, nullptr));
		TurboMCPTestProject::AllowTests();
		const FAutomationTestExcludelistEntry* const Restored = Exclusions->GetExcludeTestEntry(TEXT("TurboMCP"));
		TestTrue(TEXT("the exclusion of the user is back"), Restored && Restored->Reason == OtherPlatform.Reason && Restored->Platforms.Contains(TEXT("OtherPlatform")));
	}
	TestEqual(TEXT("the undo steps of the user stay"), GEditor->Trans->GetQueueLength(), UndoSteps);
	TestTrue(TEXT("the asset of the user stays"), Kept->IsAsset());
	TestTrue(TEXT("the file of the user stays"), IFileManager::Get().FileExists(*KeptFile));
	return !HasAnyErrors();
}
#endif
