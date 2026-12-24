// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Engine/DataTable.h"
#include "UObject/Package.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPDataTableRows.h"
#include "TurboMCPKitRow.h"
#include "TurboMCPTransactionGuard.h"

// Acceptance cases F01 and F02: mixed DataTable operations on one row apply in the given order.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPDataTableOrderTest,
    "TurboMCP.DataTable.OrderedOps",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPDataTableOrderTest::RunTest(const FString& Parameters)
{
    using namespace FTurboMCPDataTableRows;
    if (!TestNotNull(TEXT("Editor"), GEditor)) return false;
    UTransBuffer* Buffer = Cast<UTransBuffer>(GEditor->Trans);
    if (!TestNotNull(TEXT("Editor transaction buffer"), Buffer)) return false;

    // The queue also holds undone records, so only this difference counts the steps that an undo can revert.
    auto UndoCount = [&]() { return Buffer->GetQueueLength() - Buffer->GetUndoCount(); };

    // A saved-path package, so that the editor undo records the table. It is never saved.
    UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/DataTableOrder_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    UDataTable* Table = NewObject<UDataTable>(Package, TEXT("OrderedRows"), RF_Public | RF_Standalone | RF_Transactional);
    Table->RowStruct = FTurboMCPKitRow::StaticStruct();
    FAssetRegistryModule::AssetCreated(Table);
    ON_SCOPE_EXIT
    {
        FAssetRegistryModule::AssetDeleted(Table);
        Table->ClearFlags(RF_Public | RF_Standalone);
        Table->MarkAsGarbage();
        Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
        Package->MarkAsGarbage();
    };
    const FString Asset = Table->GetPathName();

    auto Seed = [&]()
    {
        Table->EmptyTable();
        FTurboMCPKitRow Row;
        Row.Count = 3;
        Row.Weight = 2.5f;
        Row.Label = TEXT("Preserve");
        Row.Nested.Amount = 4.0f;
        Table->AddRow(TEXT("R"), Row);
        Table->AddRow(TEXT("Other"), Row);
        Package->SetDirtyFlag(false);
    };
    auto Find = [&](const TCHAR* Name) { return Table->FindRow<FTurboMCPKitRow>(Name, TEXT("ordered"), false); };
    auto PlanOf = [&](const TArray<FString>& Lines, FPlan& OutPlan)
    {
        TArray<FRowOp> Ops;
        const FString ParseError = Parse(Lines, Ops);
        if (!ParseError.IsEmpty()) { AddError(ParseError); return false; }
        const FString PlanError = Plan(Table, Ops, OutPlan);
        if (!PlanError.IsEmpty()) { AddError(PlanError); return false; }
        return true;
    };
    auto FinalOf = [](const FPlan& InPlan, const TCHAR* Name) -> const FRowFinal*
    {
        return InPlan.Finals.FindByPredicate([Name](const FRowFinal& Final) { return Final.RowName == Name; });
    };

    // F01: set R then remove R leaves no R. The preview names the final state; the edit writes it.
    {
        Seed();
        const TArray<FString> Request = {TEXT("R = Count=7"), TEXT("- R")};
        FPlan Planned;
        if (!TestTrue(TEXT("F01: the ordered plan is accepted"), PlanOf(Request, Planned) && Planned.bAcceptable())) return false;
        const FRowFinal* Final = FinalOf(Planned, TEXT("R"));
        TestTrue(TEXT("F01: the final state of R is removed"), Final != nullptr && Final->State == ERowFinal::Removed);
        TestTrue(TEXT("F01: the plan removes R by name"), Planned.Removals.Num() == 1 && Planned.Removals[0] == TEXT("R"));
        const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPDataTableRows(Asset, Request);
        AddInfo(Preview);
        TestTrue(TEXT("F01: the preview starts as a preview"), Preview.StartsWith(TEXT("preview:")));
        TestTrue(TEXT("F01: the preview lists the final state"), Preview.Contains(TEXT("\n  R: removed")));
        TestTrue(TEXT("F01: the preview writes nothing"), Find(TEXT("R")) != nullptr && Find(TEXT("R"))->Count == 3);
        TestFalse(TEXT("F01: the preview keeps the clean package"), Package->IsDirty());
        const int32 Queue = UndoCount();
        const FString Edited = UTurboMCPEditToolset::EditTurboMCPDataTableRows(Asset, Request);
        AddInfo(Edited);
        TestTrue(TEXT("F01: the edit writes"), Edited.StartsWith(TEXT("written: 0 row(s) set, 1 removed")));
        TestNull(TEXT("F01: R is absent"), Find(TEXT("R")));
        if (const FTurboMCPKitRow* Other = Find(TEXT("Other"))) TestEqual(TEXT("F01: an unnamed row keeps its value"), Other->Count, 3);
        TestEqual(TEXT("F01: one table row remains"), Table->GetRowMap().Num(), 1);
        TestEqual(TEXT("F01: the edit adds one undo transaction"), UndoCount(), Queue + 1);
    }

    // F01 with a new row: the request adds and removes N, so the table keeps no N and no other change.
    {
        Seed();
        const FString Before = Table->GetTableAsString();
        const TArray<FString> Request = {TEXT("N = Count=1"), TEXT("- N")};
        FPlan Planned;
        if (!TestTrue(TEXT("F01 new: the ordered plan is accepted"), PlanOf(Request, Planned) && Planned.bAcceptable())) return false;
        const FRowFinal* Final = FinalOf(Planned, TEXT("N"));
        TestTrue(TEXT("F01 new: the final state of N is absent"), Final != nullptr && Final->State == ERowFinal::Absent);
        TestTrue(TEXT("F01 new: the plan adds and removes nothing"), Planned.Additions.IsEmpty() && Planned.Removals.IsEmpty());
        const int32 Queue = UndoCount();
        const FString Edited = UTurboMCPEditToolset::EditTurboMCPDataTableRows(Asset, Request);
        AddInfo(Edited);
        TestTrue(TEXT("F01 new: the edit is unchanged"), Edited.StartsWith(TEXT("unchanged:")));
        TestEqual(TEXT("F01 new: the table rows are the same"), Table->GetTableAsString(), Before);
        TestFalse(TEXT("F01 new: the package stays clean"), Package->IsDirty());
        TestEqual(TEXT("F01 new: no undo step"), UndoCount(), Queue);
    }

    // A request that gives each row its current values writes nothing: no undo step, no dirty package, no broadcast.
    {
        int32 Broadcasts = 0;
        const FDelegateHandle Handle = Table->OnDataTableChanged().AddLambda([&Broadcasts]() { ++Broadcasts; });
        ON_SCOPE_EXIT { Table->OnDataTableChanged().Remove(Handle); };
        const FString Same = TEXT("R = Count=3, Weight=2.5, Label=Preserve, Nested=(Amount=4.0)");
        for (const TArray<FString>& Request : {TArray<FString>{TEXT("R = Count=3")}, TArray<FString>{TEXT("R = Count=8"), TEXT("R = Count=3")},
            TArray<FString>{TEXT("- R"), Same}})
        {
            Seed();
            Broadcasts = 0;
            const FString Before = Table->GetTableAsString();
            const int32 Queue = UndoCount();
            const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPDataTableRows(Asset, Request);
            const FString Edited = UTurboMCPEditToolset::EditTurboMCPDataTableRows(Asset, Request);
            AddInfo(Preview + TEXT("\n---\n") + Edited);
            TestTrue(TEXT("Equal: the preview lists the row as unchanged"), Preview.Contains(TEXT("\n  R: unchanged")));
            TestTrue(TEXT("Equal: the edit is unchanged"), Edited.StartsWith(TEXT("unchanged:")));
            TestEqual(TEXT("Equal: the table rows are the same"), Table->GetTableAsString(), Before);
            TestFalse(TEXT("Equal: the package stays clean"), Package->IsDirty());
            TestEqual(TEXT("Equal: no undo step"), UndoCount(), Queue);
            TestEqual(TEXT("Equal: no change broadcast"), Broadcasts, 0);
        }

        // One equal row and one changed row: only the changed row is written.
        Seed();
        const FString Mixed = UTurboMCPEditToolset::EditTurboMCPDataTableRows(Asset, {TEXT("R = Count=3"), TEXT("Other = Count=4")});
        AddInfo(Mixed);
        TestTrue(TEXT("Mixed: one row is written"), Mixed.StartsWith(TEXT("written: 1 row(s) set, 0 removed")));
        TestTrue(TEXT("Mixed: the changed row has its value"), Find(TEXT("Other")) != nullptr && Find(TEXT("Other"))->Count == 4);
    }

    // F02: remove R, then set R, then repeated partial sets. A field that no later set names gets its default,
    // and each named field has its last requested value.
    {
        Seed();
        const TArray<FString> Request = {TEXT("- R"), TEXT("R = Count=9"), TEXT("R = Weight=1.5"), TEXT("R = Count=11")};
        FPlan Planned;
        if (!TestTrue(TEXT("F02: the ordered plan is accepted"), PlanOf(Request, Planned) && Planned.bAcceptable())) return false;
        const FRowFinal* Final = FinalOf(Planned, TEXT("R"));
        TestTrue(TEXT("F02: the final state of R is replaced"), Final != nullptr && Final->State == ERowFinal::Replaced);
        TestTrue(TEXT("F02: the final text has the last count"), Final != nullptr && Final->Text.Contains(TEXT("Count=11")));
        TestTrue(TEXT("F02: the plan neither adds nor removes R"), Planned.Additions.IsEmpty() && Planned.Removals.IsEmpty());
        const FString Preview = UTurboMCPPreviewToolset::PreviewTurboMCPDataTableRows(Asset, Request);
        AddInfo(Preview);
        TestTrue(TEXT("F02: the preview names the replaced row"), Preview.Contains(TEXT("\n  R: replaced;")));
        const FString TableBefore = Table->GetTableAsString();
        const int32 Queue = UndoCount();
        const FString Edited = UTurboMCPEditToolset::EditTurboMCPDataTableRows(Asset, Request);
        AddInfo(Edited);
        TestTrue(TEXT("F02: the edit writes one row"), Edited.StartsWith(TEXT("written: 1 row(s) set, 0 removed")));
        TestFalse(TEXT("F02: the completed edit is not described as future work"), Edited.Contains(TEXT("would")));
        const FTurboMCPKitRow* Row = Find(TEXT("R"));
        if (TestNotNull(TEXT("F02: R exists"), Row))
        {
            TestEqual(TEXT("F02: the last count wins"), Row->Count, 11);
            TestEqual(TEXT("F02: the later partial set is kept"), Row->Weight, 1.5f);
            TestEqual(TEXT("F02: the removal reset the label to its default"), Row->Label, FName());
            TestEqual(TEXT("F02: the removal reset the nested struct to its default"), Row->Nested.Amount, 0.0f);
        }
        if (const FTurboMCPKitRow* Other = Find(TEXT("Other"))) TestEqual(TEXT("F02: an unnamed row keeps its value"), Other->Count, 3);
        // One undo restores the full request, because the final state is applied in one owned transaction.
        if (TestEqual(TEXT("F02: the edit adds one undo transaction"), UndoCount(), Queue + 1))
        {
            const int32 Latest = UndoCount() - 1;
            const FTransaction* Own = Latest >= 0 ? Buffer->GetTransaction(Latest) : nullptr;
            if (TestTrue(TEXT("F02: the transaction is a TurboMCP transaction"), Own != nullptr && TurboMCPTransactionGuard::IsTurboMCPTransaction(*Own)))
            {
                TestTrue(TEXT("F02: the editor undo runs"), GEditor->UndoTransaction(false));
                TestEqual(TEXT("F02: one undo restores every row"), Table->GetTableAsString(), TableBefore);
            }
        }
    }

    // Repeated partial sets on an existing row keep the fields that no set names.
    {
        Seed();
        const TArray<FString> Request = {TEXT("Other = Count=5"), TEXT("Other = Label=Kept"), TEXT("Other = Count=6")};
        FPlan Planned;
        if (!TestTrue(TEXT("Partial sets: the plan is accepted"), PlanOf(Request, Planned) && Planned.bAcceptable())) return false;
        const FRowFinal* Final = FinalOf(Planned, TEXT("Other"));
        TestTrue(TEXT("Partial sets: the final state is changed"), Final != nullptr && Final->State == ERowFinal::Changed);
        const FString Edited = UTurboMCPEditToolset::EditTurboMCPDataTableRows(Asset, Request);
        AddInfo(Edited);
        const FTurboMCPKitRow* Row = Find(TEXT("Other"));
        if (TestNotNull(TEXT("Partial sets: the row exists"), Row))
        {
            TestEqual(TEXT("Partial sets: the last count wins"), Row->Count, 6);
            TestEqual(TEXT("Partial sets: the label is set"), Row->Label, FName(TEXT("Kept")));
            TestEqual(TEXT("Partial sets: an unnamed field keeps its value"), Row->Weight, 2.5f);
        }
    }

    // An order that cannot be valid is refused, and nothing is written.
    for (const TArray<FString>& Request : {
        TArray<FString>{TEXT("- R"), TEXT("- R")},
        TArray<FString>{TEXT("- Missing")},
        TArray<FString>{TEXT("N2 = Count=1"), TEXT("- N2"), TEXT("- N2")}})
    {
        Seed();
        const FString Before = Table->GetTableAsString();
        FPlan Planned;
        PlanOf(Request, Planned);
        TestFalse(TEXT("Invalid order: the plan is refused"), Planned.bAcceptable());
        TestTrue(TEXT("Invalid order: a refused plan has no final state"), Planned.Finals.IsEmpty());
        const FString Edited = UTurboMCPEditToolset::EditTurboMCPDataTableRows(Asset, Request);
        AddInfo(Edited);
        TestTrue(TEXT("Invalid order: the edit refuses"), Edited.StartsWith(TEXT("error: Row edit refused; nothing was written.")));
        TestTrue(TEXT("Invalid order: the refusal names the absent row"), Edited.Contains(TEXT("which is absent at that point of the request")));
        TestEqual(TEXT("Invalid order: the table is unchanged"), Table->GetTableAsString(), Before);
        TestFalse(TEXT("Invalid order: the package stays clean"), Package->IsDirty());
    }

    // A table that changes after planning makes the order invalid at apply time: the edit refuses as stale.
    {
        Seed();
        FPlan Planned;
        if (!TestTrue(TEXT("Stale: the plan is accepted"), PlanOf({TEXT("- R"), TEXT("R = Count=1")}, Planned) && Planned.bAcceptable())) return false;
        Table->RemoveRow(TEXT("R"));
        const FString Before = Table->GetTableAsString();
        FString Report;
        const FString Error = Apply(Table, Planned, Report);
        AddInfo(Error);
        TestTrue(TEXT("Stale: the apply refuses"), Error.StartsWith(TEXT("unchanged: the table changed after planning")));
        TestEqual(TEXT("Stale: the table is unchanged"), Table->GetTableAsString(), Before);

        // The plan lists no removal for a row that it adds and removes, so an edit must not remove a row of that name.
        FPlan Transient;
        if (!TestTrue(TEXT("Stale: the second plan is accepted"), PlanOf({TEXT("N = Count=1"), TEXT("- N")}, Transient) && Transient.bAcceptable())) return false;
        FTurboMCPKitRow Late;
        Late.Count = 42;
        Table->AddRow(TEXT("N"), Late);
        const FString LateError = Apply(Table, Transient, Report);
        AddInfo(LateError);
        TestTrue(TEXT("Stale: the apply refuses an unlisted removal"), LateError.StartsWith(TEXT("unchanged: the table changed after planning")));
        TestTrue(TEXT("Stale: the late row is kept"), Find(TEXT("N")) != nullptr && Find(TEXT("N"))->Count == 42);
    }

    // One bad operation gives one refusal: the later removal of its row is not reported as absent.
    {
        Seed();
        FPlan Planned;
        PlanOf({TEXT("N = Bogus=1"), TEXT("- N")}, Planned);
        TestEqual(TEXT("One cause: one refusal"), Planned.Refusals.Num(), 1);
    }
    return !HasAnyErrors();
}
#endif
