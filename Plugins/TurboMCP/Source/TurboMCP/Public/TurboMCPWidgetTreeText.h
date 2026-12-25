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

/**
 * The text form of a widget tree, for the read tools. It is an inspection format: no tool reads it back.
 *
 *     (widget-tree
 *     (widget Root :class Overlay :path Root
 *       (widget Card :class Border :path Root/Card
 *         (slot padding=4,4,4,4)
 *         (widget PriceText :class TextBlock :path Root/Card/PriceText :variable))))
 *
 * Children have the slot order of their panel. The slot clause has the values of the parent slot, and the
 * property clause has the values of the widget itself. An inner widget of a placed user widget has
 * ":owned-by <package>": only that Widget Blueprint can change it. Content that the asset puts in a named
 * slot of its parent class follows the tree, one (named-slot <name> ...) form for each slot.
 */
namespace TurboMCPWidgetTreeText
{
	/** One property or slot value. */
	struct FAssignment
	{
		FString Name;
		FString Value;
	};

	/** One widget, with its children in slot order. */
	struct FNode
	{
		FString Name;
		FString ClassName;
		bool bIsVariable = false;

		/** The package of the Widget Blueprint that owns the widget. Empty when the read asset owns it. */
		FString Owner;

		/** The names from the root to this widget, with "/" between them. */
		FString Path;

		TArray<FAssignment> Slot;
		TArray<FAssignment> Properties;
		TArray<FNode> Children;
	};

	/** Content for a named slot that the parent class declares. */
	struct FNamedSlot
	{
		FString Name;
		FNode Content;
	};

	struct FTree
	{
		/** False when the Widget Blueprint has no root widget. */
		bool bHasTree = false;
		FNode Root;

		/** The filled named slots of the parent class. A Widget Blueprint without a root can have them. */
		TArray<FNamedSlot> NamedSlots;
	};

	/** Writes the tree. InIndent is the column of the first line. */
	FString Render(const FTree& InTree, int32 InIndent = 0);
}
