// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/Guid.h"
#include "Misc/ScopeExit.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/DataTable.h"
#include "Internationalization/StringTableRegistry.h"
#include "Internationalization/Text.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPDataTableRows.h"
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

// G1 finding 1: the engine makes a random key for some texts, so the edit must write the values that the plan imported.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPDataTableLocalizedTextTest,
    "TurboMCP.DataTable.LocalizedText", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPDataTableLocalizedTextTest::RunTest(const FString& Parameters)
{
    // The engine keeps each key in a transient package, so this package has a saved path. It is never saved.
    UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/DataTableText_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    UDataTable* Table = NewObject<UDataTable>(Package, TEXT("TextRows"), RF_Public | RF_Standalone | RF_Transactional);
    Table->RowStruct = FTurboMCPTextRow::StaticStruct();
    const FName StringTable(TEXT("TurboMCPTextRowTest"));
    FStringTableRegistry::Get().Internal_NewLocTable(StringTable, FTextKey(TEXT("TurboMCPTextRowTest")));
    FStringTableRegistry::Get().Internal_SetLocTableEntry(StringTable, FTextKey(TEXT("Shield")), TEXT("Shield"));
    ON_SCOPE_EXIT
    {
        FStringTableRegistry::Get().UnregisterStringTable(StringTable);
        Table->ClearFlags(RF_Public | RF_Standalone);
        Table->MarkAsGarbage();
        Package->SetDirtyFlag(false);
        Package->MarkAsGarbage();
    };
    const FString Asset = Table->GetPathName();
    auto Edit = [&](const FString& Row) { return UTurboMCPEditToolset::EditTurboMCPDataTableRows(Asset, {Row}); };
    auto Find = [&](const TCHAR* Name) { return Table->FindRow<FTurboMCPTextRow>(Name, TEXT("text"), false); };
    auto KeyOf = [](const FText& Text) { return FTextInspector::GetKey(Text).Get(FString()); };
    const TCHAR* const NewKeyNote = TEXT("the engine replaces the key of a text");

    // A text that the caller copied from another package, and a text without a key: the engine makes a new key.
    for (const TCHAR* Request : {TEXT("Copied = Title=NSLOCTEXT(\"Items [0123456789ABCDEF]\", \"Sword\", \"Sword\")"), TEXT("NoKey = Title=NSLOCTEXT(\"Items\", \"\", \"Sword\")"),
        TEXT("Lists = Lines=(NSLOCTEXT(\"Items [0123456789ABCDEF]\", \"Sword\", \"Sword\")), Labels=((A, NSLOCTEXT(\"Items [0123456789ABCDEF]\", \"Sword\", \"Sword\"))), Extra=(NSLOCTEXT(\"Items [0123456789ABCDEF]\", \"Sword\", \"Sword\"))")})
    {
        const FString Name = FString(Request).Left(FString(Request).Find(TEXT(" =")));
        const FString Written = Edit(Request);
        if (!TestTrue(Name + TEXT(": the edit writes: ") + Written, Written.StartsWith(TEXT("written: 1 row(s) set")))) continue;
        TestTrue(Name + TEXT(": the answer tells about the new key"), Written.Contains(NewKeyNote));
        const FTurboMCPTextRow* Row = Find(*Name);
        if (!TestNotNull(Name + TEXT(": the row exists"), Row)) continue;
        const bool bLists = Name == TEXT("Lists");
        if (bLists && !TestTrue(TEXT("Lists: the containers have the texts"), Row->Lines.Num() == 1 && Row->Labels.Contains(TEXT("A")) && Row->Extra.IsSet())) continue;
        const FText& Text = bLists ? Row->Lines[0] : Row->Title;
        TestEqual(Name + TEXT(": the source is stored"), Text.ToString(), FString(TEXT("Sword")));
        TestTrue(Name + TEXT(": the namespace is stored"), FTextInspector::GetNamespace(Text).Get(FString()).StartsWith(TEXT("Items")));
        const FString Key = KeyOf(Text);
        const FString LabelKey = bLists ? KeyOf(Row->Labels.FindChecked(TEXT("A"))) : FString();
        const FString ExtraKey = bLists ? KeyOf(Row->Extra.GetValue()) : FString();
        TestTrue(Name + TEXT(": the engine made a key"), !Key.IsEmpty() && Key != TEXT("Sword"));

        // The same request again must not replace the key, because the translations belong to the key.
        const FString Again = Edit(Request);
        TestTrue(Name + TEXT(": the same request writes nothing: ") + Again, Again.StartsWith(TEXT("unchanged:")) && Again.Contains(NewKeyNote));
        Row = Find(*Name);
        TestTrue(Name + TEXT(": the key stays"), Row && KeyOf(bLists ? Row->Lines[0] : Row->Title) == Key
            && (!bLists || (KeyOf(Row->Labels.FindChecked(TEXT("A"))) == LabelKey && Row->Extra.IsSet() && KeyOf(Row->Extra.GetValue()) == ExtraKey)));
    }
    // Another source string is a change, and one undo gives the old text back.
    const FString OldKey = Find(TEXT("Copied")) ? KeyOf(Find(TEXT("Copied"))->Title) : FString();
    const FString Changed = Edit(TEXT("Copied = Title=NSLOCTEXT(\"Items [0123456789ABCDEF]\", \"Sword\", \"Long sword\")"));
    TestTrue(TEXT("Another source string is written: ") + Changed, Changed.StartsWith(TEXT("written: 1 row(s) set")));
    TestTrue(TEXT("The new source string is stored"), Find(TEXT("Copied")) && Find(TEXT("Copied"))->Title.ToString() == TEXT("Long sword"));
    TestTrue(TEXT("The undo runs"), GEditor->UndoTransaction());
    TestTrue(TEXT("One undo restores the text and its key"), Find(TEXT("Copied")) && Find(TEXT("Copied"))->Title.ToString() == TEXT("Sword")
        && KeyOf(Find(TEXT("Copied"))->Title) == OldKey);

    // The engine keeps the namespace and the key of a text without a package ID, and the reference to a string table.
    const FString Kept = Edit(TEXT("Kept = Title=NSLOCTEXT(\"Items\", \"Sword\", \"Sword\")"));
    TestTrue(TEXT("A text with its own key is written: ") + Kept, Kept.StartsWith(TEXT("written: 1 row(s) set")) && !Kept.Contains(NewKeyNote));
    TestTrue(TEXT("The namespace and the key are kept"), Find(TEXT("Kept")) && KeyOf(Find(TEXT("Kept"))->Title) == TEXT("Sword")
        && FTextInspector::GetNamespace(Find(TEXT("Kept"))->Title).Get(FString()) == TEXT("Items"));
    TestTrue(TEXT("Another key is a change"), Edit(TEXT("Kept = Title=NSLOCTEXT(\"Items\", \"Blade\", \"Sword\")")).StartsWith(TEXT("written: 1 row(s) set")));
    TestTrue(TEXT("The new key is stored"), Find(TEXT("Kept")) && KeyOf(Find(TEXT("Kept"))->Title) == TEXT("Blade"));
    const FString Reference = Edit(TEXT("Reference = Title=LOCTABLE(\"TurboMCPTextRowTest\", \"Shield\")"));
    TestTrue(TEXT("A string table text is written: ") + Reference, Reference.StartsWith(TEXT("written: 1 row(s) set")) && !Reference.Contains(NewKeyNote));
    TestTrue(TEXT("The string table reference is stored"), Find(TEXT("Reference")) && Find(TEXT("Reference"))->Title.IsFromStringTable());

    // A row that changed after the plan is still refused: only the key of a text, an unnamed field and a named field.
    using namespace FTurboMCPDataTableRows;
    for (int32 Case = 0; Case < 3; ++Case)
    {
        TArray<FRowOp> Ops;
        FPlan Planned;
        if (!TestTrue(TEXT("Stale: the plan is accepted"), Parse({TEXT("Copied = Title=NSLOCTEXT(\"Items [0123456789ABCDEF]\", \"Bow\", \"Bow\")")}, Ops).IsEmpty()
            && Plan(Table, Ops, Planned).IsEmpty() && Planned.bAcceptable())) return false;
        FTurboMCPTextRow* Row = Find(TEXT("Copied"));
        if (!TestNotNull(TEXT("Stale: the row exists"), Row)) return false;
        if (Case == 0) Row->Title = FText::ChangeKey(FTextKey(TEXT("Items")), FTextKey(TEXT("OtherKey")), FText(Row->Title));
        else if (Case == 1) ++Row->Count;
        else Row->Title = FText::FromString(TEXT("Other"));
        const FString Before = Table->GetTableAsString();
        FString Report;
        const FString Error = Apply(Table, Planned, Report);
        TestTrue(FString::Printf(TEXT("Stale case %d is refused: "), Case) + Error, Error.StartsWith(TEXT("unchanged: the table changed after planning")));
        TestEqual(TEXT("Stale: the table keeps its rows"), Table->GetTableAsString(), Before);
    }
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
