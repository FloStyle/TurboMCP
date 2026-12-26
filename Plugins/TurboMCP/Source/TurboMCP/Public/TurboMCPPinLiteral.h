// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "CoreMinimal.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "UObject/SoftObjectPath.h"

/** The rules for a literal default that the pin default tool, Append and Patch share. */
namespace TurboMCPPinLiteral
{
/** A literal in the three fields that a pin stores. */
struct FValue
{
	FString String;
	TObjectPtr<UObject> Object = nullptr;
	FText Text;

	/** True when the pin holds this value. The comparison is case-sensitive, because `==` of `FString` is not. */
	bool Matches(const UEdGraphPin& Pin) const
	{
		return Pin.DefaultValue.Equals(String, ESearchCase::CaseSensitive) && Pin.DefaultObject == Object
			&& Pin.DefaultTextValue.EqualTo(Text);
	}
};

/** Empty, or the refusal for a split pin. The compiler reads only the sub pins, so an edit of the parent has no effect. */
inline FString SplitPinIssue(const UEdGraphPin& Pin)
{
	if (Pin.SubPins.IsEmpty()) return FString();
	TArray<FString> Names;
	Names.Reserve(Pin.SubPins.Num());
	for (const UEdGraphPin* Sub : Pin.SubPins)
	{
		if (Sub != nullptr) Names.Add(Sub->PinName.ToString());
	}
	return FString::Printf(TEXT("pin '%s' is split, so its own value and links have no effect; use its sub pins: %s"),
		*Pin.PinName.ToString(), *FString::Join(Names, TEXT(", ")));
}

/**
 * Empty, or the reason why the pin must not get the literal. Call it before the engine reads the literal.
 *
 * Refuses a name that is too long. The schema accepts such a literal, and then each compile of the saved asset stops
 * the editor. Refuses also a struct value that the import does not store completely, because the schema checks only
 * Vector, Rotator, Transform and LinearColor, and the compiler ignores a bad member of any other struct.
 * The import of a struct can load an object that the literal names, as the compile does.
 */
FString LiteralIssue(const UEdGraphPin& Pin, const FString& Literal);

/**
 * Reads the literal by the type of the pin. Does not change the pin. It can load the named object. For a text pin it
 * can add the localization namespace of the package.
 *
 * @return False with a reason when the pin is split, when LiteralIssue or the schema refuses the value, or when a hard reference
 *         names an object that does not load. The engine alone turns that path into an empty reference.
 * @param bKeepTextIdentity Keeps the namespace of a localized text exactly as the literal gives it.
 */
inline bool Parse(const UEdGraphSchema_K2& Schema, const UEdGraphPin& Pin, const FString& Literal, FValue& Out, FString& OutError,
	bool bKeepTextIdentity = false)
{
	OutError = SplitPinIssue(Pin);
	if (OutError.IsEmpty()) OutError = LiteralIssue(Pin, Literal);
	if (!OutError.IsEmpty()) return false;
	Schema.GetPinDefaultValuesFromString(Pin.PinType, Pin.GetOwningNode(), Literal, Out.String, Out.Object, Out.Text, bKeepTextIdentity);
	const FName Category = Pin.PinType.PinCategory;
	const bool bHardReference = Category == UEdGraphSchema_K2::PC_Object || Category == UEdGraphSchema_K2::PC_Class
		|| Category == UEdGraphSchema_K2::PC_Interface;
	if (bHardReference && Out.Object == nullptr && Out.String.IsEmpty()
		&& !Literal.IsEmpty() && !Literal.Equals(TEXT("None"), ESearchCase::IgnoreCase))
	{
		OutError = FString::Printf(TEXT("the path '%s' does not load an object; correct the path, or write None to clear the reference"), *Literal);
		return false;
	}
	OutError = Schema.IsPinDefaultValid(&Pin, Out.String, Out.Object, Out.Text);
	return OutError.IsEmpty();
}

/** Empty, or a note for a soft reference to an asset that does not exist. The pin keeps such a path. */
inline FString MissingAssetNote(const UEdGraphPin& Pin, const FString& Path)
{
	const FName Category = Pin.PinType.PinCategory;
	if (Pin.PinType.IsContainer() || (Category != UEdGraphSchema_K2::PC_SoftObject && Category != UEdGraphSchema_K2::PC_SoftClass)) return FString();
	const FSoftObjectPath Reference(Path);
	if (Reference.IsNull() || Reference.ResolveObject() != nullptr) return FString();
	// The registry lists a Blueprint, not its generated class.
	FString Asset = Reference.GetWithoutSubPath().ToString();
	const IAssetRegistry& Registry = IAssetRegistry::GetChecked();
	bool bExists = Registry.GetAssetByObjectPath(FSoftObjectPath(Asset)).IsValid();
	if (!bExists && Asset.RemoveFromEnd(TEXT("_C"), ESearchCase::CaseSensitive))
	{
		bExists = Registry.GetAssetByObjectPath(FSoftObjectPath(Asset)).IsValid();
	}
	return bExists ? FString() : FString::Printf(TEXT("note: pin '%s' keeps the soft reference '%s', but this asset does not exist"),
		*Pin.PinName.ToString(), *Path);
}
}
