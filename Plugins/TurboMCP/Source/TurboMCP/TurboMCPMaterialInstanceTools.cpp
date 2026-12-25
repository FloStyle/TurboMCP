// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#include "Tools/TurboMCPToolsets.h"

#include "Materials/Material.h"
#include "Materials/MaterialExpressionTextureSampleParameter.h"
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialParameters.h"
#include "Engine/Texture.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

#include "TurboMCPAssetResolver.h"
#include "TurboMCPMaterial.h"
#include "TurboMCPMaterialInstance.h"
#include "TurboMCPResult.h"
#include "TurboMCPRollback.h"
#include "TurboMCPToolError.h"
#include "TurboMCPTransactionGuard.h"
#include "TurboMCPNameLength.h"

FString UTurboMCPReadToolset::ReadTurboMCPMaterialInstance(const FString& Asset)
{
	if (Asset.TrimStartAndEnd().IsEmpty())
	{
		return TEXT("error: no asset given. Pass a material instance, for example MI_TurboMCPFixture.");
	}

	FTurboMCPMaterialInstance::FResult Result;
	FString Error;
	if (!FTurboMCPMaterialInstance::Read(Asset, Result, Error))
	{
		return Error;
	}

	return FTurboMCPMaterialInstance::Render(Result);
}

namespace
{
	struct FTextureOverride
	{
		FMaterialParameterInfo Parameter;
		FString Name;
		UTexture* Texture = nullptr;
	};

	bool IsSamplerCompatible(const EMaterialSamplerType SamplerType, const UTexture* Texture)
	{
		if (Texture == nullptr)
		{
			return false;
		}
		// Only the color samplers are checked. The engine does not validate an instance override, so a wrong
		// texture for another sampler, for example Normal or Masks, is accepted. The tool text states this limit.
		if (SamplerType == SAMPLERTYPE_Color)
		{
			return Texture->SRGB;
		}
		if (SamplerType == SAMPLERTYPE_LinearColor)
		{
			return !Texture->SRGB;
		}
		return true;
	}

	UMaterialExpressionTextureSampleParameter* FindTextureParameter(UMaterialInstanceConstant* Instance,
		const FName ParameterName)
	{
		TSet<const UMaterialInterface*> Visited;
		for (UMaterialInterface* Link = Instance != nullptr ? Instance->Parent : nullptr;
			Link != nullptr && !Visited.Contains(Link); Link = Cast<UMaterialInstance>(Link) != nullptr
				? Cast<UMaterialInstance>(Link)->Parent : nullptr)
		{
			Visited.Add(Link);
			const UMaterial* Material = Cast<UMaterial>(Link);
			if (Material == nullptr)
			{
				continue;
			}
			// The declared parameters include those of each material function that the material calls.
			TArray<UMaterialExpressionTextureSampleParameter*> TextureParameters;
			Material->GetAllExpressionsInMaterialAndFunctionsOfType(TextureParameters);
			for (UMaterialExpressionTextureSampleParameter* TextureParameter : TextureParameters)
			{
				if (TextureParameter->ParameterName == ParameterName)
				{
					return TextureParameter;
				}
			}
		}
		return nullptr;
	}
}

FString UTurboMCPEditToolset::EditTurboMCPMaterialInstanceSet(const FString& Asset,
	const TArray<FString>& Overrides)
{
	if (Asset.TrimStartAndEnd().IsEmpty())
	{
		return TEXT("error: no material instance given.");
	}
	if (Overrides.Num() == 0)
	{
		return TEXT("error: no overrides given. Pass entries in the form Parameter = /Path/Texture.Asset.");
	}
	if (!IsInGameThread() || GEditor == nullptr || GEditor->IsPlaySessionInProgress()
		|| TurboMCPTransactionGuard::IsForeignTransactionActive())
	{
		return TEXT("error: texture overrides require an idle editor outside PIE and active transactions; nothing was written.");
	}

	FTurboMCPAssetResolver::FResolved Resolved;
	const FString ResolveError = FTurboMCPAssetResolver::Resolve(Asset, Resolved);
	if (!ResolveError.IsEmpty())
	{
		return FTurboMCPToolError::AsError(ResolveError);
	}
	UMaterialInstanceConstant* Instance = LoadObject<UMaterialInstanceConstant>(nullptr,
		*Resolved.ObjectPath);
	if (Instance == nullptr)
	{
		return FString::Printf(TEXT("error: %s is not a Material Instance Constant."), *Resolved.ObjectPath);
	}

	TMap<FMaterialParameterInfo, FMaterialParameterMetadata> Declared;
	Instance->GetAllParametersOfType(EMaterialParameterType::Texture, Declared);
	TArray<FString> DeclaredNames;
	for (const TPair<FMaterialParameterInfo, FMaterialParameterMetadata>& Pair : Declared)
	{
		DeclaredNames.Add(Pair.Key.Name.ToString());
	}
	DeclaredNames.Sort();

	TArray<FTextureOverride> Planned;
	TSet<FName> RequestedNames;
	for (const FString& Entry : Overrides)
	{
		FString Name;
		FString TextureAsset;
		if (!Entry.Split(TEXT("="), &Name, &TextureAsset))
		{
			return FString::Printf(TEXT("error: '%s' is not Parameter = texture."), *Entry);
		}
		Name = Name.TrimStartAndEnd();
		TextureAsset = TextureAsset.TrimStartAndEnd();
        if (!TurboMCPNameLength::Fits(Name)) return TEXT("error: a texture parameter name is too long: ") + TurboMCPNameLength::Limit() + TEXT("; nothing was written.");
        if (RequestedNames.Contains(FName(*Name)))
            return FString::Printf(TEXT("error: texture parameter '%s' is requested more than once; send one value per parameter; nothing was written."), *Name);
        RequestedNames.Add(FName(*Name));
		const TPair<FMaterialParameterInfo, FMaterialParameterMetadata>* DeclaredPair = nullptr;
		for (const TPair<FMaterialParameterInfo, FMaterialParameterMetadata>& Pair : Declared)
		{
			if (Pair.Key.Name.ToString().Equals(Name, ESearchCase::IgnoreCase))
			{
                if (DeclaredPair != nullptr)
                    return FString::Printf(TEXT("error: texture parameter '%s' is ambiguous across layers or blends; this tool accepts only unique parameter names; nothing was written."), *Name);
                DeclaredPair = &Pair;
			}
		}
		if (DeclaredPair == nullptr)
		{
			return FString::Printf(TEXT("error: texture parameter '%s' is not declared by %s. Known texture parameters: %s."),
				*Name, *Resolved.ObjectPath,
				DeclaredNames.Num() > 0 ? *FString::Join(DeclaredNames, TEXT(", ")) : TEXT("(none)"));
		}

		FTurboMCPAssetResolver::FResolved TextureResolved;
		const FString TextureResolveError = FTurboMCPAssetResolver::Resolve(TextureAsset, TextureResolved);
		if (!TextureResolveError.IsEmpty())
		{
			return FTurboMCPToolError::AsError(TextureResolveError);
		}
		UTexture* Texture = LoadObject<UTexture>(nullptr, *TextureResolved.ObjectPath);
		if (Texture == nullptr)
		{
			return FString::Printf(TEXT("error: %s is not a texture."), *TextureResolved.ObjectPath);
		}

		UMaterialExpressionTextureSampleParameter* Expression = FindTextureParameter(Instance,
			DeclaredPair->Key.Name);
		if (Expression == nullptr)
		{
			return FString::Printf(TEXT("error: texture parameter '%s' has no editable texture-sampler expression."),
				*DeclaredPair->Key.Name.ToString());
		}
		if (!IsSamplerCompatible(Expression->SamplerType, Texture))
		{
			return FString::Printf(TEXT("error: texture '%s' is incompatible with parameter '%s': sampler %s requires a texture with %s."),
				*Texture->GetPathName(), *DeclaredPair->Key.Name.ToString(),
				*UEnum::GetValueAsString(Expression->SamplerType),
				Expression->SamplerType == SAMPLERTYPE_LinearColor ? TEXT("linear (sRGB disabled)") : TEXT("sRGB enabled"));
		}

		FTextureOverride& Override = Planned.AddDefaulted_GetRef();
		Override.Parameter = DeclaredPair->Key;
		Override.Name = DeclaredPair->Key.Name.ToString();
		Override.Texture = Texture;
	}

    TArray<const FTextureOverride*> Pending;
    Pending.Reserve(Planned.Num());
    for (const FTextureOverride& Override : Planned)
    {
        const bool bAlreadyLocal = Instance->TextureParameterValues.ContainsByPredicate(
            [&](const FTextureParameterValue& Value) { return Value.ParameterInfo == Override.Parameter && Value.ParameterValue == Override.Texture; });
        if (!bAlreadyLocal) Pending.Add(&Override);
    }
    if (Pending.IsEmpty())
        return FString::Printf(TEXT("unchanged: %s already stores all %d requested texture override(s); no compile or save was requested."), *Resolved.ObjectPath, Planned.Num());
    if (const FString Open = FTurboMCPMaterial::OpenEditorRefusal(Instance); !Open.IsEmpty())
        return TEXT("error: ") + Open + TEXT(" Nothing was written.");
    const int32 ChangedCount = Pending.Num();
    // The copy is the rollback reference: an undo return value does not prove restoration.
    const TArray<FTextureParameterValue> Original = Instance->TextureParameterValues;
    const bool bWasDirty = Instance->GetOutermost()->IsDirty();
    FScopedTransaction Transaction(TurboMCPTransactionGuard::TransactionContext,
        NSLOCTEXT("TurboMCP", "MaterialInstanceSet", "TurboMCP set texture overrides"), nullptr);
    Instance->Modify();
    for (const FTextureOverride* Override : Pending)
        Instance->SetTextureParameterValueEditorOnly(Override->Parameter, Override->Texture);
    Instance->PostEditChange();
    for (const FTextureOverride& Override : Planned)
    {
        UTexture* Actual = nullptr;
        if (Instance->GetTextureParameterValue(Override.Parameter, Actual) && Actual == Override.Texture) continue;
        const ETurboMCPUndo Undo = FTurboMCPRollback::EndAndUndo();
        if ((Undo == ETurboMCPUndo::Undone || Undo == ETurboMCPUndo::NothingToUndo) && Instance->TextureParameterValues == Original)
        {
            Instance->GetOutermost()->SetDirtyFlag(bWasDirty);
            return FString::Printf(TEXT("error: texture override '%s' did not read back as requested; %s; the previous overrides are in place; rollback=complete; nothing was saved."), *Override.Name, FTurboMCPRollback::Describe(Undo));
        }
        return TurboMCPFail(ETurboMCPRefusal::VerifyFailed, FString::Printf(TEXT("partial: texture override '%s' did not read back as requested; %s; the previous overrides are not confirmed; changes may remain; rollback=failed; inspect the instance before saving or retrying."),
            *Override.Name, FTurboMCPRollback::Describe(Undo)), ETurboMCPResultRollback::Failed);
    }

	FTurboMCPMaterialInstance::FResult Result;
	FString ReadError;
	if (!FTurboMCPMaterialInstance::Read(Asset, Result, ReadError))
	{
		return TurboMCPFail(ETurboMCPRefusal::VerifyFailed, FString::Printf(TEXT("partial: overrides were written as one undo step but the instance report failed: %s; inspect before saving or retrying; no rollback was attempted."), *ReadError), ETurboMCPResultRollback::NotSupported);
	}
	return FString::Printf(TEXT("changed: %d texture override(s); effective texture values verified; rendered appearance not verified; one undo step; save=not_requested\n%s"), ChangedCount,
		*FTurboMCPMaterialInstance::Render(Result));
}
