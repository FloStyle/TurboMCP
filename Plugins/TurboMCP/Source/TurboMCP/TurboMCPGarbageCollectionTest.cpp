// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

// The creation and the release of assets that own a class or that own data of a class. See docs/architecture.md, ARC10.
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPTestAssets.h"
#include "TurboMCPTransactionGuard.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/UserDefinedEnum.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/StructureEditorUtils.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "ScopedTransaction.h"
#include "StructUtils/UserDefinedStruct.h"
#include "Templates/Function.h"
#include "Templates/UnrealTemplate.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UnrealType.h"
#include "UObject/WeakObjectPtr.h"
#include "UserDefinedStructure/UserDefinedStructEditorData.h"

DEFINE_LOG_CATEGORY_STATIC(LogTurboMCPGarbageTest, Log, All);

namespace TurboMCPGarbageCollectionTest
{
	FString NewPath(const TCHAR* Name)
	{
		return FString(TEXT("/Game/Tests/")) + Name + TEXT("_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	}

	template <typename T>
	T* FindAsset(const FString& Path)
	{
		return FindObject<T>(nullptr, *(Path + TEXT(".") + FPackageName::GetLongPackageAssetName(Path)));
	}

	UBlueprint* MakeBlueprint()
	{
		const FString Path = NewPath(TEXT("BP_Garbage"));
		return FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), CreatePackage(*Path),
			FName(*FPackageName::GetLongPackageAssetName(Path)), BPTYPE_Normal,
			UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	}

	/**
	 * Releases an unsaved Blueprint and keeps the undo buffer. The next collection removes it when no undo step refers to it.
	 * FTurboMCPTestAssets also resets the undo buffer, which removes the state that these tests need.
	 */
	void Release(UBlueprint& Blueprint)
	{
		FAssetRegistryModule::AssetDeleted(&Blueprint);
		Blueprint.ClearFlags(RF_Public | RF_Standalone);
		// The start of a play session compiles each live Blueprint that is not up to date.
		Blueprint.Status = BS_UpToDate;
		Blueprint.GetPackage()->SetDirtyFlag(false);
	}

	/**
	 * Runs one call as a host with an undo capture does, then undoes the capture and runs the check.
	 * A control calls the engine without a tool. It proves that the undo breaks the result of an unprotected call.
	 */
	void RunCapturedAndUndo(FAutomationTestBase& Test, const TCHAR* Label, TFunctionRef<FString()> Call, TFunctionRef<bool()> IsComplete, bool bControl = false)
	{
		// A creation can collect garbage, and the editor keeps only the installed buffer alive.
		const TStrongObjectPtr<UTransactor> EditorBuffer(GEditor->Trans.Get());
		const TStrongObjectPtr<UTransBuffer> Capture(NewObject<UTransBuffer>(GetTransientPackage()));
		Capture->Initialize(8 * 1024 * 1024);
		TGuardValue<TObjectPtr<UTransactor>> Installed(GEditor->Trans, Capture.Get());
		{
			TurboMCPTransactionGuard::FScopedHostCapture Host(Capture.Get());
			Capture->Begin(TEXT("TurboMCPGarbageCollectionTest"), FText::FromString(TEXT("Host capture")));
			const FString Answer = Call();
			Capture->End();
			Test.AddInfo(FString(Label) + TEXT(": ") + Answer);
			Test.TestTrue(FString(Label) + TEXT(" succeeds inside a host capture"), !Answer.Contains(TEXT("error:")) && !Answer.Contains(TEXT("refused")));
		}
		Test.TestTrue(FString(Label) + TEXT(": the result is complete before the host undo"), IsComplete());
		const bool bUndone = Capture->CanUndo() && Capture->Undo();
		const bool bComplete = IsComplete();
		Test.TestTrue(FString::Printf(TEXT("%s: the result is %s after the host undo (undo applied=%d)"), Label, bControl ? TEXT("broken") : TEXT("complete"), bUndone), bComplete != bControl);
		// A collection with a garbage Blueprint and a live class can stop the editor, so a failed case restores the objects.
		if (!bComplete && bUndone) Capture->Redo();
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPStructCreationUndoTest,
	"TurboMCP.GarbageCollection.StructCreationUndo", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPStructCreationUndoTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGarbageCollectionTest;
	if (!TestNotNull(TEXT("Editor"), GEditor)) return false;
	const FTurboMCPTestAssets Assets;
	const FString Path = NewPath(TEXT("S_UndoCreate"));
	auto IsComplete = [&Path]
	{
		const UUserDefinedStruct* Struct = FindAsset<UUserDefinedStruct>(Path);
		if (!IsValid(Struct) || !IsValid(Struct->EditorData) || Struct->Status != UDSS_UpToDate) return false;
		int32 Compiled = 0;
		for (TFieldIterator<FProperty> It(Struct); It; ++It) ++Compiled;
		const TArray<FStructVariableDescription>& Fields = FStructureEditorUtils::GetVarDesc(Struct);
		return Compiled == 2 && Fields.Num() == 2 && Fields[0].FriendlyName == TEXT("Count") && Fields[0].DefaultValue == TEXT("3")
			&& Fields[1].FriendlyName == TEXT("Label");
	};
	RunCapturedAndUndo(*this, TEXT("StructNew"),
		[&] { return UTurboMCPEditToolset::EditTurboMCPStructNew(Path, TEXT("Count: int, default=3, Label: string, default=Ready")); }, IsComplete);
	UUserDefinedStruct* Struct = FindAsset<UUserDefinedStruct>(Path);
	if (!TestNotNull(TEXT("StructNew makes a struct"), Struct)) return false;
	// The engine reads the field data without a null check, so a failed case stops here.
	if (HasAnyErrors()) return false;

	CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
	if (!TestTrue(TEXT("The struct is complete after a collection"), IsComplete())) return false;
	const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPStructFields(Path, TEXT("Added: int, default=4"));
	AddInfo(Preview);
	TestTrue(TEXT("The TurboMCP reader reads the struct"), Preview.StartsWith(TEXT("preview:")));
	const FString Edited = UTurboMCPEditToolset::EditTurboMCPStructFields(Path, TEXT("Added: int, default=4"));
	AddInfo(Edited);
	TestTrue(TEXT("The struct accepts an edit"), Edited.StartsWith(TEXT("changed:")) && FStructureEditorUtils::GetVarDesc(Struct).Num() == 3);
	TestTrue(TEXT("The editor undoes that edit"), GEditor->UndoTransaction() && IsComplete());
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCreationUndoTest,
	"TurboMCP.GarbageCollection.CreationUndo", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCreationUndoTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGarbageCollectionTest;
	if (!TestNotNull(TEXT("Editor"), GEditor)) return false;
	const FTurboMCPTestAssets Assets;

	auto CheckBlueprint = [this](const TCHAR* Label, const FString& Path, TFunctionRef<FString()> Create)
	{
		RunCapturedAndUndo(*this, Label, Create, [&Path]
		{
			const UBlueprint* Blueprint = FindAsset<UBlueprint>(Path);
			return IsValid(Blueprint) && IsValid(Blueprint->GeneratedClass) && Blueprint->GeneratedClass->ClassGeneratedBy == Blueprint;
		});
	};
	UBlueprint* Control = nullptr;
	RunCapturedAndUndo(*this, TEXT("Control: engine creation"), [&Control] { Control = MakeBlueprint(); return FString(); },
		[&Control] { return Control == nullptr || IsValid(Control) || !IsValid(Control->GeneratedClass); }, true);
	const FString ActorPath = NewPath(TEXT("BP_UndoCreate"));
	CheckBlueprint(TEXT("BlueprintCreate"), ActorPath, [&] { return UTurboMCPEditToolset::EditTurboMCPBlueprintCreate(TEXT("/Script/Engine.Actor"), ActorPath); });
	const FString NewWidgetPath = NewPath(TEXT("WBP_UndoCreate"));
	CheckBlueprint(TEXT("BlueprintCreate of a widget"), NewWidgetPath, [&] { return UTurboMCPEditToolset::EditTurboMCPBlueprintCreate(TEXT("/Script/UMG.UserWidget"), NewWidgetPath); });
	const FString LibraryPath = NewPath(TEXT("BFL_UndoCreate"));
	CheckBlueprint(TEXT("FunctionLibraryCreate"), LibraryPath, [&] { return UTurboMCPEditToolset::EditTurboMCPFunctionLibraryCreate(LibraryPath); });

	const FString SourcePath = NewPath(TEXT("BP_UndoSource"));
	UTurboMCPEditToolset::EditTurboMCPBlueprintCreate(TEXT("/Script/Engine.Actor"), SourcePath);
	if (UBlueprint* Source = FindAsset<UBlueprint>(SourcePath); TestNotNull(TEXT("Source Blueprint"), Source))
	{
		const FString CopyPath = NewPath(TEXT("BP_UndoCopy"));
		CheckBlueprint(TEXT("AssetDuplicate of a Blueprint"), CopyPath, [&] { return UTurboMCPEditToolset::EditTurboMCPAssetDuplicate(Source->GetPathName(), CopyPath); });
		RunCapturedAndUndo(*this, TEXT("BlueprintReparent"), [&]
		{
			const FString Parent = TEXT("/Script/Engine.Pawn");
			return UTurboMCPEditToolset::EditTurboMCPBlueprintReparent(Source->GetPathName(), Parent, TEXT("/Script/Engine.Actor"),
				TEXT("reparent ") + Source->GetPathName() + TEXT(" to ") + Parent + TEXT(" and compile"));
		}, [Source] { return Source->ParentClass == APawn::StaticClass() && Source->GeneratedClass->GetSuperClass() == APawn::StaticClass(); });
	}

	// A full compile replaces each placed actor of the Blueprint, and the undo record would hold the replacement.
	const FString PlacedPath = NewPath(TEXT("BP_UndoPlaced"));
	UTurboMCPEditToolset::EditTurboMCPBlueprintCreate(TEXT("/Script/Engine.Actor"), PlacedPath);
	UBlueprint* Placed = FindAsset<UBlueprint>(PlacedPath);
	UWorld* World = GEditor->GetEditorWorldContext().World();
	if (!TestNotNull(TEXT("Placed Blueprint"), Placed) || !TestNotNull(TEXT("Editor world"), World)) return false;
	const bool bLevelDirty = World->GetPackage()->IsDirty();
	ON_SCOPE_EXIT { World->GetPackage()->SetDirtyFlag(bLevelDirty); };
	auto CheckPlaced = [&](const TCHAR* Label, TFunctionRef<FString()> Compile, bool bControl)
	{
		UClass* const Class = Placed->GeneratedClass;
		World->SpawnActor<AActor>(Class);
		RunCapturedAndUndo(*this, Label, Compile, [World, Class] { return static_cast<bool>(TActorIterator<AActor>(World, Class)); }, bControl);
		for (TActorIterator<AActor> It(World, Class); It; ++It) World->DestroyActor(*It, false, false);
	};
	CheckPlaced(TEXT("Control: engine compile with a placed actor"), [&] { FKismetEditorUtilities::CompileBlueprint(Placed); return FString(); }, true);
	CheckPlaced(TEXT("Compile with a placed actor"), [&] { return UTurboMCPEditToolset::EditTurboMCPCompile(Placed->GetPathName()); }, false);

	const FString StructPath = NewPath(TEXT("S_UndoSource"));
	UTurboMCPEditToolset::EditTurboMCPStructNew(StructPath, TEXT("Count: int, default=3"));
	const FString StructCopyPath = NewPath(TEXT("S_UndoCopy"));
	RunCapturedAndUndo(*this, TEXT("AssetDuplicate of a struct"),
		[&] { return UTurboMCPEditToolset::EditTurboMCPAssetDuplicate(StructPath + TEXT(".") + FPackageName::GetLongPackageAssetName(StructPath), StructCopyPath); }, [&]
	{
		const UUserDefinedStruct* Copy = FindAsset<UUserDefinedStruct>(StructCopyPath);
		return IsValid(Copy) && IsValid(Copy->EditorData) && FStructureEditorUtils::GetVarDesc(Copy).Num() == 1;
	});

	const FString EnumPath = NewPath(TEXT("E_UndoCreate"));
	RunCapturedAndUndo(*this, TEXT("EnumAdd"), [&] { return UTurboMCPEditToolset::EditTurboMCPEnumAdd(EnumPath, TEXT("Red, Green=Dark Green")); }, [&]
	{
		const UUserDefinedEnum* Enum = FindAsset<UUserDefinedEnum>(EnumPath);
		return IsValid(Enum) && Enum->NumEnums() == 3 && !Enum->GetDisplayNameTextByIndex(1).IsEmpty();
	});
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPTemporaryReleaseTest,
	"TurboMCP.GarbageCollection.TemporaryRelease", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPTemporaryReleaseTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGarbageCollectionTest;
	if (!TestNotNull(TEXT("Editor"), GEditor)) return false;
	UBlueprint* Blueprint = MakeBlueprint();
	if (!TestNotNull(TEXT("Blueprint"), Blueprint)) return false;
	{
		const FScopedTransaction Transaction(FText::FromString(TEXT("TurboMCP garbage test")));
		Blueprint->Modify();
		// The engine drops an undo step without a change.
		Blueprint->BlueprintDescription = TEXT("Changed");
	}
	const TWeakObjectPtr<UBlueprint> WeakBlueprint(Blueprint);
	const TWeakObjectPtr<UClass> WeakClass(Blueprint->GeneratedClass);
	Release(*Blueprint);
	Blueprint = nullptr;

	CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
	TestTrue(TEXT("The undo buffer keeps a complete Blueprint"),
		WeakBlueprint.IsValid() && WeakClass.IsValid() && WeakClass->ClassGeneratedBy == WeakBlueprint.Get());

	GEditor->ResetTransaction(FText::FromString(TEXT("TurboMCP garbage test")));
	CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
	TestFalse(TEXT("The collection removes the Blueprint after the undo reset"), WeakBlueprint.IsValid(true));
	TestFalse(TEXT("The collection removes the class after the undo reset"), WeakClass.IsValid(true));
	return !HasAnyErrors();
}

// The old release can stop the editor, so this case runs only with -TurboMCPGarbageRace=old or =new, in a separate
// process. Tools/test-garbage-race.py starts it.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPGarbageRaceTest,
	"TurboMCP.GarbageCollection.ReleaseRace", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPGarbageRaceTest::RunTest(const FString& Parameters)
{
	using namespace TurboMCPGarbageCollectionTest;
	FString Mode;
	if (!FParse::Value(FCommandLine::Get(), TEXT("TurboMCPGarbageRace="), Mode))
	{
		AddInfo(TEXT("Not started: this case needs -TurboMCPGarbageRace=old or =new in a separate process."));
		return true;
	}
	const bool bOld = Mode == TEXT("old");
	constexpr int32 Rounds = 200;
	constexpr int32 Count = 50;

	// A crash dump shows the address of the slot. These offsets identify the member.
	auto LogOffset = [](const UClass* Class, const TCHAR* Name)
	{
		const FProperty* Property = FindFProperty<FProperty>(Class, Name);
		UE_LOG(LogTurboMCPGarbageTest, Display, TEXT("offset %s = 0x%x"), Name, Property ? Property->GetOffset_ForGC() : -1);
	};
	LogOffset(UStruct::StaticClass(), TEXT("SuperStruct"));
	LogOffset(UClass::StaticClass(), TEXT("ClassGeneratedBy"));
	LogOffset(UClass::StaticClass(), TEXT("ClassDefaultObject"));

	int32 Collections = 0;
	const FDelegateHandle Handle = FCoreUObjectDelegates::GetPostGarbageCollect().AddLambda([&Collections] { ++Collections; });
	ON_SCOPE_EXIT { FCoreUObjectDelegates::GetPostGarbageCollect().Remove(Handle); };
	const TStrongObjectPtr<UBlueprint> Other(MakeBlueprint());
	if (!TestNotNull(TEXT("Second Blueprint"), Other.Get())) return false;
	int32 Cleared = 0;
	int32 Left = 0;
	TArray<TWeakObjectPtr<UBlueprint>> Blueprints;
	TArray<TWeakObjectPtr<UClass>> Classes;
	Blueprints.Reserve(Count);
	Classes.Reserve(Count);
	for (int32 Round = 0; Round < Rounds; ++Round)
	{
		Blueprints.Reset();
		Classes.Reset();
		for (int32 Index = 0; Index < Count; ++Index)
		{
			UBlueprint* Blueprint = MakeBlueprint();
			Blueprints.Add(Blueprint);
			Classes.Add(Blueprint->GeneratedClass);
		}
		{
			const FScopedTransaction Transaction(FText::FromString(TEXT("TurboMCP garbage race")));
			for (const TWeakObjectPtr<UBlueprint>& Blueprint : Blueprints)
			{
				Blueprint->Modify();
				Blueprint->BlueprintDescription = TEXT("Changed");
			}
		}
		for (const TWeakObjectPtr<UBlueprint>& Weak : Blueprints)
		{
			UBlueprint* Blueprint = Weak.Get();
			Release(*Blueprint);
			// Tools/test-garbage-marks.py permits only this block.
			if (bOld)
			{
				Blueprint->MarkAsGarbage();
				Blueprint->GetPackage()->MarkAsGarbage();
			}
		}
		// The compile of another Blueprint starts the collection, as in each recorded crash.
		const int32 Before = Collections;
		FBlueprintEditorUtils::MarkBlueprintAsModified(Other.Get());
		FKismetEditorUtilities::CompileBlueprint(Other.Get());
		const int32 InCompile = Collections - Before;
		for (const TWeakObjectPtr<UClass>& Class : Classes)
		{
			Cleared += Class.IsValid() && Class->ClassGeneratedBy == nullptr ? 1 : 0;
		}
		GEditor->ResetTransaction(FText::FromString(TEXT("TurboMCP garbage race")));
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		for (const TWeakObjectPtr<UBlueprint>& Blueprint : Blueprints) Left += Blueprint.IsValid(true) ? 1 : 0;
		UE_LOG(LogTurboMCPGarbageTest, Display, TEXT("race mode=%s round=%d collections_in_compile=%d cleared=%d left=%d"), *Mode, Round + 1, InCompile, Cleared, Left);
		if (InCompile == 0)
		{
			AddError(TEXT("The compile started no collection, so the case proves nothing."));
			break;
		}
	}
	Release(*Other.Get());
	TestEqual(TEXT("No Blueprint stays after the undo reset"), Left, 0);
	if (!bOld) TestEqual(TEXT("No live class loses its Blueprint"), Cleared, 0);
	UE_LOG(LogTurboMCPGarbageTest, Display, TEXT("race finished mode=%s rounds=%d count=%d cleared=%d left=%d errors=%d"), *Mode, Rounds, Count, Cleared, Left, HasAnyErrors());
	return !HasAnyErrors();
}
#endif
