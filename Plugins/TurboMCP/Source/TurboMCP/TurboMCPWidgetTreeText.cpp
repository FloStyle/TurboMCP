// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPWidgetTreeText.h"

namespace
{
	const TCHAR* TreeFormName = TEXT("widget-tree");
	const TCHAR* ClauseWidget = TEXT("widget");
	const TCHAR* ClauseSlot = TEXT("slot");
	const TCHAR* ClauseProperty = TEXT("property");
	const TCHAR* KeywordVariable = TEXT(":variable");
	const TCHAR* KeywordOwner = TEXT(":owned-by");

	using TurboMCPWidgetTreeText::FAssignment;
	using TurboMCPWidgetTreeText::FNode;

	/** True when the value needs no quotes: nothing in it ends a token or starts a comment. */
	bool IsPlainValue(const FString& InValue)
	{
		if (InValue.IsEmpty() || InValue.StartsWith(TEXT(":")))
		{
			return false;
		}
		for (const TCHAR C : InValue)
		{
			if (C == TEXT(' ') || C == TEXT('\t') || C == TEXT('\n') || C == TEXT('\r')
				|| C == TEXT('(') || C == TEXT(')') || C == TEXT('"') || C == TEXT(';'))
			{
				return false;
			}
		}
		return true;
	}

	FString WriteValue(const FString& InValue)
	{
		if (IsPlainValue(InValue))
		{
			return InValue;
		}
		FString Escaped = InValue;
		Escaped.ReplaceInline(TEXT("\\"), TEXT("\\\\"));
		Escaped.ReplaceInline(TEXT("\""), TEXT("\\\""));
		Escaped.ReplaceInline(TEXT(";"), TEXT("\\;"));
		return FString::Printf(TEXT("\"%s\""), *Escaped);
	}

	/** Writes one node and then its children in the order held, which is the slot order. */
	void RenderNode(const FNode& InNode, const FString& InPad, FString& Out)
	{
		const FString Inner = InPad + TEXT("  ");

		Out += FString::Printf(TEXT("(%s %s :class %s :path %s"),
			ClauseWidget, *InNode.Name, *InNode.ClassName, *InNode.Path);
		if (InNode.bIsVariable)
		{
			Out += FString::Printf(TEXT(" %s"), KeywordVariable);
		}
		if (!InNode.Owner.IsEmpty())
		{
			Out += FString::Printf(TEXT(" %s %s"), KeywordOwner, *WriteValue(InNode.Owner));
		}

		if (InNode.Slot.Num() > 0)
		{
			Out += TEXT("\n") + Inner + FString::Printf(TEXT("(%s"), ClauseSlot);
			for (const FAssignment& Assignment : InNode.Slot)
			{
				Out += FString::Printf(TEXT(" %s=%s"), *Assignment.Name, *WriteValue(Assignment.Value));
			}
			Out += TEXT(")");
		}

		if (InNode.Properties.Num() > 0)
		{
			Out += TEXT("\n") + Inner + FString::Printf(TEXT("(%s"), ClauseProperty);
			for (const FAssignment& Assignment : InNode.Properties)
			{
				Out += FString::Printf(TEXT(" %s=%s"), *Assignment.Name, *WriteValue(Assignment.Value));
			}
			Out += TEXT(")");
		}

		for (const FNode& Child : InNode.Children)
		{
			Out += TEXT("\n") + Inner;
			RenderNode(Child, Inner, Out);
		}

		Out += TEXT(")");
	}
}

FString TurboMCPWidgetTreeText::Render(const FTree& InTree, int32 InIndent)
{
	FString Out;
	const FString Pad = FString::ChrN(InIndent, TEXT(' '));

	if (InTree.bHasTree)
	{
		Out += Pad + FString::Printf(TEXT("(%s\n"), TreeFormName);
		RenderNode(InTree.Root, Pad, Out);
		Out += TEXT(")");
	}
	for (const FNamedSlot& NamedSlot : InTree.NamedSlots)
	{
		if (!Out.IsEmpty())
		{
			Out += TEXT("\n");
		}
		Out += Pad + FString::Printf(TEXT("(named-slot %s\n"), *WriteValue(NamedSlot.Name));
		RenderNode(NamedSlot.Content, Pad, Out);
		Out += TEXT(")");
	}
	return Out;
}
