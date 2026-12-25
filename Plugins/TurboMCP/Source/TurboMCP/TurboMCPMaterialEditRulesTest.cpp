// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionAdd.h"
#include "Materials/MaterialExpressionComment.h"
#include "Materials/MaterialExpressionComposite.h"
#include "Materials/MaterialExpressionPinBase.h"
#include "Materials/MaterialExpressionReroute.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Tools/TurboMCPToolsets.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

namespace TurboMCPMaterialEditRulesTest
{
    /** A disposable, unsaved material. */
    struct FFixture
    {
        TStrongObjectPtr<UPackage> Package;
        TStrongObjectPtr<UMaterial> Material;

        FFixture()
            : Package(CreatePackage(*(TEXT("/Game/Tests/MaterialEditRules_") + FGuid::NewGuid().ToString(EGuidFormats::Digits))))
            , Material(NewObject<UMaterial>(Package.Get(), TEXT("M_EditRules"), RF_Public | RF_Standalone | RF_Transactional))
        {
            Material->MaterialDomain = MD_UI;
        }

        ~FFixture()
        {
            Material->ClearFlags(RF_Public | RF_Standalone);
            Material->MarkAsGarbage();
            Package->SetDirtyFlag(false);
            Package->MarkAsGarbage();
        }

        template <typename ExpressionType>
        ExpressionType* Add(int32 X, int32 Y)
        {
            ExpressionType* Expression = NewObject<ExpressionType>(Material.Get(), NAME_None, RF_Transactional);
            Expression->Material = Material.Get();
            Expression->MaterialExpressionGuid = FGuid::NewGuid();
            Expression->MaterialExpressionEditorX = X;
            Expression->MaterialExpressionEditorY = Y;
            Material->GetExpressionCollection().AddExpression(Expression);
            return Expression;
        }

        UMaterialExpressionComment* AddBox(int32 X, int32 Y, int32 Width, int32 Height, const TCHAR* Text)
        {
            auto* Box = NewObject<UMaterialExpressionComment>(Material.Get(), NAME_None, RF_Transactional);
            Box->Material = Material.Get();
            Box->MaterialExpressionEditorX = X;
            Box->MaterialExpressionEditorY = Y;
            Box->SizeX = Width;
            Box->SizeY = Height;
            Box->Text = Text;
            Material->GetExpressionCollection().AddComment(Box);
            return Box;
        }

        /** Connects the last value and gives the engine the finished graph. */
        FString Finish(UMaterialExpression* Result)
        {
            Material->GetEditorOnlyData()->EmissiveColor.Connect(0, Result);
            Material->PostEditChange();
            return Material->GetPathName();
        }
    };
}

// Each section gives one graph that an edit or its answer got wrong before.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMaterialEditRulesTest,
    "TurboMCP.Material.EditRules", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPMaterialEditRulesTest::RunTest(const FString& Parameters)
{
    using namespace TurboMCPMaterialEditRulesTest;

    // A collapsed graph: previews and edits refuse, and the readers say that the material has one.
    {
        FFixture Fixture;
        auto* Value = Fixture.Add<UMaterialExpressionVectorParameter>(0, 0);
        Value->ParameterName = TEXT("Channels");
        auto* Composite = Fixture.Add<UMaterialExpressionComposite>(300, 0);
        auto* Entry = Fixture.Add<UMaterialExpressionPinBase>(0, 0);
        auto* Exit = Fixture.Add<UMaterialExpressionPinBase>(600, 0);
        auto* Gateway = Fixture.Add<UMaterialExpressionReroute>(0, 0);
        auto* Outlet = Fixture.Add<UMaterialExpressionReroute>(600, 0);
        for (UMaterialExpression* Inner : {static_cast<UMaterialExpression*>(Entry), static_cast<UMaterialExpression*>(Exit),
                static_cast<UMaterialExpression*>(Gateway), static_cast<UMaterialExpression*>(Outlet)})
            Inner->SubgraphExpression = Composite;
        Entry->ReroutePins.Emplace(TEXT("In"), Gateway);
        Exit->ReroutePins.Emplace(TEXT("Out"), Outlet);
        Composite->InputExpressions = Entry;
        Composite->OutputExpressions = Exit;
        Gateway->Input.Connect(1, Value);
        Outlet->Input.Connect(0, Gateway);
        const FString Asset = Fixture.Finish(Outlet);
        const int32 Count = Fixture.Material->GetExpressions().Num();
        for (const FString& Answer : {UTurboMCPPreviewToolset::PreviewTurboMCPMaterialTidy(Asset), UTurboMCPEditToolset::EditTurboMCPMaterialTidy(Asset),
                UTurboMCPPreviewToolset::PreviewTurboMCPMaterialBlocks(Asset), UTurboMCPEditToolset::EditTurboMCPMaterialBlocks(Asset),
                UTurboMCPPreviewToolset::PreviewTurboMCPMaterialLabelPromote(Asset), UTurboMCPEditToolset::EditTurboMCPMaterialLabelPromote(Asset)})
        {
            AddInfo(Answer);
            TestTrue(TEXT("Collapsed graph refused with a reason"), Answer.StartsWith(TEXT("error:")) && Answer.Contains(TEXT("does not support collapsed graphs")));
        }
        TestEqual(TEXT("Collapsed graph: the refusal changes nothing"), Fixture.Material->GetExpressions().Num(), Count);
        for (const FString& Answer : {UTurboMCPReadToolset::ReadTurboMCPMaterialLoad(Asset, false, 0),
                UTurboMCPReadToolset::ReadTurboMCPMaterialBlocks(Asset, 0), UTurboMCPReadToolset::ReadTurboMCPMaterialLabels(Asset)})
            TestTrue(TEXT("Collapsed graph: the reader reports it"), Answer.Contains(TEXT("1 collapsed graph(s)")));
    }

    return !HasAnyErrors();
}
#endif
