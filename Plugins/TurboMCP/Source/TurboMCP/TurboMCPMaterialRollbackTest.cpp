// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "MaterialShared.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionAdd.h"
#include "Materials/MaterialExpressionAppendVector.h"
#include "Materials/MaterialExpressionComment.h"
#include "Materials/MaterialExpressionNamedReroute.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPMaterialBlocks.h"
#include "TurboMCPMaterialLabelsPromote.h"
#include "TurboMCPMaterialTidy.h"
#include "UObject/Package.h"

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
                return FTurboMCPMaterialBlocks::Apply(Plan, Note);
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

            const FString Failed = Tool.Fail(Asset);
            AddInfo(Label + TEXT(" failure: ") + Failed.Left(1200));
            TestTrue(Label + TEXT(": the injected failure is reported"), Failed.StartsWith(TEXT("FAILED")));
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
#endif
