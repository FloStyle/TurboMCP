// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionAdd.h"
#include "Materials/MaterialExpressionComment.h"
#include "Materials/MaterialExpressionComposite.h"
#include "Materials/MaterialExpressionNamedReroute.h"
#include "Materials/MaterialExpressionPinBase.h"
#include "Materials/MaterialExpressionReroute.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Engine/Texture.h"
#include "Materials/MaterialExpressionFunctionOutput.h"
#include "Materials/MaterialExpressionMaterialFunctionCall.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialFunction.h"
#include "Materials/MaterialInstanceConstant.h"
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

// Each section gives one graph that a reader reported wrongly before.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPMaterialReaderTextTest,
    "TurboMCP.Material.ReaderText", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPMaterialReaderTextTest::RunTest(const FString& Parameters)
{
    using namespace TurboMCPMaterialEditRulesTest;

    // The comment boxes of a material function. One box is also in the expression list, as CreateMaterialExpression makes it.
    {
        const TStrongObjectPtr<UPackage> Package(CreatePackage(*(TEXT("/Game/Tests/MaterialReaderText_") + FGuid::NewGuid().ToString(EGuidFormats::Digits))));
        const TStrongObjectPtr<UMaterialFunction> Function(NewObject<UMaterialFunction>(Package.Get(), TEXT("MF_ReaderText"), RF_Public | RF_Standalone));
        for (int32 Index = 0; Index < 2; ++Index)
        {
            auto* Value = NewObject<UMaterialExpressionVectorParameter>(Function.Get());
            Value->MaterialExpressionGuid = FGuid::NewGuid();
            Value->MaterialExpressionEditorX = 50 + Index * 400;
            Function->GetExpressionCollection().AddExpression(Value);
            auto* Box = NewObject<UMaterialExpressionComment>(Function.Get());
            Box->MaterialExpressionEditorX = Index * 400; Box->MaterialExpressionEditorY = -50;
            Box->SizeX = 300; Box->SizeY = 300;
            Box->Text = FString::Printf(TEXT("Function box %d"), Index);
            Function->GetExpressionCollection().AddComment(Box);
            if (Index == 1) Function->GetExpressionCollection().AddExpression(Box);
        }
        const FString Blocks = UTurboMCPReadToolset::ReadTurboMCPMaterialBlocks(Function->GetPathName(), 0);
        AddInfo(Blocks);
        TestTrue(TEXT("Each box of the function counts one time"), Blocks.Contains(TEXT("blocks: 2 comment box(es), 2 expression(s)")));
        TestTrue(TEXT("The boxes have their expressions"), Blocks.Contains(TEXT("Function box 0")) && !Blocks.Contains(TEXT("contains no expressions")));
        Function->ClearFlags(RF_Public | RF_Standalone);
        Function->MarkAsGarbage();
        Package->SetDirtyFlag(false);
        Package->MarkAsGarbage();
    }

    return !HasAnyErrors();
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

    // One input is part of a new label and of a reroute removal: the edit must succeed and remove the reroute.
    {
        FFixture Fixture;
        Fixture.AddBox(-50, -50, 1200, 800, TEXT("Producer"));
        Fixture.AddBox(1300, -50, 800, 800, TEXT("Consumer"));
        auto* Value = Fixture.Add<UMaterialExpressionVectorParameter>(0, 0);
        Value->ParameterName = TEXT("Channels");
        auto* Reroute = Fixture.Add<UMaterialExpressionReroute>(400, 0);
        Reroute->Input.Connect(1, Value);
        auto* Near = Fixture.Add<UMaterialExpressionAdd>(700, 0);
        Near->A.Connect(0, Reroute);
        auto* Far = Fixture.Add<UMaterialExpressionAdd>(1500, 0);
        Far->A.Connect(1, Value);
        Far->B.Connect(0, Near);
        const FString Asset = Fixture.Finish(Far);
        const FString Edit = UTurboMCPEditToolset::EditTurboMCPMaterialBlocks(Asset);
        AddInfo(Edit);
        TestTrue(TEXT("Label and reroute removal on one input succeed"), Edit.StartsWith(TEXT("changed:")));
        TestFalse(TEXT("The reroute is gone"), Fixture.Material->GetExpressions().ContainsByPredicate(
            [](const UMaterialExpression* Expression) { return Expression && Expression->IsA<UMaterialExpressionReroute>(); }));
        for (const UMaterialExpressionAdd* Reader : {Near, Far})
        {
            const auto* Usage = Cast<UMaterialExpressionNamedRerouteUsage>(Reader->A.Expression);
            TestTrue(TEXT("Each reader gets the original value through the label"),
                Usage && Usage->Declaration && Usage->Declaration->Input.Expression == Value && Usage->Declaration->Input.OutputIndex == 1);
        }
    }

    // A texture parameter that a material function declares can be set on an instance.
    {
        FFixture Fixture;
        UTexture* Original = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
        UTexture* Replacement = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineMaterials/DefaultDiffuse.DefaultDiffuse"));
        if (!TestNotNull(TEXT("Original texture"), Original) || !TestNotNull(TEXT("Replacement texture"), Replacement)) return false;
        auto* Function = NewObject<UMaterialFunction>(Fixture.Package.Get(), TEXT("MF_Surface"), RF_Public | RF_Transactional);
        auto* Sample = NewObject<UMaterialExpressionTextureSampleParameter2D>(Function, NAME_None, RF_Transactional);
        Sample->Function = Function;
        Sample->MaterialExpressionGuid = FGuid::NewGuid();
        Sample->ParameterName = TEXT("FunctionSurface");
        Sample->Texture = Original;
        Sample->SamplerType = SAMPLERTYPE_Color;
        Function->GetExpressionCollection().AddExpression(Sample);
        auto* Output = NewObject<UMaterialExpressionFunctionOutput>(Function, NAME_None, RF_Transactional);
        Output->Function = Function;
        Output->MaterialExpressionGuid = FGuid::NewGuid();
        Output->ConditionallyGenerateId(true);
        Output->A.Connect(0, Sample);
        Function->GetExpressionCollection().AddExpression(Output);
        auto* Call = Fixture.Add<UMaterialExpressionMaterialFunctionCall>(0, 0);
        TestTrue(TEXT("The material calls the function"), Call->SetMaterialFunction(Function));
        Fixture.Finish(Call);
        const TStrongObjectPtr<UMaterialInstanceConstant> Instance(NewObject<UMaterialInstanceConstant>(Fixture.Package.Get(), TEXT("MI_Surface"), RF_Public | RF_Transactional));
        Instance->SetParentEditorOnly(Fixture.Material.Get());
        Instance->PostEditChange();
        const FString Edit = UTurboMCPEditToolset::EditTurboMCPMaterialInstanceSet(Instance->GetPathName(), {TEXT("FunctionSurface = ") + Replacement->GetPathName()});
        AddInfo(Edit);
        UTexture* Effective = nullptr;
        TestTrue(TEXT("The function parameter is set"), Edit.StartsWith(TEXT("changed:"))
            && Instance->GetTextureParameterValue(FMaterialParameterInfo(TEXT("FunctionSurface")), Effective) && Effective == Replacement);
    }

    return !HasAnyErrors();
}
#endif
