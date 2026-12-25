// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#include "TurboMCPNameLength.h"

#include "Dom/JsonObject.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Class.h"
#include "UObject/PropertyOptional.h"
#include "UObject/UnrealType.h"

namespace
{
	/** Values, documents and tokens. A new parameter is a name until it is added here, so a mistake refuses a call and does not stop the editor. */
	const TSet<FName>& TextParameters()
	{
		static const TSet<FName> Names = {
			TEXT("Arguments"), TEXT("Changes"), TEXT("Command"), TEXT("Confirm"), TEXT("Confirmation"), TEXT("Contains"),
			TEXT("Continuation"), TEXT("Cursor"), TEXT("Default"), TEXT("Fields"), TEXT("InitialFieldsJSON"), TEXT("Key"),
			TEXT("MovableNodeIdsJson"), TEXT("Operations"), TEXT("Overrides"), TEXT("Positions"), TEXT("PreviewToken"),
			TEXT("QueryJSON"), TEXT("Revision"), TEXT("Rows"), TEXT("SampleValuesJson"), TEXT("SlotFieldsJSON"),
			TEXT("Text"), TEXT("Value"), TEXT("Variables") };
		return Names;
	}

	/** One string that holds several names. Only each name has the limit. */
	const TSet<FName>& ListParameters()
	{
		static const TSet<FName> Names = {
			TEXT("Assets"), TEXT("Checks"), TEXT("Columns"), TEXT("EntryFilter"), TEXT("Exclude"), TEXT("Filter"),
			TEXT("GraphFilter"), TEXT("Groups"), TEXT("Include"), TEXT("Inputs"), TEXT("Kinds"), TEXT("Links"),
			TEXT("MainPath"), TEXT("Names"), TEXT("NodeIds"), TEXT("Nodes"), TEXT("Options"), TEXT("Outputs"),
			TEXT("Query"), TEXT("RowFilter"), TEXT("Rules"), TEXT("Toolsets"), TEXT("Values"), TEXT("Widgets"), TEXT("Words") };
		return Names;
	}

	bool ListFits(const FString& InText)
	{
		int32 Run = 0;
		for (const TCHAR Character : InText)
		{
			const bool bSeparator = Character == TEXT(',') || Character == TEXT('|') || Character == TEXT(';')
				|| Character == TEXT('=') || Character == TEXT('\n');
			Run = bSeparator ? 0 : Run + 1;
			if (Run > TurboMCPNameLength::MaxLength) { return false; }
		}
		return true;
	}

	/** Splits "(A,B)" at the commas of its own level. False when the text is not one closed list. */
	bool SplitValueList(const FString& InText, TArray<FString>& OutParts)
	{
		if (InText.Len() < 2 || InText[0] != TEXT('(')) { return false; }
		int32 Depth = 0;
		int32 Start = 1;
		bool bQuoted = false;
		for (int32 Index = 0; Index < InText.Len(); ++Index)
		{
			const TCHAR Character = InText[Index];
			if (bQuoted && Character == TEXT('\\')) { ++Index; continue; }
			if (Character == TEXT('"')) { bQuoted = !bQuoted; }
			if (bQuoted) { continue; }
			if (Character == TEXT('(')) { ++Depth; }
			const bool bEnd = Character == TEXT(')') && --Depth == 0;
			if (bEnd || (Character == TEXT(',') && Depth == 1))
			{
				OutParts.Add(InText.Mid(Start, Index - Start).TrimStartAndEnd());
				Start = Index + 1;
			}
			if (bEnd) { return Index == InText.Len() - 1; }
		}
		return false;
	}

	/** True when each part between unquoted delimiters fits. Used for a syntax that only its own importer knows. */
	bool PartsFit(const FString& InText)
	{
		int32 Length = 0;
		bool bQuoted = false;
		for (int32 Index = 0; Index < InText.Len(); ++Index)
		{
			const TCHAR Character = InText[Index];
			if (bQuoted && Character == TEXT('\\')) { ++Index; ++Length; }
			else if (Character == TEXT('"')) { bQuoted = !bQuoted; }
			const bool bDelimiter = !bQuoted && (Character == TEXT('(') || Character == TEXT(')') || Character == TEXT(',') || Character == TEXT('='));
			Length = bDelimiter ? 0 : Length + 1;
			if (Length > TurboMCPNameLength::MaxLength) { return false; }
		}
		return true;
	}

	bool ImportFits(const FProperty* InProperty, const FString& InText, int32 InDepth)
	{
		if (TurboMCPNameLength::Fits(InText) || CastField<FStrProperty>(InProperty)) { return true; }
		// The text importer makes a name only for the table of a LOCTABLE reference.
		if (CastField<FTextProperty>(InProperty)) { return !InText.Contains(TEXT("LOCTABLE")) || PartsFit(InText); }

		const FStructProperty* Struct = CastField<FStructProperty>(InProperty);
		const FArrayProperty* Array = CastField<FArrayProperty>(InProperty);
		const FSetProperty* Set = CastField<FSetProperty>(InProperty);
		const FMapProperty* Map = CastField<FMapProperty>(InProperty);
		// The importer of any other type makes one name from the complete text.
		if (!Struct && !Array && !Set && !Map) { return CastField<FOptionalProperty>(InProperty) && PartsFit(InText); }

		constexpr int32 MaxDepth = 32;
		if (InDepth >= MaxDepth) { return false; }
		TArray<FString> Parts;
		if ((Struct && (Struct->Struct->StructFlags & STRUCT_ImportTextItemNative)) || !SplitValueList(InText.TrimStartAndEnd(), Parts)) { return PartsFit(InText); }
		for (const FString& Part : Parts)
		{
			if (TurboMCPNameLength::Fits(Part)) { continue; }
			if (Struct)
			{
				FString Key, Value;
				if (!Part.Split(TEXT("="), &Key, &Value) || !TurboMCPNameLength::Fits(Key)) { return false; }
				const FName Name(*Key.TrimStartAndEnd());
				const FProperty* Field = Struct->Struct->FindPropertyByName(Name);
				if (!Field) { Field = Struct->Struct->CustomFindProperty(Name); }
				// The complete part counts here, because the engine can read another field name from it, for example a quoted one.
				if (Field ? !ImportFits(Field, Value.TrimStartAndEnd(), InDepth + 1) : !PartsFit(Part)) { return false; }
			}
			else if (Map)
			{
				TArray<FString> Pair;
				if (!SplitValueList(Part, Pair) || Pair.Num() != 2) { return PartsFit(InText); }
				if (!ImportFits(Map->KeyProp, Pair[0], InDepth + 1) || !ImportFits(Map->ValueProp, Pair[1], InDepth + 1)) { return false; }
			}
			else if (!ImportFits(Array ? Array->Inner : Set->ElementProp, Part, InDepth + 1)) { return false; }
		}
		return true;
	}
}

FString TurboMCPNameLength::Limit()
{
	return FString::Printf(TEXT("a name or a path has at most %d characters"), MaxLength);
}

bool TurboMCPNameLength::FitsPin(const FEdGraphPinType& InType, const FString& InLiteral)
{
	const FName Category = InType.PinCategory;
	return Fits(InLiteral) || (Category != UEdGraphSchema_K2::PC_Name && Category != UEdGraphSchema_K2::PC_Object
		&& Category != UEdGraphSchema_K2::PC_Class && Category != UEdGraphSchema_K2::PC_Interface
		&& Category != UEdGraphSchema_K2::PC_SoftObject && Category != UEdGraphSchema_K2::PC_SoftClass
		&& !Cast<UEnum>(InType.PinSubCategoryObject.Get()));
}

bool TurboMCPNameLength::FitsImport(const FProperty& InProperty, const FString& InText)
{
	return ImportFits(&InProperty, InText, 0);
}

bool TurboMCPNameLength::CheckArguments(const UFunction& InFunction, const FString& InJson, FString& OutError)
{
	// No argument can be too long when the complete input is short. This is the usual call.
	if (Fits(InJson)) { return true; }
	TSharedPtr<FJsonObject> Object;
	// The tool call itself reports input that is not valid JSON.
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(InJson), Object) || !Object) { return true; }

	for (TFieldIterator<FProperty> It(&InFunction); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_ReturnParm) || TextParameters().Contains(It->GetFName())) { continue; }
		const bool bArray = CastField<FArrayProperty>(*It) != nullptr;
		if (!bArray && !CastField<FStrProperty>(*It)) { continue; }
		// The values of a property list are free text. The same parameter name is a list of names in an enum tool.
		if (bArray && It->GetFName() == TEXT("Values")) { continue; }
		for (const auto& Pair : Object->Values)
		{
			const FString Key(*Pair.Key);
			if (!Pair.Value.IsValid() || !Key.Equals(It->GetName(), ESearchCase::IgnoreCase)) { continue; }
			TArray<TSharedPtr<FJsonValue>> Single;
			const TArray<TSharedPtr<FJsonValue>>* Values = &Single;
			if (!bArray) { Single.Add(Pair.Value); }
			else if (!Pair.Value->TryGetArray(Values)) { continue; }
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				FString Text;
				if (!Value.IsValid() || !Value->TryGetString(Text)) { continue; }
				if (!bArray && ListParameters().Contains(It->GetFName()) ? ListFits(Text) : Fits(Text)) { continue; }
				OutError = FString::Printf(TEXT("error: argument '%s' is too long: %s. This call did not execute."), *Key, *Limit());
				return false;
			}
		}
	}
	return true;
}
