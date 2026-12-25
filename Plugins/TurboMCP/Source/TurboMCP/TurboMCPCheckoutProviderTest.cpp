// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Tools/TurboMCPToolsets.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Features/IModularFeatures.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "InputAction.h"
#include "ISourceControlLabel.h"
#include "ISourceControlModule.h"
#include "ISourceControlProvider.h"
#include "ISourceControlRevision.h"
#include "ISourceControlState.h"
#include "Misc/AutomationTest.h"
#include "Misc/PackageName.h"
#include "Misc/ScopeExit.h"
#include "Misc/SecureHash.h"
#include "SourceControlOperations.h"
#include "Textures/SlateIcon.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/SNullWidget.h"

namespace
{
const FName ProviderFeature(TEXT("SourceControl"));
const TCHAR* const LockedByOther = TEXT("fake provider: the file is locked by another user");

class FFakeState final : public ISourceControlState
{
public:
	FFakeState(const FString& InFilename, bool bInCheckedOut) : Filename(InFilename), bCheckedOut(bInCheckedOut) {}
	virtual int32 GetHistorySize() const override { return 0; }
	virtual TSharedPtr<ISourceControlRevision, ESPMode::ThreadSafe> GetHistoryItem(int32) const override { return nullptr; }
	virtual TSharedPtr<ISourceControlRevision, ESPMode::ThreadSafe> FindHistoryRevision(int32) const override { return nullptr; }
	virtual TSharedPtr<ISourceControlRevision, ESPMode::ThreadSafe> FindHistoryRevision(const FString&) const override { return nullptr; }
	virtual TSharedPtr<ISourceControlRevision, ESPMode::ThreadSafe> GetCurrentRevision() const override { return nullptr; }
#if SOURCE_CONTROL_WITH_SLATE
	virtual FSlateIcon GetIcon() const override { return FSlateIcon(); }
#endif
	virtual FText GetDisplayName() const override { return FText::GetEmpty(); }
	virtual FText GetDisplayTooltip() const override { return FText::GetEmpty(); }
	virtual const FString& GetFilename() const override { return Filename; }
	virtual const FDateTime& GetTimeStamp() const override { return TimeStamp; }
	virtual bool CanCheckIn() const override { return bCheckedOut; }
	virtual bool CanCheckout() const override { return !bCheckedOut; }
	virtual bool IsCheckedOut() const override { return bCheckedOut; }
	virtual bool IsCheckedOutOther(FString*) const override { return false; }
	virtual bool IsCheckedOutInOtherBranch(const FString&) const override { return false; }
	virtual bool IsModifiedInOtherBranch(const FString&) const override { return false; }
	virtual bool IsCheckedOutOrModifiedInOtherBranch(const FString&) const override { return false; }
	virtual TArray<FString> GetCheckedOutBranches() const override { return {}; }
	virtual FString GetOtherUserBranchCheckedOuts() const override { return FString(); }
	virtual bool GetOtherBranchHeadModification(FString&, FString&, int32&) const override { return false; }
	virtual bool IsCurrent() const override { return true; }
	virtual bool IsSourceControlled() const override { return true; }
	virtual bool IsAdded() const override { return false; }
	virtual bool IsDeleted() const override { return false; }
	virtual bool IsIgnored() const override { return false; }
	virtual bool CanEdit() const override { return bCheckedOut; }
	virtual bool CanDelete() const override { return bCheckedOut; }
	virtual bool IsUnknown() const override { return false; }
	virtual bool IsModified() const override { return false; }
	virtual bool CanAdd() const override { return false; }
	virtual bool CanRevert() const override { return bCheckedOut; }

private:
	FString Filename;
	FDateTime TimeStamp;
	bool bCheckedOut;
};

/** A provider with a lock command. It has no server, and it changes only the fixture file. */
class FFakeProvider final : public ISourceControlProvider
{
public:
	using ISourceControlProvider::Execute;
	using ISourceControlProvider::GetState;

	FString FixtureFile;
	bool bAccept = false;
	bool bCheckedOut = false;
	int32 Checkouts = 0;

	virtual void Init(bool) override {}
	virtual void Close() override {}
	virtual const FName& GetName() const override { return Name; }
	virtual FText GetStatusText() const override { return FText::GetEmpty(); }
	virtual TMap<EStatus, FString> GetStatus() const override { return {}; }
	virtual bool IsEnabled() const override { return true; }
	virtual bool IsAvailable() const override { return true; }
	virtual bool QueryStateBranchConfig(const FString&, const FString&) override { return false; }
	virtual void RegisterStateBranches(const TArray<FString>&, const FString&) override {}
	virtual int32 GetStateBranchIndex(const FString&) const override { return INDEX_NONE; }
	virtual bool GetStateBranchAtIndex(int32, FString&) const override { return false; }
	virtual ECommandResult::Type GetState(const TArray<FString>& Files, TArray<FSourceControlStateRef>& Out, EStateCacheUsage::Type) override
	{
		for (const FString& File : Files)
		{
			Out.Add(MakeShared<FFakeState, ESPMode::ThreadSafe>(File, bCheckedOut));
		}
		return ECommandResult::Succeeded;
	}
	virtual ECommandResult::Type GetState(const TArray<FSourceControlChangelistRef>&, TArray<FSourceControlChangelistStateRef>&, EStateCacheUsage::Type) override
	{
		return ECommandResult::Failed;
	}
	virtual TArray<FSourceControlStateRef> GetCachedStateByPredicate(TFunctionRef<bool(const FSourceControlStateRef&)>) const override { return {}; }
	virtual FDelegateHandle RegisterSourceControlStateChanged_Handle(const FSourceControlStateChanged::FDelegate&) override { return FDelegateHandle(); }
	virtual void UnregisterSourceControlStateChanged_Handle(FDelegateHandle) override {}
	virtual ECommandResult::Type Execute(const FSourceControlOperationRef& Operation, FSourceControlChangelistPtr, const TArray<FString>& Files,
		EConcurrency::Type, const FSourceControlOperationComplete&) override
	{
		if (Operation->GetName() != TEXT("CheckOut"))
		{
			return ECommandResult::Failed;
		}
		++Checkouts;
		if (!bAccept || Files.Num() != 1 || !FPaths::IsSamePath(Files[0], FixtureFile))
		{
			Operation->AddErrorMessge(FText::FromString(LockedByOther));
			return ECommandResult::Failed;
		}
		bCheckedOut = FPlatformFileManager::Get().GetPlatformFile().SetReadOnly(*FixtureFile, false);
		return bCheckedOut ? ECommandResult::Succeeded : ECommandResult::Failed;
	}
	virtual bool CanExecuteOperation(const FSourceControlOperationRef&) const override { return true; }
	virtual bool CanCancelOperation(const FSourceControlOperationRef&) const override { return false; }
	virtual void CancelOperation(const FSourceControlOperationRef&) override {}
	virtual TArray<TSharedRef<ISourceControlLabel>> GetLabels(const FString&) const override { return {}; }
	virtual TArray<FSourceControlChangelistRef> GetChangelists(EStateCacheUsage::Type) override { return {}; }
	virtual bool UsesLocalReadOnlyState() const override { return true; }
	virtual bool UsesChangelists() const override { return false; }
	virtual bool UsesUncontrolledChangelists() const override { return false; }
	virtual bool UsesCheckout() const override { return true; }
	virtual bool UsesFileRevisions() const override { return false; }
	virtual bool UsesSnapshots() const override { return false; }
	virtual bool UsesSoftRevertOnDelete() const override { return false; }
	virtual bool AllowsDiffAgainstDepot() const override { return false; }
	virtual TOptional<bool> HasChangesToSync() const override { return {}; }
	virtual TOptional<bool> HasChangesToCheckIn() const override { return {}; }
	virtual void Tick() override {}
#if SOURCE_CONTROL_WITH_SLATE
	virtual TSharedRef<SWidget> MakeSettingsWidget() const override { return SNullWidget::NullWidget; }
#endif

private:
	FName Name = TEXT("TurboMCPFake");
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCheckoutProviderTest, "TurboMCP.SourceControl.CheckoutProvider",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPCheckoutProviderTest::RunTest(const FString& Parameters)
{
	ISourceControlModule& Module = ISourceControlModule::Get();
	const FName NoProvider(TEXT("None"));
	// A selected provider can have a real server, so this test never replaces one.
	if (!TestEqual(TEXT("no source control provider is selected before the test"), Module.GetProvider().GetName(), NoProvider))
	{
		return false;
	}

	// The registry can see the write of the fixture after its deletion. The timing of the file watcher decides.
	AddExpectedMessage(TEXT("package was marked as deleted in editor, but has been modified on disk"), ELogVerbosity::Warning,
		EAutomationExpectedMessageFlags::Contains, -1, /*IsRegex=*/false);
	const FString Name = TEXT("Checkout_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	const FString PackageName = TEXT("/Game/Tests/") + Name;
	const FString Filename = FPaths::ConvertRelativePathToFull(
		FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension()));
	IPlatformFile& Files = FPlatformFileManager::Get().GetPlatformFile();
	UPackage* Package = CreatePackage(*PackageName);
	TStrongObjectPtr<UInputAction> Asset(NewObject<UInputAction>(Package, *Name, RF_Public | RF_Standalone));
	FAssetRegistryModule::AssetCreated(Asset.Get());
	FFakeProvider Provider;
	Provider.FixtureFile = Filename;
	ON_SCOPE_EXIT
	{
		if (Module.GetProvider().GetName() == Provider.GetName())
		{
			Module.SetProvider(NoProvider);
		}
		IModularFeatures::Get().UnregisterModularFeature(ProviderFeature, &Provider);
		Files.SetReadOnly(*Filename, false);
		IFileManager::Get().Delete(*Filename);
		FAssetRegistryModule::AssetDeleted(Asset.Get());
		Asset->ClearFlags(RF_Public | RF_Standalone);
		Package->SetDirtyFlag(false);
	};
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	const bool bSaved = UPackage::SavePackage(Package, Asset.Get(), *Filename, SaveArgs);
	IModularFeatures::Get().RegisterModularFeature(ProviderFeature, &Provider);
	if (!TestTrue(TEXT("the fixture file is saved and read-only"), bSaved && Files.SetReadOnly(*Filename, true)))
	{
		return false;
	}
	Module.SetProvider(Provider.GetName());
	const FMD5Hash Before = FMD5Hash::HashFile(*Filename);

	// Refused: the provider keeps the lock.
	Asset->bConsumeInput = !Asset->bConsumeInput;
	Package->SetDirtyFlag(true);
	const FString RefusedCheckout = UTurboMCPEditToolset::EditTurboMCPVcsCheckout(PackageName);
	AddInfo(RefusedCheckout);
	TestEqual(TEXT("the checkout tool issues one operation"), Provider.Checkouts, 1);
	TestTrue(TEXT("the checkout tool repeats the provider error"), RefusedCheckout.Contains(LockedByOther));
	TestTrue(TEXT("the checkout tool reports the failed operation"), RefusedCheckout.Contains(TEXT("Failed")));
	TestFalse(TEXT("the checkout tool claims no success"), RefusedCheckout.StartsWith(TEXT("changed:"))
		|| RefusedCheckout.Contains(TEXT("ECommandResult::Succeeded")));
	const FString RefusedSave = UTurboMCPEditToolset::EditTurboMCPSave(PackageName);
	AddInfo(RefusedSave);
	TestEqual(TEXT("the save issues one checkout"), Provider.Checkouts, 2);
	TestTrue(TEXT("the save repeats the provider error"), RefusedSave.Contains(LockedByOther));
	TestFalse(TEXT("the save claims no accepted checkout"), RefusedSave.Contains(TEXT("provider accepted the operation")));
	TestTrue(TEXT("the save reports the read-only file"), RefusedSave.Contains(TEXT("was not saved")));
	TestFalse(TEXT("the save claims no change"), RefusedSave.StartsWith(TEXT("changed:")));
	TestTrue(TEXT("the refused file is unchanged and read-only"),
		Before == FMD5Hash::HashFile(*Filename) && Files.IsReadOnly(*Filename));
	TestTrue(TEXT("the unsaved edit stays"), Package->IsDirty());

	// Accepted: the provider makes the file writable, and the same save then writes it.
	Provider.bAccept = true;
	const FString AcceptedSave = UTurboMCPEditToolset::EditTurboMCPSave(PackageName);
	AddInfo(AcceptedSave);
	TestEqual(TEXT("the accepted save issues one checkout"), Provider.Checkouts, 3);
	TestTrue(TEXT("the save reports the accepted checkout"), AcceptedSave.Contains(TEXT("provider accepted the operation")));
	TestTrue(TEXT("the save reports the write"), AcceptedSave.StartsWith(TEXT("changed:")));
	TestFalse(TEXT("the file changed on disk"), Before == FMD5Hash::HashFile(*Filename));

	// A file that is already checked out needs no second operation.
	const FString SecondSave = UTurboMCPEditToolset::EditTurboMCPSave(PackageName);
	AddInfo(SecondSave);
	TestEqual(TEXT("a checked out file gets no second checkout"), Provider.Checkouts, 3);
	TestTrue(TEXT("the reason for no operation is stated"), SecondSave.Contains(TEXT("ALREADY checked out")));
	return !HasAnyErrors();
}

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
