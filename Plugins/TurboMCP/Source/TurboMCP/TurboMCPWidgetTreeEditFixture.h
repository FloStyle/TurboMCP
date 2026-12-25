// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "Blueprint/UserWidget.h"
#include "Components/PanelSlot.h"
#include "Components/VerticalBox.h"
#include "UObject/SoftObjectPath.h"
#include "TurboMCPWidgetTreeEditFixture.generated.h"

class UTextBlock;

/** Parent class for the widget edit tests. A test makes the class Blueprintable while it runs. */
UCLASS(Abstract, NotBlueprintable, HideDropDown)
class UTurboMCPWidgetTreeEditFixture : public UUserWidget
{
	GENERATED_BODY()

public:
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> Title;

	UPROPERTY(EditAnywhere, NoClear, Category = "TurboMCP Test")
	TObjectPtr<UObject> Required;
};

/** Slot for the widget edit tests. Its change hook writes another letter case, as a native class can do. */
UCLASS(NotBlueprintable, HideDropDown)
class UTurboMCPWidgetTreeEditSlot : public UPanelSlot
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category = "TurboMCP Test")
	FString Label;

	UPROPERTY(EditAnywhere, Category = "TurboMCP Test")
	FSoftObjectPath Icon;

#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& Event) override
	{
		Label.ToUpperInline();
		Super::PostEditChangeProperty(Event);
	}
#endif
};

/** Panel for the widget edit tests. The Experimental specifier hides the class in the designer palette. */
UCLASS(Experimental, NotBlueprintable, HideDropDown)
class UTurboMCPWidgetTreeEditPanel : public UVerticalBox
{
	GENERATED_BODY()

protected:
	virtual UClass* GetSlotClass() const override { return UTurboMCPWidgetTreeEditSlot::StaticClass(); }
};
