// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPDataAssetValues.h"
#include "TurboMCPNameLength.h"
#include "TurboMCPValueFixture.h"
#include "UObject/UnrealType.h"

// R4 finding 3: the engine importer skips a bad struct member and stores null for an unresolved reference.
// Each part of the text that the engine does not store must give a refusal that names the part.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPValueImportTest,
    "TurboMCP.DataAsset.ImportedParts", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPValueImportTest::RunTest(const FString& Parameters)
{
    const UScriptStruct* Struct = FTurboMCPValueRow::StaticStruct();
    FTurboMCPValueRow Row;
    FString Error;
    TArray<FString> Notes;
    auto Import = [&](const TCHAR* Field, const TCHAR* Text, int32 PortFlags)
    {
        Notes.Reset();
        const FProperty* Property = FindFProperty<FProperty>(Struct, Field);
        return Property && TurboMCPDataAssetValues::ImportValue(Property, Text, Property->ContainerPtrToValuePtr<void>(&Row), nullptr, Error, PortFlags, &Notes);
    };

    struct FCase { const TCHAR* Field; const TCHAR* Text; const TCHAR* Named; };
    const FCase Refused[] = {
        {TEXT("Stats"), TEXT("(Count=abc,Weight=2)"), TEXT("Stats.Count")},
        {TEXT("Stats"), TEXT("(Weight=abc)"), TEXT("Stats.Weight")},
        {TEXT("Stats"), TEXT("(Count=12abc)"), TEXT("Stats.Count")},
        {TEXT("Stats"), TEXT("(Count=99999999999)"), TEXT("Stats.Count")},
        {TEXT("Stats"), TEXT("(Count=)"), TEXT("Stats.Count")},
        {TEXT("Stats"), TEXT("(Weight=nan)"), TEXT("Stats.Weight")},
        {TEXT("Stats"), TEXT("(Cuont=5,Weight=3)"), TEXT("Cuont")},
        {TEXT("Stats"), TEXT("(Count=1,,Weight=3)"), TEXT("comma")},
        {TEXT("List"), TEXT("((Count=1),(Count=x))"), TEXT("List[1].Count")},
        {TEXT("List"), TEXT("((Count=1),(Cuont=2))"), TEXT("List[1]")},
        {TEXT("Costs"), TEXT("((A,1),(B,two))"), TEXT("Costs[1].value")},
        {TEXT("Costs"), TEXT("((A,1),(A,2))"), TEXT("repeated key")},
        {TEXT("Health"), TEXT("5 more"), TEXT("Health")},
        {TEXT("Health"), TEXT("Second"), TEXT("Health")},
        {TEXT("bEnabled"), TEXT("maybe"), TEXT("bEnabled")},
        {TEXT("Kind"), TEXT("NoSuchValue"), TEXT("Kind")},
        {TEXT("Icon"), TEXT("/Game/TurboMCPTypo.TurboMCPTypo"), TEXT("does not resolve")},
    };
    for (const FCase& Case : Refused)
        for (const int32 PortFlags : {int32(PPF_None), int32(PPF_Delimited)})
        {
            Row = FTurboMCPValueRow();
            const bool bAccepted = Import(Case.Field, Case.Text, PortFlags);
            TestFalse(FString::Printf(TEXT("%s=%s is refused"), Case.Field, Case.Text), bAccepted);
            if (!TestTrue(FString::Printf(TEXT("%s=%s: the refusal names %s"), Case.Field, Case.Text, Case.Named), Error.Contains(Case.Named))) AddInfo(Error);
        }

    auto Accept = [&](const TCHAR* Field, const TCHAR* Text, int32 PortFlags = PPF_None)
    {
        Row = FTurboMCPValueRow();
        Row.Icon = UObject::StaticClass();
        return TestTrue(FString::Printf(TEXT("%s=%s is accepted: %s"), Field, Text, *Error), Import(Field, Text, PortFlags));
    };
    Accept(TEXT("Stats"), TEXT("(Weight=2)"));
    TestTrue(TEXT("A member without text keeps its value"), Row.Stats.Count == 4 && Row.Stats.Weight == 2.f);
    Accept(TEXT("Stats"), TEXT("(Count=-3,Weight=1.5e1,)"));
    TestTrue(TEXT("Exponent and last comma"), Row.Stats.Count == -3 && Row.Stats.Weight == 15.f);
    Accept(TEXT("Ratio"), TEXT("1e-3"));
    TestEqual(TEXT("Exponent without a list"), Row.Ratio, 1e-3);
    Accept(TEXT("Health"), TEXT("0x2A"));
    TestEqual(TEXT("Hexadecimal text"), Row.Health, 42);
    Accept(TEXT("Stats"), TEXT("(Count=0x2A)"));
    TestEqual(TEXT("Hexadecimal member"), Row.Stats.Count, 42);
    Accept(TEXT("List"), TEXT("((Count=1),(Weight=3))"));
    TestTrue(TEXT("Array elements"), Row.List.Num() == 2 && Row.List[0].Count == 1 && Row.List[1].Weight == 3.f);
    Accept(TEXT("List"), TEXT("()"));
    TestEqual(TEXT("Empty array"), Row.List.Num(), 0);
    Accept(TEXT("Costs"), TEXT("((A,1),(B,2))"));
    TestTrue(TEXT("Map entries"), Row.Costs.Num() == 2 && Row.Costs.FindRef(TEXT("B")) == 2);
    Accept(TEXT("Kind"), TEXT("First"));
    TestTrue(TEXT("Enum value"), Row.Kind == ETurboMCPValueKind::First);
    Accept(TEXT("Label"), TEXT("two words"));
    TestEqual(TEXT("Plain string"), Row.Label, FString(TEXT("two words")));
    Accept(TEXT("Label"), TEXT("\"a, (b) \\\"c\\\"\""), PPF_Delimited);
    TestEqual(TEXT("Quoted string"), Row.Label, FString(TEXT("a, (b) \"c\"")));
    Accept(TEXT("Icon"), TEXT("/Script/Engine.Actor"));
    TestEqual(TEXT("Object path"), GetPathNameSafe(Row.Icon), FString(TEXT("/Script/Engine.Actor")));
    for (const TCHAR* Empty : {TEXT("None"), TEXT("()"), TEXT("")})
    {
        Accept(TEXT("Icon"), Empty);
        TestNull(TEXT("The reference is cleared"), Row.Icon.Get());
    }

    // A soft path to a missing asset is legal. The answer must say that the asset does not exist.
    Accept(TEXT("Soft"), TEXT("/Game/TurboMCPTypo.TurboMCPTypo"));
    TestEqual(TEXT("The soft path is kept"), Row.Soft.ToString(), FString(TEXT("/Game/TurboMCPTypo.TurboMCPTypo")));
    TestTrue(TEXT("The missing asset is named"), Notes.Num() == 1 && Notes[0].Contains(TEXT("does not exist")) && Notes[0].Contains(TEXT("TurboMCPTypo")));
    Accept(TEXT("Soft"), TEXT("/Script/Engine.Actor"));
    TestTrue(TEXT("An existing target gives no note"), Notes.IsEmpty());

    // The text that the engine exports must import again with equal values.
    FTurboMCPValueRow Full;
    Full.Health = 0;
    Full.bEnabled = false;
    Full.Tag = NAME_None;
    Full.Label = TEXT("a \"b\", (c)");
    Full.Kind = ETurboMCPValueKind::First;
    Full.List.AddDefaulted(2);
    Full.Costs.Add(TEXT("A"), 0);
    Full.Icon = UObject::StaticClass();
    for (TFieldIterator<FProperty> It(Struct); It; ++It)
    {
        FString Text;
        It->ExportTextItem_Direct(Text, It->ContainerPtrToValuePtr<void>(&Full), nullptr, nullptr, PPF_Delimited);
        Row = FTurboMCPValueRow();
        const bool bAccepted = Import(*It->GetName(), *Text, PPF_Delimited);
        TestTrue(FString::Printf(TEXT("Exported %s=%s imports: %s"), *It->GetName(), *Text, *Error), bAccepted);
        TestTrue(FString::Printf(TEXT("Exported %s is equal"), *It->GetName()), TurboMCPDataAssetValues::SameValue(*It,
            It->ContainerPtrToValuePtr<void>(&Full), It->ContainerPtrToValuePtr<void>(&Row)));
    }
    Row.Label = TEXT("Case");
    Full.Label = TEXT("case");
    const FProperty* Label = FindFProperty<FProperty>(Struct, TEXT("Label"));
    TestFalse(TEXT("Letter case of a string is a difference"), TurboMCPDataAssetValues::SameValue(Label, &Row.Label, &Full.Label));
    TestTrue(TEXT("A string has no letter case note"), TurboMCPDataAssetValues::LetterCaseNote(Label, &Row.Label, &Full.Label).IsEmpty());
    // The undo record compares names without letter case, so a write of the new case could not be reverted.
    Row.Tag = TEXT("TurboMCPCase");
    Full.Tag = TEXT("TURBOMCPCASE");
    const FProperty* Tag = FindFProperty<FProperty>(Struct, TEXT("Tag"));
    TestTrue(TEXT("Letter case of a name is not a difference"), TurboMCPDataAssetValues::SameValue(Tag, &Row.Tag, &Full.Tag));
    TestFalse(TEXT("A name has the letter case note"), TurboMCPDataAssetValues::LetterCaseNote(Tag, &Row.Tag, &Full.Tag).IsEmpty());

    // R4 finding 7: a text of NAME_SIZE characters or more stops the editor when the engine makes a name from it.
    const FString Long = FString::ChrN(1100, TEXT('a'));
    for (const TCHAR* Field : {TEXT("Tag"), TEXT("Icon"), TEXT("Soft"), TEXT("Kind")})
        TestFalse(FString(Field) + TEXT(" refuses a text that no name can hold"), Import(Field, *(TEXT("/Game/") + Long), PPF_None));
    TStrongObjectPtr<UObject> Held;
    TestFalse(TEXT("A long reference path is refused"), TurboMCPDataAssetValues::ResolveReference(FindFProperty<FProperty>(Struct, TEXT("Icon")),
        TEXT("/Game/") + Long, nullptr, false, &Row.Icon, Held, Error));
    const FString ClassPath = UTurboMCPValueAsset::StaticClass()->GetPathName();
    UTurboMCPValueAsset::StaticClass()->GetDefaultObject();
    for (const FString& Answer : {UTurboMCPPreviewToolset::PreviewTurboMCPDataAssetCreate(TEXT("/Script/") + Long, TEXT("/Game/A")),
        UTurboMCPPreviewToolset::PreviewTurboMCPDataAssetCreate(ClassPath, TEXT("/Game/") + Long),
        UTurboMCPPreviewToolset::PreviewTurboMCPDataAssetCreate(ClassPath, TEXT("/Game/Tests/TurboMCPLong"), TEXT("{\"") + Long + TEXT("\":\"1\"}"))})
        TestTrue(TEXT("Asset creation refuses a long name"), Answer.Contains(TEXT("refused:")));

    // ParseValue has the same check, so the data asset tools cannot report a skipped member as written.
    const FProperty* Stats = FindFProperty<FProperty>(Struct, TEXT("Stats"));
    TestFalse(TEXT("ParseValue refuses an unknown member"), TurboMCPDataAssetValues::ParseValue(Stats, TEXT("(Cuont=5,Weight=3)"), &Row.Stats, Error));
    TestTrue(TEXT("ParseValue names the unknown member"), Error.Contains(TEXT("Cuont")));
    TestFalse(TEXT("ParseValue refuses a bad member"), TurboMCPDataAssetValues::ParseValue(Stats, TEXT("(Count=abc)"), &Row.Stats, Error));
    return !HasAnyErrors();
}

// A text that is too long for an engine name stops the editor. Each place where an importer makes a name must refuse it.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPLongNamesTest,
    "TurboMCP.DataAsset.LongNames", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPLongNamesTest::RunTest(const FString& Parameters)
{
    FTurboMCPNameValues Values;
    FString Error;
    auto Import = [&](const TCHAR* Field, const FString& Text, int32 PortFlags = PPF_None)
    {
        Values = FTurboMCPNameValues();
        const FProperty* Property = FindFProperty<FProperty>(FTurboMCPNameValues::StaticStruct(), Field);
        return Property && TurboMCPDataAssetValues::ImportValue(Property, Text, Property->ContainerPtrToValuePtr<void>(&Values), nullptr, Error, PortFlags);
    };
    const FString Long = FString::ChrN(TurboMCPNameLength::MaxLength + 1, TEXT('a'));
    // The commas are part of the quoted name, so they do not make the name shorter.
    const FString Commas = FString(TEXT("\"a,")) + FString::ChrN(TurboMCPNameLength::MaxLength / 2, TEXT('b')) + TEXT(",")
        + FString::ChrN(TurboMCPNameLength::MaxLength / 2, TEXT('c')) + TEXT("\"");
    const FString Instance = FTurboMCPNameValues::StaticStruct()->GetPathName();
    const TPair<const TCHAR*, FString> Refused[] = {
        {TEXT("Tag"), Long},
        {TEXT("List"), TEXT("(b,") + Long + TEXT(")")},
        {TEXT("Set"), TEXT("(") + Long + TEXT(")")},
        {TEXT("Map"), TEXT("((") + Long + TEXT(",b))")},
        {TEXT("Map"), TEXT("((b,") + Long + TEXT("))")},
        {TEXT("Maybe"), TEXT("(") + Long + TEXT(")")},
        {TEXT("Title"), TEXT("LOCTABLE(\"") + Long + TEXT("\", \"Key\")")},
        {TEXT("Path"), TEXT("/Game/") + Long},
        {TEXT("Path"), Commas},
        {TEXT("Any"), Instance + TEXT("(Tag=") + Long + TEXT(")")},
        {TEXT("Any"), Long + TEXT("(Tag=b)")},
    };
    for (const TPair<const TCHAR*, FString>& Case : Refused)
    {
        const FString Name = FString(Case.Key) + TEXT("=") + Case.Value.Left(60);
        TestFalse(Name + TEXT(" is refused"), Import(Case.Key, Case.Value));
        if (!TestTrue(Name + TEXT(": the refusal gives the limit"), Error.Contains(TurboMCPNameLength::Limit()))) AddInfo(Error);
    }
    TestTrue(TEXT("The longest name is accepted"), Import(TEXT("Tag"), Long.LeftChop(1)) && Values.Tag.ToString() == Long.LeftChop(1));
    // Outside a list, the engine reads a name or a text to the end, with its quotes and parentheses.
    TestTrue(TEXT("A short optional name is accepted"), Import(TEXT("Maybe"), TEXT("(b)"), PPF_Delimited) && Values.Maybe == FName(TEXT("b")));
    TestTrue(TEXT("Long string text is accepted"), Import(TEXT("Label"), Long) && Values.Label == Long);
    TestTrue(TEXT("Long display text is accepted"), Import(TEXT("Title"), TEXT("\"") + Long + TEXT("\""), PPF_Delimited) && Values.Title.ToString() == Long);
    if (!TestTrue(TEXT("A long string in an instanced struct is accepted"), Import(TEXT("Any"), Instance + TEXT("(Label=\"") + Long + TEXT("\")")))) AddInfo(Error);
    const FTurboMCPNameValues* Inner = Values.Any.GetPtr<FTurboMCPNameValues>();
    TestTrue(TEXT("The instanced struct holds the string"), Inner && Inner->Label == Long);
    if (!TestTrue(TEXT("A long string in one array element is accepted"), Import(TEXT("Any"), Instance + TEXT("(Lines[0]=\"") + Long + TEXT("\")")))) AddInfo(Error);
    Inner = Values.Any.GetPtr<FTurboMCPNameValues>();
    TestTrue(TEXT("The array element holds the string"), Inner && Inner->Lines.Num() == 1 && Inner->Lines[0] == Long);
    if (!TestTrue(TEXT("Long UTF-8 text is accepted"), Import(TEXT("Narrow"), Long) && FString(*Values.Narrow) == Long)) AddInfo(Error);
    // The engine puts the line ends before a field into the name of the field.
    TestFalse(TEXT("Many line ends before a field are refused"), Import(TEXT("Any"), Instance + TEXT("(Label=\"b\",") + FString::ChrN(1100, TEXT('\n')) + TEXT("Tag=b)")));

    // The tool arguments Key and Value are free text, so the gate before the tool does not check their length.
    UTurboMCPValueAsset* Asset = NewObject<UTurboMCPValueAsset>(CreatePackage(*(TEXT("/Game/Tests/TurboMCPLongNames_")
        + FGuid::NewGuid().ToString(EGuidFormats::Digits))), TEXT("LongNames"), RF_Public | RF_Standalone | RF_Transactional);
    FAssetRegistryModule::AssetCreated(Asset);
    const FString Revision = TurboMCPDataAssetValues::Revision(Asset);
    for (const FString& Answer : {
        UTurboMCPEditToolset::EditTurboMCPDataAssetProperty(Asset->GetPathName(), TEXT("Entries"), TEXT("map_upsert"), Long, TEXT("(Weight=3)"), Revision),
        UTurboMCPEditToolset::EditTurboMCPDataAssetProperty(Asset->GetPathName(), TEXT("Tag"), TEXT("set"), TEXT(""), Long, Revision)})
        if (!TestTrue(TEXT("The data asset edit refuses a long name"), Answer.StartsWith(TEXT("refused:")) && Answer.Contains(TurboMCPNameLength::Limit()))) AddInfo(Answer.Left(500));
    TestTrue(TEXT("The data asset keeps its values"), Asset->Entries.IsEmpty() && Asset->Tag.IsNone());
    FAssetRegistryModule::AssetDeleted(Asset);
    Asset->GetPackage()->SetDirtyFlag(false);
    Asset->ClearFlags(RF_Public | RF_Standalone);
    Asset->MarkAsGarbage();
    return !HasAnyErrors();
}

// R4 finding 12: a partial struct value must keep the members that the class or the current entry sets.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPPartialStructTest,
    "TurboMCP.DataAsset.PartialStructValues", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPPartialStructTest::RunTest(const FString& Parameters)
{
    using FEdit = UTurboMCPEditToolset;
    UTurboMCPValueAsset::StaticClass()->GetDefaultObject();
    const FString PackagePath = TEXT("/Game/Tests/TurboMCPPartial_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString Created = FEdit::EditTurboMCPDataAssetCreate(UTurboMCPValueAsset::StaticClass()->GetPathName(), PackagePath,
        TEXT("{\"Stats\":\"(Weight=2)\"}"), false, false);
    AddInfo(Created);
    const FString Path = PackagePath + TEXT(".") + FPackageName::GetLongPackageAssetName(PackagePath);
    UTurboMCPValueAsset* Asset = FindObject<UTurboMCPValueAsset>(nullptr, *Path);
    if (!TestNotNull(TEXT("The asset exists"), Asset)) return false;
    TestEqual(TEXT("The named member has the requested value"), Asset->Stats.Weight, 2.f);
    TestEqual(TEXT("The other member has the class default"), Asset->Stats.Count, 40);

    Asset->Entries.Add(TEXT("A")).Count = 8;
    const FString Upsert = FEdit::EditTurboMCPDataAssetProperty(Path, TEXT("Entries"), TEXT("map_upsert"), TEXT("A"), TEXT("(Weight=3)"),
        TurboMCPDataAssetValues::Revision(Asset));
    AddInfo(Upsert);
    TestTrue(TEXT("The map entry keeps its other member"), Asset->Entries.FindRef(TEXT("A")).Count == 8 && Asset->Entries.FindRef(TEXT("A")).Weight == 3.f);
    const FString Unknown = FEdit::EditTurboMCPDataAssetProperty(Path, TEXT("Stats"), TEXT("set"), TEXT(""), TEXT("(Cuont=5,Weight=3)"),
        TurboMCPDataAssetValues::Revision(Asset));
    TestTrue(TEXT("The property edit refuses an unknown member"), Unknown.StartsWith(TEXT("refused:")) && Unknown.Contains(TEXT("Cuont")));
    TestEqual(TEXT("The refusal keeps the value"), Asset->Stats.Weight, 2.f);

    // The undo cannot restore the letter case of a name, so the tool must not write it and must give the reason.
    Asset->Tag = TEXT("TurboMCPKind");
    const int32 UndoSteps = GEditor->Trans->GetQueueLength();
    const FString NameCase = FEdit::EditTurboMCPDataAssetProperty(Path, TEXT("Tag"), TEXT("set"), TEXT(""), TEXT("TURBOMCPKIND"),
        TurboMCPDataAssetValues::Revision(Asset));
    TestTrue(TEXT("A new letter case of a name is not written: ") + NameCase, NameCase.StartsWith(TEXT("unchanged:")) && NameCase.Contains(TEXT("Only the letter case differs")));
    TestEqual(TEXT("The undo history has no new step"), GEditor->Trans->GetQueueLength(), UndoSteps);
    TestTrue(TEXT("The name keeps its letter case"), Asset->Tag.ToString().Equals(TEXT("TurboMCPKind"), ESearchCase::CaseSensitive));

    const FString OwnerPackage = PackagePath + TEXT("_Owner");
    UTurboMCPDataAssetSafetyFixture* Owner = NewObject<UTurboMCPDataAssetSafetyFixture>(CreatePackage(*OwnerPackage), TEXT("Owner"),
        RF_Public | RF_Standalone | RF_Transactional);
    FAssetRegistryModule::AssetCreated(Owner);
    const FString Child = FEdit::EditTurboMCPDataAssetProperty(Owner->GetPathName(), TEXT("Child"), TEXT("create_child"), TEXT(""),
        TEXT("{\"class\":\"/Script/TurboMCP.TurboMCPValueChild\",\"fields\":{\"Stats\":\"(Weight=2)\"}}"), TurboMCPDataAssetValues::Revision(Owner));
    AddInfo(Child);
    const UTurboMCPValueChild* Value = Cast<UTurboMCPValueChild>(Owner->Child);
    if (TestNotNull(TEXT("The owned child exists"), Value))
        TestTrue(TEXT("The child keeps the class default of the other member"), Value->Stats.Count == 40 && Value->Stats.Weight == 2.f);

    // Only the disposable, never-saved fixtures of this test.
    for (UObject* Object : TArray<UObject*>{Asset, Owner})
    {
        FAssetRegistryModule::AssetDeleted(Object);
        Object->GetPackage()->SetDirtyFlag(false);
        Object->ClearFlags(RF_Public | RF_Standalone);
        Object->MarkAsGarbage();
    }
    return !HasAnyErrors();
}
#endif
