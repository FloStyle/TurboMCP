// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/Guid.h"
#include "Misc/ScopeExit.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPKitRow.h"
#include "Engine/CompositeDataTable.h"
#include "Engine/DataTable.h"
#include "UObject/Package.h"

// Issue #58: a row write in a parent table must reach the loaded composite tables that include it.
// Issue DEC19-DT23: Include=rows returns rows without the field list and the reader list.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPDataTableCompositeTest,
    "TurboMCP.DataTable.CompositeRefresh",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPDataTableCompositeTest::RunTest(const FString& Parameters)
{
    UPackage* Package = CreatePackage(*(TEXT("/Temp/TurboMCP/DTC_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    Package->SetFlags(RF_Transient);
    auto MakeTable = [Package](const TCHAR* Name)
    {
        UDataTable* Table = NewObject<UDataTable>(Package, Name, RF_Transient | RF_Transactional);
        Table->RowStruct = FTurboMCPKitRow::StaticStruct();
        return Table;
    };
    UDataTable* SourceA = MakeTable(TEXT("SourceA"));
    UDataTable* SourceB = MakeTable(TEXT("SourceB"));
    UCompositeDataTable* Composite = NewObject<UCompositeDataTable>(Package, TEXT("Composite"), RF_Transient | RF_Transactional);
    Composite->RowStruct = FTurboMCPKitRow::StaticStruct();
    ON_SCOPE_EXIT
    {
        Composite->MarkAsGarbage();
        SourceA->MarkAsGarbage();
        SourceB->MarkAsGarbage();
        Package->SetDirtyFlag(false);
        Package->MarkAsGarbage();
    };

    FTurboMCPKitRow Seed;
    Seed.Count = 1; SourceA->AddRow(TEXT("Shared"), Seed);
    Seed.Count = 2; SourceA->AddRow(TEXT("OnlyA"), Seed);
    Seed.Count = 10; SourceB->AddRow(TEXT("Shared"), Seed);
    Seed.Count = 20; SourceB->AddRow(TEXT("OnlyB"), Seed);
    // The last parent supplies a row that both parents have.
    Composite->AppendParentTables({SourceA, SourceB});

    auto CompositeCount = [Composite](const TCHAR* Row) -> int32
    {
        const FTurboMCPKitRow* Found = Composite->FindRow<FTurboMCPKitRow>(Row, TEXT("composite test"), false);
        return Found != nullptr ? Found->Count : INDEX_NONE;
    };
    if (!TestEqual(TEXT("Composite starts from both parents"), CompositeCount(TEXT("OnlyA")), 2)) return false;
    TestEqual(TEXT("Last parent supplies the shared row"), CompositeCount(TEXT("Shared")), 10);

    const FString PathA = SourceA->GetPathName();
    const FString PathB = SourceB->GetPathName();
    auto Edit = [this](const FString& Asset, const TArray<FString>& Rows)
    {
        const FString Result = UTurboMCPEditToolset::EditTurboMCPDataTableRows(Asset, Rows);
        if (!Result.StartsWith(TEXT("written:"))) AddError(TEXT("Row edit failed: ") + Result);
        return Result;
    };

    // The value write of an existing row is the path that sent no notification before the fix.
    const FString ValueWrite = Edit(PathA, {TEXT("OnlyA = Count=5")});
    TestEqual(TEXT("Composite shows the new value of an existing row"), CompositeCount(TEXT("OnlyA")), 5);
    TestTrue(TEXT("Report names the composite table"), ValueWrite.Contains(Composite->GetPathName()));
    TestTrue(TEXT("Report states the composite rows are current"), ValueWrite.Contains(TEXT("current for the 1 requested row(s)")));
    TestFalse(TEXT("Report states no stale row"), ValueWrite.Contains(TEXT("STALE")));

    Edit(PathA, {TEXT("Shared = Count=7")});
    TestEqual(TEXT("A later parent keeps its shared row"), CompositeCount(TEXT("Shared")), 10);
    Edit(PathB, {TEXT("Shared = Count=11")});
    TestEqual(TEXT("The supplying parent changes the shared row"), CompositeCount(TEXT("Shared")), 11);

    // A new row is added with defaults and then written, so the composite table must see the written value.
    Edit(PathA, {TEXT("Added = Count=3,Weight=1.5")});
    TestEqual(TEXT("Composite shows an added row with its written value"), CompositeCount(TEXT("Added")), 3);
    Edit(PathA, {TEXT("- OnlyA")});
    TestEqual(TEXT("Composite drops a removed row"), CompositeCount(TEXT("OnlyA")), INDEX_NONE);
    const FString TwoRows = Edit(PathA, {TEXT("Added = Count=4"), TEXT("Shared = Count=8")});
    TestEqual(TEXT("Composite follows a write of several rows"), CompositeCount(TEXT("Added")), 4);
    TestTrue(TEXT("Report counts every requested row"), TwoRows.Contains(TEXT("current for the 2 requested row(s)")));

    // DEC19-DT23: rows only, without the field list and without the reader section.
    const FString RowsOnly = UTurboMCPReadToolset::ReadTurboMCPDataTable(Composite->GetPathName(), TEXT("rows"), TEXT("Count"), TEXT("lossless"), 0, 60, TEXT("Added"));
    TestTrue(TEXT("Rows read succeeds"), RowsOnly.StartsWith(TEXT("read:")));
    TestTrue(TEXT("Rows read shows the composite value"), RowsOnly.Contains(TEXT("\n  Added\n    Count = 4")));
    TestTrue(TEXT("Rows read keeps page data"), RowsOnly.Contains(TEXT("next_offset=-1")));
    TestFalse(TEXT("Rows read omits the field list"), RowsOnly.Contains(TEXT("\nfields:")));
    TestFalse(TEXT("Rows read omits the readers"), RowsOnly.Contains(TEXT("readers:")));
    TestFalse(TEXT("Rows read omits the reader note"), RowsOnly.Contains(TEXT("reader coverage")));
    const FString Schema = UTurboMCPReadToolset::ReadTurboMCPDataTable(Composite->GetPathName(), TEXT("schema"), TEXT("none"));
    TestTrue(TEXT("Schema read keeps the field list"), Schema.Contains(TEXT("\nfields:")));
    TestTrue(TEXT("Unknown include names rows"), UTurboMCPReadToolset::ReadTurboMCPDataTable(PathA, TEXT("banana")).Contains(TEXT("all, readers, schema, rows")));
    return !HasAnyErrors();
}
#endif
