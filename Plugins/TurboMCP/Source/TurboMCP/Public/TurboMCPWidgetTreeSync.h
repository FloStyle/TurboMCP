// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "Containers/Array.h"
#include "Containers/UnrealString.h"
#include "CoreTypes.h"
#include "TurboMCPWidgetTreeText.h"

class UBaseWidgetBlueprint;
class UWidget;

/** Reads the designer tree of a Widget Blueprint in slot order. Every function is a pure read. */
class FTurboMCPWidgetTreeSync
{
public:
	/** Fills OutTree from the designer tree. OutTree.bHasTree is false when the Blueprint has no root widget. */
	static bool Walk(UBaseWidgetBlueprint* InWidgetBlueprint,
		TurboMCPWidgetTreeText::FTree& OutTree,
		FString& OutError);

	/** The designer tree as text, with the coverage limits. Gives an "error:" line when the asset is not a Widget Blueprint. */
	static FString Read(const FString& Asset);

	/** Stored Designer navigation rules for one widget. This is not observed runtime focus. */
	static FString ReadDesignerNavigation(const UWidget* Widget);

	/** Compact Designer context for one widget. Empty when each value is the default. */
	static FString ReadDesignerContext(const UWidget* Widget);
};
