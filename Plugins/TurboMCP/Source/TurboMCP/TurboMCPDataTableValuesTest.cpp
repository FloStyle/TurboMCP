// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/Guid.h"
#include "Misc/ScopeExit.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/DataTable.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPNameLength.h"
#include "TurboMCPValueFixture.h"
#include "UObject/Package.h"

namespace
{
/** A never-saved table whose row struct has defaults that differ from zero. */
struct FValueTable
{
    UPackage* Package;
    UDataTable* Table;

    FValueTable()
    {
        Package = CreatePackage(*(TEXT("/Temp/TurboMCP/DTValues_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
        Package->SetFlags(RF_Transient);
        Table = NewObject<UDataTable>(Package, TEXT("ValueRows"), RF_Transient | RF_Transactional);
        Table->RowStruct = FTurboMCPValueRow::StaticStruct();
    }
    ~FValueTable()
    {
        Table->MarkAsGarbage();
        Package->SetDirtyFlag(false);
        Package->MarkAsGarbage();
    }
    const FTurboMCPValueRow* Find(const TCHAR* Name) const { return Table->FindRow<FTurboMCPValueRow>(Name, TEXT("values"), false); }
    FString Preview(const FString& Row) const { return UTurboMCPPreviewToolset::PreviewTurboMCPDataTableRows(Table->GetPathName(), {Row}); }
    FString Edit(const FString& Row) const { return UTurboMCPEditToolset::EditTurboMCPDataTableRows(Table->GetPathName(), {Row}); }
};

/** A row where each field differs from its struct default, and most fields are equal to zero. */
FTurboMCPValueRow ZeroRow()
{
    FTurboMCPValueRow Row;
    Row.Health = 0;
    Row.Ratio = 0.123456789012;
    Row.bEnabled = false;
    Row.Tag = NAME_None;
    Row.Label.Reset();
    Row.Kind = ETurboMCPValueKind::First;
    Row.Stats.Count = 0;
    Row.Stats.Weight = 0.1234567f;
    Row.Icon = UObject::StaticClass();
    Row.Cache = 0;
    Row.Old_DEPRECATED = 0;
    return Row;
}
}

// R4 finding 1: an edit of one field must keep the exact value of each field that the request does not name.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPDataTableUnnamedFieldsTest,
    "TurboMCP.DataTable.UnnamedFields", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPDataTableUnnamedFieldsTest::RunTest(const FString& Parameters)
{
    FValueTable Fixture;
    const FTurboMCPValueRow Zero = ZeroRow();
    Fixture.Table->AddRow(TEXT("Row"), Zero);
    const FString Edited = Fixture.Edit(TEXT("Row = Label=\"x\""));
    AddInfo(Edited);
    TestTrue(TEXT("The edit writes"), Edited.StartsWith(TEXT("written: 1 row(s) set")));
    TestTrue(TEXT("The read-back shows a field that is zero"), Edited.Contains(TEXT("Health=0")));
    const FTurboMCPValueRow* Row = Fixture.Find(TEXT("Row"));
    if (!TestNotNull(TEXT("The row exists"), Row)) return false;
    FTurboMCPValueRow Expected = Zero;
    Expected.Label = TEXT("x");
    for (TFieldIterator<FProperty> It(FTurboMCPValueRow::StaticStruct()); It; ++It)
        TestTrue(FString::Printf(TEXT("%s has its exact value"), *It->GetName()), It->Identical_InContainer(Row, &Expected));

    // A partial struct value keeps the members that the text does not name.
    TestTrue(TEXT("The partial struct edit writes"), Fixture.Edit(TEXT("Row = Stats=(Count=9)")).StartsWith(TEXT("written: 1 row(s) set")));
    Row = Fixture.Find(TEXT("Row"));
    TestTrue(TEXT("The other member is exact"), Row && Row->Stats.Count == 9 && Row->Stats.Weight == 0.1234567f);

    // A change below the precision of the export text is a change.
    TestTrue(TEXT("A small change is written"), Fixture.Edit(TEXT("Row = Ratio=0.123456789")).StartsWith(TEXT("written: 1 row(s) set")));
    Row = Fixture.Find(TEXT("Row"));
    TestTrue(TEXT("The small change is stored"), Row && Row->Ratio == 0.123456789);
    TestTrue(TEXT("The same request again writes nothing"), Fixture.Edit(TEXT("Row = Ratio=0.123456789")).StartsWith(TEXT("unchanged:")));

    // A new row starts from the struct defaults.
    TestTrue(TEXT("The new row is written"), Fixture.Edit(TEXT("New = Health=1")).StartsWith(TEXT("written: 1 row(s) set")));
    Expected = FTurboMCPValueRow();
    Expected.Health = 1;
    Row = Fixture.Find(TEXT("New"));
    if (!TestNotNull(TEXT("The new row exists"), Row)) return false;
    for (TFieldIterator<FProperty> It(FTurboMCPValueRow::StaticStruct()); It; ++It)
        TestTrue(FString::Printf(TEXT("%s of the new row"), *It->GetName()), It->Identical_InContainer(Row, &Expected));
    return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPDataTableLetterCaseTest,
    "TurboMCP.DataTable.LetterCase", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPDataTableLetterCaseTest::RunTest(const FString& Parameters)
{
    FValueTable Fixture;
    FTurboMCPValueRow Start;
    Start.Tag = TEXT("Plain");
    Start.Label = TEXT("Plain");
    Fixture.Table->AddRow(TEXT("Row"), Start);
    Fixture.Package->SetDirtyFlag(false);
    auto Has = [&](const TCHAR* Tag, const TCHAR* Label)
    {
        const FTurboMCPValueRow* Row = Fixture.Find(TEXT("Row"));
        return Row && Row->Tag.ToString().Equals(Tag, ESearchCase::CaseSensitive) && Row->Label.Equals(Label, ESearchCase::CaseSensitive);
    };

    // The undo cannot restore the letter case of a name, so the tool must not write it and must give the reason.
    const int32 UndoSteps = GEditor->Trans->GetQueueLength();
    const FString Name = Fixture.Edit(TEXT("Row = Tag=\"PLAIN\""));
    TestTrue(TEXT("A new letter case of a name is not written: ") + Name, Name.StartsWith(TEXT("unchanged:")) && Name.Contains(TEXT("Only the letter case differs")));
    TestTrue(TEXT("The name keeps its letter case"), Has(TEXT("Plain"), TEXT("Plain")));
    TestFalse(TEXT("The package stays clean"), Fixture.Package->IsDirty());
    TestEqual(TEXT("The undo history has no new step"), GEditor->Trans->GetQueueLength(), UndoSteps);

    // The other field of the same request is written, and one undo restores the complete row.
    const FString Both = Fixture.Edit(TEXT("Row = Tag=\"PLAIN\", Label=\"PLAIN\""));
    TestTrue(TEXT("A new letter case of a string is written: ") + Both, Both.StartsWith(TEXT("written: 1 row(s) set")) && Both.Contains(TEXT("field 'Tag' keeps its value")));
    TestTrue(TEXT("Only the string has the new letter case"), Has(TEXT("Plain"), TEXT("PLAIN")));
    GEditor->UndoTransaction();
    TestTrue(TEXT("One undo restores the row"), Has(TEXT("Plain"), TEXT("Plain")));

    // A removal starts the row again, but the result is still equal to the current row.
    const FString Again = UTurboMCPEditToolset::EditTurboMCPDataTableRows(Fixture.Table->GetPathName(), {TEXT("- Row"), TEXT("Row = Tag=\"PLAIN\", Label=\"Plain\"")});
    TestTrue(TEXT("The row that is added again is unchanged: ") + Again, Again.StartsWith(TEXT("unchanged:")));
    TestTrue(TEXT("The name still keeps its letter case"), Has(TEXT("Plain"), TEXT("Plain")));

    // A new row has no old spelling.
    Fixture.Edit(TEXT("New = Tag=\"DEFAULTTAG\""));
    const FTurboMCPValueRow* New = Fixture.Find(TEXT("New"));
    TestTrue(TEXT("A new row gets the requested spelling"), New && New->Tag.ToString().Equals(TEXT("DEFAULTTAG"), ESearchCase::CaseSensitive));
    return !HasAnyErrors();
}

// R4 finding 2: a value that the engine does not import must refuse the call, not write a default.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPDataTableRefusedValuesTest,
    "TurboMCP.DataTable.RefusedValues", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPDataTableRefusedValuesTest::RunTest(const FString& Parameters)
{
    FValueTable Fixture;
    Fixture.Table->AddRow(TEXT("Row"), ZeroRow());
    const FString Before = Fixture.Table->GetTableAsString();
    for (const TCHAR* Field : {TEXT("Health=abc"), TEXT("Health=12abc"), TEXT("Ratio=abc"), TEXT("Ratio=nan"), TEXT("bEnabled=maybe"),
        TEXT("Kind=NoSuchValue"), TEXT("Icon=/Game/TurboMCPTypo.TurboMCPTypo"), TEXT("Label=unquoted"), TEXT("Tag=two words"),
        TEXT("Stats=(Cuont=5)"), TEXT("Stats=(Count=x)"), TEXT("List=((Count=1),(Weight=x))"), TEXT("Cache=3")})
    {
        const FString Name = FString(Field).Left(FString(Field).Find(TEXT("=")));
        for (const TCHAR* RowName : {TEXT("Row"), TEXT("New")})
        {
            const FString Request = FString::Printf(TEXT("%s = Health=7, %s"), RowName, Field);
            // The two Health cases must not name the field twice.
            const FString Line = Name == TEXT("Health") ? FString::Printf(TEXT("%s = %s"), RowName, Field) : Request;
            for (const FString& Answer : {Fixture.Preview(Line), Fixture.Edit(Line)})
            {
                TestTrue(Line + TEXT(" is refused"), Answer.StartsWith(TEXT("error: Row edit refused; nothing was written.")));
                if (!TestTrue(Line + TEXT(": the refusal names the field"), Answer.Contains(Name))) AddInfo(Answer);
            }
        }
    }
    // A name that is too long stops the editor when the engine imports it.
    const FString Long = FString::ChrN(TurboMCPNameLength::MaxLength + 1, TEXT('a'));
    for (const FString& Line : {TEXT("Row = Tag=") + Long, TEXT("Row = Costs=((") + Long + TEXT(",1))"), TEXT("Row = ") + Long + TEXT("=1"), Long + TEXT(" = Health=1")})
    {
        const FString Answer = Fixture.Edit(Line);
        if (!TestTrue(TEXT("A long name is refused: ") + Line.Left(20), Answer.StartsWith(TEXT("error:")) && Answer.Contains(TurboMCPNameLength::Limit())))
            AddInfo(Answer.Left(500));
    }
    TestEqual(TEXT("No refused call changes the table"), Fixture.Table->GetTableAsString(), Before);
    TestFalse(TEXT("No refused call makes the package dirty"), Fixture.Package->IsDirty());

    // Text for an empty reference still clears the reference. A soft path to a missing asset is kept and named.
    const FString Edited = Fixture.Edit(TEXT("Row = Icon=None, Soft=/Game/TurboMCPTypo.TurboMCPTypo"));
    AddInfo(Edited);
    TestTrue(TEXT("The legal references are written"), Edited.StartsWith(TEXT("written: 1 row(s) set")));
    TestTrue(TEXT("The answer names the missing asset"), Edited.Contains(TEXT("note: ")) && Edited.Contains(TEXT("does not exist")));
    const FTurboMCPValueRow* Row = Fixture.Find(TEXT("Row"));
    TestTrue(TEXT("The references are stored"), Row && !Row->Icon && Row->Soft.ToString() == TEXT("/Game/TurboMCPTypo.TurboMCPTypo"));
    return !HasAnyErrors();
}
#endif
