// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "AsyncFunctionResult/AsyncFunctionResultCaptureStep.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "MaterialShared.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionAdd.h"
#include "Materials/MaterialExpressionAppendVector.h"
#include "Materials/MaterialExpressionComment.h"
#include "Materials/MaterialExpressionNamedReroute.h"
#include "Materials/MaterialExpressionReroute.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPMaterial.h"
#include "TurboMCPMaterialBlocks.h"
#include "TurboMCPMaterialLabelsPromote.h"
#include "TurboMCPMaterialTidy.h"
#include "TurboMCPRollback.h"
#include "TurboMCPTransactionGuard.h"
#include "Engine/Texture2D.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"

// Acceptance cases F06, P03 and P04: the three material layout tools. A preview changes nothing on a clean and on a
// dirty material. A failed edit and one undo of a completed edit give the authored material and its dirty flag back.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMaterialRollbackTest,
    "TurboMCP.Material.RollbackAcceptance",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPMaterialRollbackTest::RunTest(const FString& Parameters)
{
    UTransBuffer* Buffer = GEditor ? Cast<UTransBuffer>(GEditor->Trans) : nullptr;
    if (!TestNotNull(TEXT("Editor transaction buffer"), Buffer)) return false;
    // The queue also holds undone records, so only this difference counts the steps that an undo can revert.
    auto UndoCount = [&]() { return Buffer->GetQueueLength() - Buffer->GetUndoCount(); };

    struct FTool
    {
        const TCHAR* Name;
        TFunction<FString(const FString&)> Preview;
        TFunction<FString(const FString&)> Edit;
        /** Plans, breaks one expectation of the plan, then applies: the edit runs in full and its final check fails. */
        TFunction<FString(const FString&)> Fail;
    };
    const FTool Tools[] = {
        {TEXT("Tidy"), [](const FString& Asset) { return UTurboMCPPreviewToolset::PreviewTurboMCPMaterialTidy(Asset, TEXT("true")); },
            [](const FString& Asset) { return UTurboMCPEditToolset::EditTurboMCPMaterialTidy(Asset, TEXT("true")); },
            [](const FString& Asset)
            {
                FTurboMCPMaterialTidy::FPlan Plan;
                FString Error;
                if (!FTurboMCPMaterialTidy::Plan(Asset, true, Plan, Error)) return Error;
                Plan.KeysBefore.Add(TEXT("missing-expression"));
                return FTurboMCPMaterialTidy::Apply(Plan);
            }},
        {TEXT("Blocks"), [](const FString& Asset) { return UTurboMCPPreviewToolset::PreviewTurboMCPMaterialBlocks(Asset); },
            [](const FString& Asset) { return UTurboMCPEditToolset::EditTurboMCPMaterialBlocks(Asset); },
            [](const FString& Asset)
            {
                FTurboMCPMaterialBlocks::FPlan Plan;
                FString Error, Note;
                if (!FTurboMCPMaterialBlocks::Plan(Asset, Plan, Error)) return Error;
                Plan.KeysBefore.Add(TEXT("missing-expression"));
                const FString Answer = FTurboMCPMaterialBlocks::Apply(Plan, Note);
                return Answer + Note;
            }},
        {TEXT("LabelPromote"), [](const FString& Asset) { return UTurboMCPPreviewToolset::PreviewTurboMCPMaterialLabelPromote(Asset); },
            [](const FString& Asset) { return UTurboMCPEditToolset::EditTurboMCPMaterialLabelPromote(Asset); },
            [](const FString& Asset)
            {
                FTurboMCPMaterialLabelsPromote::FPlan Plan;
                FString Error;
                if (!FTurboMCPMaterialLabelsPromote::Plan(Asset, Plan, Error)) return Error;
                ++Plan.UsagesToAdd;
                return FTurboMCPMaterialLabelsPromote::Apply(Plan);
            }}};

    for (const FTool& Tool : Tools)
    {
        for (const bool bDirty : {false, true})
        {
            const FString Label = FString::Printf(TEXT("%s, dirty=%d"), Tool.Name, bDirty ? 1 : 0);
            const FString Unique = FGuid::NewGuid().ToString(EGuidFormats::Digits);
            UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/MaterialRollback_") + Unique));
            UPackage* InstancePackage = CreatePackage(*(TEXT("/Game/Tests/MaterialRollbackInstance_") + Unique));
            UMaterial* Material = NewObject<UMaterial>(Package, TEXT("M_Rollback"), RF_Public | RF_Standalone | RF_Transactional);
            Material->MaterialDomain = MD_UI;
            FMaterialExpressionCollection& Collection = Material->GetExpressionCollection();
            auto Add = [&](UMaterialExpression* Expression, int32 X, int32 Y)
            {
                Expression->Material = Material;
                Expression->MaterialExpressionGuid = FGuid::NewGuid();
                Expression->MaterialExpressionEditorX = X;
                Expression->MaterialExpressionEditorY = Y;
                Collection.AddExpression(Expression);
            };
            auto* Value = NewObject<UMaterialExpressionVectorParameter>(Material, NAME_None, RF_Transactional);
            Value->ParameterName = TEXT("Channels");
            Add(Value, 0, 0);
            TArray<UMaterialExpressionAdd*> Readers;
            for (int32 Index = 0; Index < 4; ++Index)
            {
                auto* Box = NewObject<UMaterialExpressionComment>(Material, NAME_None, RF_Transactional);
                Box->Material = Material;
                Box->MaterialExpressionEditorX = 400 + (Index / 2) * 600;
                Box->SizeX = 500; Box->SizeY = 500;
                Box->Text = FString::Printf(TEXT("Consumer %d"), Index);
                Collection.AddComment(Box);
                auto* Reader = NewObject<UMaterialExpressionAdd>(Material, NAME_None, RF_Transactional);
                Add(Reader, Box->MaterialExpressionEditorX + 50, 100 + (Index % 2) * 200);
                Reader->A.Connect((Index % 2) + 1, Value);
                Readers.Add(Reader);
            }
            auto* RG = NewObject<UMaterialExpressionAppendVector>(Material, NAME_None, RF_Transactional);
            Add(RG, 1800, 0);
            RG->A.Connect(0, Readers[0]); RG->B.Connect(0, Readers[1]);
            auto* RGB = NewObject<UMaterialExpressionAppendVector>(Material, NAME_None, RF_Transactional);
            Add(RGB, 2100, 0);
            RGB->A.Connect(0, RG); RGB->B.Connect(0, Readers[2]);
            Material->GetEditorOnlyData()->EmissiveColor.Connect(0, RGB);
            Material->GetEditorOnlyData()->Opacity.Connect(0, Readers[3]);
            Material->EditorX = 2400;
            Material->PostEditChange();
            UMaterialInstanceConstant* Instance = NewObject<UMaterialInstanceConstant>(InstancePackage, TEXT("MI_Rollback"), RF_Public | RF_Standalone | RF_Transactional);
            Instance->SetParentEditorOnly(Material);
            Instance->PostEditChange();
            InstancePackage->SetDirtyFlag(false);
            Package->SetDirtyFlag(bDirty);
            ON_SCOPE_EXIT
            {
                for (UObject* Asset : {static_cast<UObject*>(Instance), static_cast<UObject*>(Material)})
                {
                    Asset->ClearFlags(RF_Public | RF_Standalone);
                    Asset->MarkAsGarbage();
                }
                for (UPackage* Fixture : {InstancePackage, Package})
                {
                    Fixture->SetDirtyFlag(false); // Disposable, unsaved fixture only.
                    Fixture->MarkAsGarbage();
                }
            };

            // Expressions, positions, comments, each connection with its output and mask, and the material inputs.
            auto Describe = [](const FExpressionInput& Input)
            {
                return FString::Printf(TEXT("%s:%d mask=%d%d%d%d%d"), *GetNameSafe(Input.Expression), Input.OutputIndex,
                    Input.Mask, Input.MaskR, Input.MaskG, Input.MaskB, Input.MaskA);
            };
            auto State = [&]()
            {
                TArray<FString> Rows;
                for (UMaterialExpression* Expression : Material->GetExpressions())
                {
                    if (!Expression) { Rows.Add(TEXT("null expression")); continue; }
                    FString Row = FString::Printf(TEXT("%s (%d,%d)"), *Expression->GetName(), Expression->MaterialExpressionEditorX, Expression->MaterialExpressionEditorY);
                    for (FExpressionInputIterator It{ Expression }; It; ++It) Row += TEXT(" <- ") + Describe(*It.Input);
                    Rows.Add(MoveTemp(Row));
                }
                for (const UMaterialExpressionComment* Box : Material->GetEditorComments())
                    Rows.Add(FString::Printf(TEXT("%s (%d,%d) %dx%d %s"), *GetNameSafe(Box), Box->MaterialExpressionEditorX, Box->MaterialExpressionEditorY, Box->SizeX, Box->SizeY, *Box->Text));
                Rows.Sort();
                Rows.Add(FString::Printf(TEXT("output (%d,%d) emissive=%s opacity=%s dirty=%d undo=%d instanceDirty=%d"), Material->EditorX, Material->EditorY,
                    *Describe(Material->GetEditorOnlyData()->EmissiveColor), *Describe(Material->GetEditorOnlyData()->Opacity),
                    Package->IsDirty() ? 1 : 0, UndoCount(), InstancePackage->IsDirty() ? 1 : 0));
                return FString::Join(Rows, TEXT("\n"));
            };
            const FString Asset = Material->GetPathName();
            const FString Before = State();
            const FGuid CompiledState = Material->StateId;

            const FString Planned = Tool.Preview(Asset);
            AddInfo(Label + TEXT(" preview: ") + Planned.Left(1200));
            TestTrue(Label + TEXT(": the preview plans a change"), Planned.StartsWith(TEXT("preview:")));
            TestFalse(Label + TEXT(": the preview does not claim a compile"), Planned.Contains(TEXT("Preview recompiles")));
            TestEqual(Label + TEXT(": the preview changes nothing"), State(), Before);
            TestTrue(Label + TEXT(": the preview does not compile"), Material->StateId == CompiledState);

            // In the undo capture of a host, no undo of the tool can run. The answer must not report a restored material.
            {
                const TStrongObjectPtr<UTransBuffer> Capture(NewObject<UTransBuffer>(GetTransientPackage()));
                Capture->Initialize(1024 * 1024);
                FString Captured;
                {
                    TurboMCPTransactionGuard::FScopedHostCapture Mark(Capture.Get());
                    const TUniquePtr<UE::AsyncFunctionResult::ICaptureStep> Step = UE::AsyncFunctionResult::BeginCaptureStep(Capture.Get());
                    Captured = Tool.Fail(Asset);
                    TestTrue(Label + TEXT(": the failure in a capture notes the host undo"), Mark.IsHostUndoNoted());
                }
                AddInfo(Label + TEXT(" failure in a host capture: ") + Captured.Left(1200));
                TestTrue(Label + TEXT(": the failure in a capture names the host undo"),
                    Captured.StartsWith(TEXT("FAILED")) && Captured.Contains(FTurboMCPRollback::Describe(ETurboMCPUndo::LeftToHost)));
                TestTrue(Label + TEXT(": the failure in a capture does not report a restored material"),
                    Captured.Contains(TEXT("NOT the same as before")) && !Captured.Contains(TEXT("DEFECT IN THIS TOOL")));
                {
                    TGuardValue<TObjectPtr<UTransactor>> Installed(GEditor->Trans, Capture.Get());
                    TestTrue(Label + TEXT(": the host undo runs"), Capture->Undo(false));
                }
                Package->SetDirtyFlag(bDirty);
                TestEqual(Label + TEXT(": the host undo gives the material back"), State(), Before);
            }

            const FString Failed = Tool.Fail(Asset);
            AddInfo(Label + TEXT(" failure: ") + Failed.Left(1200));
            TestTrue(Label + TEXT(": the injected failure is reported"), Failed.StartsWith(TEXT("FAILED")));
            TestTrue(Label + TEXT(": the failure reports the undo and the comparison"),
                Failed.Contains(FTurboMCPRollback::Describe(ETurboMCPUndo::Undone)) && Failed.Contains(TEXT("are the same as before the edit")));
            TestEqual(Label + TEXT(": the failed edit gives the material back"), State(), Before);
            if (State() != Before) continue;

            const FString Done = Tool.Edit(Asset);
            AddInfo(Label + TEXT(" edit: ") + Done.Left(1200));
            if (!TestTrue(Label + TEXT(": the edit changes the material"), Done.StartsWith(TEXT("changed")) && State() != Before)) continue;
            TestTrue(Label + TEXT(": the edited package is dirty"), Package->IsDirty());
            TestTrue(Label + TEXT(": the undo runs"), GEditor->UndoTransaction(false));
            TestEqual(Label + TEXT(": one undo gives the material back"), State(), Before);
        }
    }
    return !HasAnyErrors();
}

// Blocks deletes merged usages and in-block reroutes. An undo must give live nodes back. Garbage collection clears
// each link to a node that stays destroyed, so the test compares the links after a collection.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMaterialDeletedNodeUndoTest,
    "TurboMCP.Material.DeletedNodeUndo",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPMaterialDeletedNodeUndoTest::RunTest(const FString& Parameters)
{
    UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/MaterialDeletedNodeUndo_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    const TStrongObjectPtr<UMaterial> Material(NewObject<UMaterial>(Package, TEXT("M_DeletedNodeUndo"), RF_Public | RF_Standalone | RF_Transactional));
    ON_SCOPE_EXIT
    {
        Material->ClearFlags(RF_Public | RF_Standalone);
        Material->MarkAsGarbage();
        Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
        Package->MarkAsGarbage();
    };
    Material->MaterialDomain = MD_UI;
    FMaterialExpressionCollection& Collection = Material->GetExpressionCollection();
    int32 NextX = 0;
    auto Add = [&]<typename ExpressionType>(ExpressionType* Expression)
    {
        Expression->Material = Material.Get();
        Expression->MaterialExpressionGuid = FGuid::NewGuid();
        Expression->MaterialExpressionEditorX = NextX;
        NextX += 300;
        Collection.AddExpression(Expression);
        return Expression;
    };
    auto* Box = NewObject<UMaterialExpressionComment>(Material.Get(), NAME_None, RF_Transactional);
    Box->MaterialExpressionEditorX = -100; Box->MaterialExpressionEditorY = -100;
    Box->SizeX = 4000; Box->SizeY = 600;
    Collection.AddComment(Box);

    auto* Value = Add(NewObject<UMaterialExpressionVectorParameter>(Material.Get(), NAME_None, RF_Transactional));
    Value->ParameterName = TEXT("Channels");
    auto* Declaration = Add(NewObject<UMaterialExpressionNamedRerouteDeclaration>(Material.Get(), NAME_None, RF_Transactional));
    Declaration->Input.Connect(1, Value);
    Declaration->SetEditableName(TEXT("Red"));
    auto* Merged = Add(NewObject<UMaterialExpressionAdd>(Material.Get(), NAME_None, RF_Transactional));
    for (FExpressionInput* Input : {&Merged->A, &Merged->B})
    {
        auto* Usage = Add(NewObject<UMaterialExpressionNamedRerouteUsage>(Material.Get(), NAME_None, RF_Transactional));
        Usage->Declaration = Declaration;
        Usage->DeclarationGuid = Declaration->VariableGuid;
        Input->Connect(0, Usage);
    }
    // Three reroutes: a delete of one reroute also clears the input of the next one.
    UMaterialExpression* Previous = Value;
    int32 PreviousOutput = 2;
    for (int32 Index = 0; Index < 3; ++Index)
    {
        auto* Reroute = Add(NewObject<UMaterialExpressionReroute>(Material.Get(), NAME_None, RF_Transactional));
        Reroute->Input.Connect(PreviousOutput, Previous);
        Previous = Reroute;
        PreviousOutput = 0;
    }
    auto* Rerouted = Add(NewObject<UMaterialExpressionAdd>(Material.Get(), NAME_None, RF_Transactional));
    Rerouted->A.Connect(0, Previous);
    Rerouted->B.Connect(0, Merged);
    Material->GetEditorOnlyData()->EmissiveColor.Connect(0, Rerouted);
    Material->PostEditChange();

    auto State = [&]()
    {
        TArray<FString> Rows;
        for (UMaterialExpression* Expression : Material->GetExpressions())
        {
            FString Row = GetNameSafe(Expression);
            if (Expression)
            {
                for (FExpressionInputIterator It{ Expression }; It; ++It)
                    Row += FString::Printf(TEXT(" <- %s:%d"), *GetNameSafe(It.Input->Expression), It.Input->OutputIndex);
                if (const auto* Usage = Cast<UMaterialExpressionNamedRerouteUsage>(Expression))
                    Row += TEXT(" @") + GetNameSafe(Usage->Declaration);
                if (!IsValid(Expression)) Row += TEXT(" destroyed");
            }
            Rows.Add(MoveTemp(Row));
        }
        Rows.Sort();
        return FString::Join(Rows, TEXT("\n"));
    };
    const FString Asset = Material->GetPathName();
    const FString Before = State();

    FTurboMCPMaterialBlocks::FPlan Plan;
    FString Error, Note;
    if (!TestTrue(TEXT("The plan succeeds"), FTurboMCPMaterialBlocks::Plan(Asset, Plan, Error))) { AddError(Error); return false; }
    TestEqual(TEXT("One usage merge is planned"), Plan.Merges.Num(), 1);
    TestEqual(TEXT("Three reroute removals are planned"), Plan.InBlockReroutes.Num(), 3);

    const FString Done = UTurboMCPEditToolset::EditTurboMCPMaterialBlocks(Asset);
    AddInfo(Done);
    if (!TestTrue(TEXT("The edit deletes nodes"), Done.StartsWith(TEXT("changed")) && Material->GetExpressions().Num() == Plan.KeysBefore.Num() - 4)) return false;
    TestTrue(TEXT("The undo runs"), GEditor->UndoTransaction(false));
    CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
    if (!TestEqual(TEXT("Undo and garbage collection keep each deleted node and link"), State(), Before)) return false;

    if (!TestTrue(TEXT("The second plan succeeds"), FTurboMCPMaterialBlocks::Plan(Asset, Plan, Error))) { AddError(Error); return false; }
    {
        // A failure before the first change: there is nothing to undo, and the answer says so without an error.
        FTurboMCPMaterialBlocks::FPlan Early = Plan;
        Early.Merges[0].KeepKey = TEXT("missing-expression");
        const FString Answer = FTurboMCPMaterialBlocks::Apply(Early, Note);
        AddInfo(Answer + Note);
        TestTrue(TEXT("A failure before a change reports that there was nothing to undo"), Answer.StartsWith(TEXT("FAILED"))
            && Note.Contains(FTurboMCPRollback::Describe(ETurboMCPUndo::NothingToUndo)) && Note.Contains(TEXT("are the same as before the edit")));
    }
    Plan.KeysBefore.Add(TEXT("missing-expression"));
    const FString Failed = FTurboMCPMaterialBlocks::Apply(Plan, Note);
    TestTrue(TEXT("The injected failure is reported"), Failed.StartsWith(TEXT("FAILED")));
    CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
    TestEqual(TEXT("A failed edit and garbage collection keep each deleted node and link"), State(), Before);
    return !HasAnyErrors();
}

// One box holds two usages of one label, and an in-block reroute reads one of them. The merge deletes a usage, and the
// reroute removal must then connect the reader to the usage that stays. Garbage collection clears a wrong link.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMaterialMergedUsageSourceTest,
    "TurboMCP.Material.MergedUsageSource",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPMaterialMergedUsageSourceTest::RunTest(const FString& Parameters)
{
    // The key order selects the usage that is deleted, so the reroute reads each of the two usages once.
    for (const bool bReadDeleted : {false, true})
    {
        const FString Case = bReadDeleted ? TEXT("Reroute of the deleted usage: ") : TEXT("Reroute of the kept usage: ");
        UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/MaterialMergedUsage_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
        const TStrongObjectPtr<UMaterial> Material(NewObject<UMaterial>(Package, TEXT("M_MergedUsage"), RF_Public | RF_Standalone | RF_Transactional));
        ON_SCOPE_EXIT
        {
            Material->ClearFlags(RF_Public | RF_Standalone);
            Material->MarkAsGarbage();
            Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
            Package->MarkAsGarbage();
        };
        Material->MaterialDomain = MD_UI;
        FMaterialExpressionCollection& Collection = Material->GetExpressionCollection();
        int32 NextX = 0;
        auto Add = [&]<typename ExpressionType>(ExpressionType* Expression)
        {
            Expression->Material = Material.Get();
            Expression->MaterialExpressionGuid = FGuid::NewGuid();
            Expression->MaterialExpressionEditorX = NextX;
            NextX += 300;
            Collection.AddExpression(Expression);
            return Expression;
        };
        auto* Box = NewObject<UMaterialExpressionComment>(Material.Get(), NAME_None, RF_Transactional);
        Box->MaterialExpressionEditorX = -100; Box->MaterialExpressionEditorY = -100;
        Box->SizeX = 4000; Box->SizeY = 600;
        Collection.AddComment(Box);
        auto* Value = Add(NewObject<UMaterialExpressionVectorParameter>(Material.Get(), NAME_None, RF_Transactional));
        Value->ParameterName = TEXT("Channels");
        auto* Declaration = Add(NewObject<UMaterialExpressionNamedRerouteDeclaration>(Material.Get(), NAME_None, RF_Transactional));
        Declaration->Input.Connect(1, Value);
        Declaration->SetEditableName(TEXT("Red"));
        UMaterialExpressionNamedRerouteUsage* Usages[2];
        for (UMaterialExpressionNamedRerouteUsage*& Usage : Usages)
        {
            Usage = Add(NewObject<UMaterialExpressionNamedRerouteUsage>(Material.Get(), NAME_None, RF_Transactional));
            Usage->Declaration = Declaration;
            Usage->DeclarationGuid = Declaration->VariableGuid;
        }
        if (FTurboMCPMaterial::KeyOf(Usages[1]) < FTurboMCPMaterial::KeyOf(Usages[0])) Swap(Usages[0], Usages[1]);
        auto* Reroute = Add(NewObject<UMaterialExpressionReroute>(Material.Get(), NAME_None, RF_Transactional));
        Reroute->Input.Connect(0, Usages[bReadDeleted ? 1 : 0]);
        auto* Reader = Add(NewObject<UMaterialExpressionAdd>(Material.Get(), NAME_None, RF_Transactional));
        Reader->A.Connect(0, Reroute);
        Reader->B.Connect(0, Usages[bReadDeleted ? 0 : 1]);
        Material->GetEditorOnlyData()->EmissiveColor.Connect(0, Reader);
        Material->PostEditChange();

        const FString Asset = Material->GetPathName();
        AddInfo(UTurboMCPPreviewToolset::PreviewTurboMCPMaterialBlocks(Asset));
        const FString Done = UTurboMCPEditToolset::EditTurboMCPMaterialBlocks(Asset);
        AddInfo(Done);
        TestTrue(Case + TEXT("the edit succeeds"), Done.StartsWith(TEXT("changed:")));
        TestEqual(Case + TEXT("one usage and the reroute are gone"), Material->GetExpressions().Num(), 4);
        CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
        TestTrue(Case + TEXT("both inputs read the usage that stays"),
            Reader->A.Expression == Usages[0] && Reader->B.Expression == Usages[0] && Usages[0]->Declaration == Declaration);

        // The check after the edit must find a link to a node that is not in the material.
        FTurboMCPMaterial::FPlan Read;
        FString Error;
        TestTrue(Case + TEXT("the material is read"), FTurboMCPMaterial::Plan(Asset, FTurboMCPMaterial::ERead::Blocks, FString(), false, Read, Error));
        TestEqual(Case + TEXT("no input is detached"), FTurboMCPMaterial::DetachedInputs(Read).Num(), 0);
        Reader->A.Expression = NewObject<UMaterialExpressionReroute>(Material.Get());
        const TArray<FString> Detached = FTurboMCPMaterial::DetachedInputs(Read);
        TestTrue(Case + TEXT("a detached input is found"), Detached.Num() == 1 && Detached[0] == FTurboMCPMaterial::KeyOf(Reader) + TEXT("#0"));
        Reader->A.Expression = Usages[0];
    }
    return !HasAnyErrors();
}

// A material editor and an instance editor hold their own copy and write it over the asset later. Each edit must refuse
// while the editor is open, and must work after the editor closes.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMaterialOpenEditorTest,
    "TurboMCP.Material.OpenEditorRefusal",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPMaterialOpenEditorTest::RunTest(const FString& Parameters)
{
    UAssetEditorSubsystem* Editors = GEditor ? GEditor->GetEditorSubsystem<UAssetEditorSubsystem>() : nullptr;
    if (!TestNotNull(TEXT("Asset editor subsystem"), Editors)) return false;
    UTexture2D* Original = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
    UTexture2D* Replacement = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineMaterials/DefaultDiffuse.DefaultDiffuse"));
    if (Original == nullptr || Replacement == nullptr) { AddError(TEXT("The engine textures are missing")); return false; }
    if (!TestTrue(TEXT("Both textures use the color sampler"), Original->SRGB && Replacement->SRGB)) return false;

    UPackage* Package = CreatePackage(*(TEXT("/Game/Tests/MaterialOpenEditor_") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    UMaterial* Material = NewObject<UMaterial>(Package, TEXT("M_OpenEditor"), RF_Public | RF_Standalone | RF_Transactional);
    UMaterialInstanceConstant* Instance = NewObject<UMaterialInstanceConstant>(Package, TEXT("MI_OpenEditor"), RF_Public | RF_Standalone | RF_Transactional);
    ON_SCOPE_EXIT
    {
        for (UObject* Asset : {static_cast<UObject*>(Instance), static_cast<UObject*>(Material)})
        {
            Editors->CloseAllEditorsForAsset(Asset);
            Asset->ClearFlags(RF_Public | RF_Standalone);
            Asset->MarkAsGarbage();
        }
        Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
        Package->MarkAsGarbage();
    };
    Material->MaterialDomain = MD_UI;
    FMaterialExpressionCollection& Collection = Material->GetExpressionCollection();
    auto Add = [&](UMaterialExpression* Expression, int32 X)
    {
        Expression->Material = Material;
        Expression->MaterialExpressionGuid = FGuid::NewGuid();
        Expression->MaterialExpressionEditorX = X;
        Collection.AddExpression(Expression);
    };
    auto* Sample = NewObject<UMaterialExpressionTextureSampleParameter2D>(Material, NAME_None, RF_Transactional);
    Sample->ParameterName = TEXT("Surface");
    Sample->Texture = Original;
    Sample->SamplerType = SAMPLERTYPE_Color;
    Add(Sample, 0);
    UMaterialExpressionAdd* Readers[2];
    for (int32 Index = 0; Index < 2; ++Index)
    {
        auto* Box = NewObject<UMaterialExpressionComment>(Material, NAME_None, RF_Transactional);
        Box->Material = Material;
        Box->MaterialExpressionEditorX = 400 + Index * 700; Box->MaterialExpressionEditorY = -100;
        Box->SizeX = 600; Box->SizeY = 600;
        Collection.AddComment(Box);
        Readers[Index] = NewObject<UMaterialExpressionAdd>(Material, NAME_None, RF_Transactional);
        Add(Readers[Index], Box->MaterialExpressionEditorX + 50);
        Readers[Index]->A.Connect(0, Sample);
    }
    Readers[1]->B.Connect(0, Readers[0]);
    Material->GetEditorOnlyData()->EmissiveColor.Connect(0, Readers[1]);
    Material->PostEditChange();
    Instance->SetParentEditorOnly(Material);
    Instance->PostEditChange();

    const FString Asset = Material->GetPathName();
    const TPair<const TCHAR*, TFunction<FString(bool)>> Tools[] = {
        {TEXT("Tidy"), [&](bool bEdit) { return bEdit ? UTurboMCPEditToolset::EditTurboMCPMaterialTidy(Asset) : UTurboMCPPreviewToolset::PreviewTurboMCPMaterialTidy(Asset); }},
        {TEXT("Blocks"), [&](bool bEdit) { return bEdit ? UTurboMCPEditToolset::EditTurboMCPMaterialBlocks(Asset) : UTurboMCPPreviewToolset::PreviewTurboMCPMaterialBlocks(Asset); }},
        {TEXT("LabelPromote"), [&](bool bEdit) { return bEdit ? UTurboMCPEditToolset::EditTurboMCPMaterialLabelPromote(Asset) : UTurboMCPPreviewToolset::PreviewTurboMCPMaterialLabelPromote(Asset); }}};
    const TArray<FString> Assignment = {TEXT("Surface = ") + Replacement->GetPathName()};
    const FString Notice = TEXT("close the asset editor");
    auto State = [&]()
    {
        return FString::Printf(TEXT("nodes=%d x=%d a=%s overrides=%d"), Material->GetExpressions().Num(), Readers[0]->MaterialExpressionEditorX,
            *GetNameSafe(Readers[0]->A.Expression), Instance->TextureParameterValues.Num());
    };
    const FString Before = State();
    for (const auto& Tool : Tools)
        TestFalse(FString(Tool.Key) + TEXT(": no notice while no editor is open"), Tool.Value(false).Contains(Notice));

    if (!TestTrue(TEXT("The material editor opens"), Editors->OpenEditorForAsset(Material) && Editors->FindEditorForAsset(Material, false))) return false;
    for (const auto& Tool : Tools)
    {
        const FString Planned = Tool.Value(false);
        TestTrue(FString(Tool.Key) + TEXT(": the preview still works and gives the notice"), Planned.StartsWith(TEXT("preview:")) && Planned.Contains(Notice));
        const FString Edit = Tool.Value(true);
        AddInfo(Edit);
        TestTrue(FString(Tool.Key) + TEXT(": the edit refuses and names the editor"), Edit.StartsWith(TEXT("error:")) && Edit.Contains(Notice) && Edit.Contains(TEXT("MaterialEditor")));
        TestEqual(FString(Tool.Key) + TEXT(": the refused edit changes nothing"), State(), Before);
    }
    Editors->CloseAllEditorsForAsset(Material);

    if (!TestTrue(TEXT("The instance editor opens"), Editors->OpenEditorForAsset(Instance) && Editors->FindEditorForAsset(Instance, false))) return false;
    const FString Refused = UTurboMCPEditToolset::EditTurboMCPMaterialInstanceSet(Instance->GetPathName(), Assignment);
    AddInfo(Refused);
    TestTrue(TEXT("The instance edit refuses and names the editor"), Refused.StartsWith(TEXT("error:")) && Refused.Contains(Notice) && Refused.Contains(TEXT("MaterialInstanceEditor")));
    TestEqual(TEXT("The refused instance edit changes nothing"), State(), Before);
    Editors->CloseAllEditorsForAsset(Instance);

    TestTrue(TEXT("The instance edit works after the editor closes"), UTurboMCPEditToolset::EditTurboMCPMaterialInstanceSet(Instance->GetPathName(), Assignment).StartsWith(TEXT("changed:")));
    TestTrue(TEXT("The material edit works after the editor closes"), Tools[1].Value(true).StartsWith(TEXT("changed:")));
    return !HasAnyErrors();
}
#endif
