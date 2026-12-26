// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPUndoTestFixture.h"
#include "TurboMCPDataAssetSafetyFixture.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "GameFramework/Actor.h"
#include "Kismet2/StructureEditorUtils.h"
#include "Misc/PackageName.h"
#include "StructUtils/UserDefinedStruct.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"
#include "UserDefinedStructure/UserDefinedStructEditorData.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPUndoStructTest, "TurboMCP.Undo.Structs",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPUndoStructTest::RunTest(const FString& Parameters)
{
	using FTools = UTurboMCPEditToolset;
	FTurboMCPUndoTestFixture Fixture(*this);
	const FString Path = Fixture.PackagePath(TEXT("Struct"));
	AddInfo(FTools::EditTurboMCPStructNew(Path, TEXT("Count: int, default=3, Label: string, default=Name, Offset: vector")));
	UUserDefinedStruct* const Struct = FindObject<UUserDefinedStruct>(nullptr, *(Path + TEXT(".") + FPackageName::GetShortName(Path)));
	if (!TestNotNull(TEXT("Struct fixture"), Struct)) return false;
	Fixture.Own(Struct);

	// The descriptions are the source; the properties and the default values are what the struct compiler makes from them.
	const FTurboMCPUndoTestFixture::FCapture State = FTurboMCPUndoTestFixture::TextOf([Struct]
	{
		FString Result;
		for (const FStructVariableDescription& Field : FStructureEditorUtils::GetVarDesc(Struct))
		{
			Result += FString::Printf(TEXT("[%s %s %s %s %s %d default=%s tip=%s"), *Field.FriendlyName, *Field.VarName.ToString(), *Field.VarGuid.ToString(),
				*Field.Category.ToString(), *Field.SubCategoryObject.ToString(), int32(Field.ContainerType), *Field.DefaultValue, *Field.ToolTip);
			for (const TPair<FName, FString>& Pair : Field.MetaData)
			{
				Result += FString::Printf(TEXT(" %s=%s"), *Pair.Key.ToString(), *Pair.Value);
			}
			Result += TEXT("]");
		}
		const uint8* const Defaults = Struct->GetDefaultInstance();
		for (TFieldIterator<FProperty> It(Struct); It; ++It)
		{
			FString Value;
			It->ExportText_InContainer(0, Value, Defaults, nullptr, nullptr, PPF_None);
			Result += FString::Printf(TEXT("{%s %s %s}"), *It->GetName(), *It->GetCPPType(), *Value);
		}
		return Result;
	});
	const TPair<const TCHAR*, const TCHAR*> Cases[] = {
		{TEXT("StructFields add"), TEXT("Price: float, default=2")},
		{TEXT("StructFields type"), TEXT("Count: string")},
		{TEXT("StructFields default"), TEXT("Count: int, default=9")},
		{TEXT("StructFields metadata"), TEXT("Count: int, tooltip=Item count, category=Item")},
		{TEXT("StructFields move"), TEXT("move:Offset, above=Count")},
		{TEXT("StructFields remove"), TEXT("remove:Label")},
		{TEXT("StructFields list"), TEXT("Price: float, default=2, Count: int, default=9, move:Offset, above=Count, remove:Label")},
	};
	for (const TPair<const TCHAR*, const TCHAR*>& Case : Cases)
	{
		Fixture.Prove(Case.Key, State, [&] { return FTools::EditTurboMCPStructFields(Path, Case.Value); });
	}
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPUndoDataAssetTest, "TurboMCP.Undo.DataAssets",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPUndoDataAssetTest::RunTest(const FString& Parameters)
{
	FTurboMCPUndoTestFixture Fixture(*this);
	UTurboMCPDataAssetSafetyFixture* const Asset = NewObject<UTurboMCPDataAssetSafetyFixture>(Fixture.NewPackage(TEXT("DA_Undo")),
		TEXT("DA_Undo"), RF_Public | RF_Standalone | RF_Transactional);
	Fixture.Own(Asset);
	// The class is transient, and a transient asset does not dirty its package.
	Asset->ClearFlags(RF_Transient);
	const TStrongObjectPtr<UTurboMCPDataAssetSafetyFixture> KeyA(NewObject<UTurboMCPDataAssetSafetyFixture>());
	const TStrongObjectPtr<UTurboMCPDataAssetSafetyFixture> KeyB(NewObject<UTurboMCPDataAssetSafetyFixture>());
	UTurboMCPDataAssetSafetyChild* const ChildA = NewObject<UTurboMCPDataAssetSafetyChild>(Asset, NAME_None, RF_Transactional);
	UTurboMCPDataAssetSafetyChild* const ChildB = NewObject<UTurboMCPDataAssetSafetyChild>(Asset, NAME_None, RF_Transactional);
	Asset->Entries.Add(KeyA.Get(), ChildA);

	const FTurboMCPUndoTestFixture::FCapture State = FTurboMCPUndoTestFixture::TextOf([Asset]
	{
		auto Describe = [](const UTurboMCPDataAssetSafetyChild* Child)
		{
			return Child ? FString::Printf(TEXT("%s:%d:%d"), *Child->GetPathName(), Child->Number, IsValid(Child) ? 1 : 0) : FString(TEXT("none"));
		};
		FString Result = TEXT("child=") + Describe(Asset->Child);
		for (const TPair<UObject*, UTurboMCPDataAssetSafetyChild*>& Entry : Asset->Entries)
		{
			Result += FString::Printf(TEXT(";%s=%s"), *GetPathNameSafe(Entry.Key), *Describe(Entry.Value));
		}
		return Result;
	});
	const FString Path = Asset->GetPathName();
	auto Prove = [&](const TCHAR* Tool, const TCHAR* Property, const TCHAR* Operation, const FString& Key, const FString& Value)
	{
		Fixture.Prove(Tool, State, [&]
		{
			// Each edit needs the current revision.
			const FString Read = UTurboMCPReadToolset::ReadTurboMCPDataAssetProperty(Path, Property);
			return UTurboMCPEditToolset::EditTurboMCPDataAssetProperty(Path, Property, Operation, Key, Value, Fixture.Token(TEXT("\n") + Read, TEXT("\nrevision: ")));
		});
	};
	const FString Spec = TEXT("{\"class\":\"/Script/TurboMCP.TurboMCPDataAssetSafetyChild\",\"fields\":{\"Number\":\"17\"}}");
	Prove(TEXT("DataAssetProperty create_child"), TEXT("Child"), TEXT("create_child"), FString(), Spec);
	Prove(TEXT("DataAssetProperty create_child in a map"), TEXT("Entries"), TEXT("create_child"), KeyB->GetPathName(), Spec);
	Prove(TEXT("DataAssetProperty map_upsert add"), TEXT("Entries"), TEXT("map_upsert"), KeyB->GetPathName(), ChildB->GetPathName());
	Prove(TEXT("DataAssetProperty map_upsert replace"), TEXT("Entries"), TEXT("map_upsert"), KeyA->GetPathName(), ChildB->GetPathName());
	Prove(TEXT("DataAssetProperty child_set"), TEXT("Entries"), TEXT("child_set"), KeyA->GetPathName(), TEXT("{\"property\":\"Number\",\"value\":\"23\"}"));
	Asset->Child = ChildB;
	Prove(TEXT("DataAssetProperty set"), TEXT("Child.Number"), TEXT("set"), FString(), TEXT("42"));
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPUndoNoStepTest, "TurboMCP.Undo.NoStep",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// The help says that these edits leave no undo step. A step that undoes only a part of the edit would be worse than none.
bool FTurboMCPUndoNoStepTest::RunTest(const FString& Parameters)
{
	using FTools = UTurboMCPEditToolset;
	FTurboMCPUndoTestFixture Fixture(*this);
	UBlueprint* const Source = Fixture.NewBlueprint(AActor::StaticClass(), TEXT("BP_NoStep"));
	if (!Source) return false;
	const FString Asset = Source->GetPathName();
	const int32 StepsBefore = Fixture.Steps();
	auto Create = [&](const TCHAR* Tool, const TCHAR* Name, TFunctionRef<FString(const FString&)> Edit)
	{
		const FString Path = Fixture.PackagePath(Name);
		const FString Answer = Edit(Path);
		AddInfo(FString(Tool) + TEXT(": ") + Answer);
		UObject* const Created = FindObject<UObject>(nullptr, *(Path + TEXT(".") + FPackageName::GetShortName(Path)));
		if (TestNotNull(FString(Tool) + TEXT(" creates the asset"), Created)) Fixture.Own(Created);
		TestEqual(FString(Tool) + TEXT(" leaves no undo step"), Fixture.Steps(), StepsBefore);
	};
	Create(TEXT("EnumAdd"), TEXT("Enum"), [](const FString& Path) { return FTools::EditTurboMCPEnumAdd(Path, TEXT("Red,Green=Dark Green")); });
	Create(TEXT("StructNew"), TEXT("Struct"), [](const FString& Path) { return FTools::EditTurboMCPStructNew(Path, TEXT("Count: int, default=3, tooltip=Items, Label: string")); });
	Create(TEXT("BlueprintCreate"), TEXT("Actor"), [](const FString& Path) { return FTools::EditTurboMCPBlueprintCreate(TEXT("/Script/Engine.Actor"), Path); });
	Create(TEXT("BlueprintCreate widget"), TEXT("Widget"), [](const FString& Path) { return FTools::EditTurboMCPBlueprintCreate(TEXT("/Script/UMG.UserWidget"), Path); });
	Create(TEXT("FunctionLibraryCreate"), TEXT("Library"), [](const FString& Path) { return FTools::EditTurboMCPFunctionLibraryCreate(Path); });
	Create(TEXT("AssetDuplicate"), TEXT("Copy"), [&Asset](const FString& Path) { return FTools::EditTurboMCPAssetDuplicate(Asset, Path); });

	const FString Pawn = TEXT("/Script/Engine.Pawn");
	const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPBlueprintReparent(Asset, Pawn);
	const FString Reparented = FTools::EditTurboMCPBlueprintReparent(Asset, Pawn, AActor::StaticClass()->GetPathName(), Fixture.Token(Preview, TEXT("\nconfirmation: ")));
	TestTrue(TEXT("BlueprintReparent runs: ") + Reparented, Reparented.StartsWith(TEXT("changed")));
	TestEqual(TEXT("BlueprintReparent leaves no undo step"), Fixture.Steps(), StepsBefore);
	return !HasAnyErrors();
}
#endif
