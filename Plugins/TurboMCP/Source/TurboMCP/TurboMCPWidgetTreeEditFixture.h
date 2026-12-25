// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "Blueprint/UserWidget.h"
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
