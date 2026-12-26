// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#include "TurboMCPNameLength.h"

#include "Dom/JsonObject.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "TurboMCPGraphTextLex.h"
#include "UObject/Class.h"
#include "UObject/UnrealType.h"

namespace
{
	enum class EContent : uint8
	{
		/** The complete text is one name or one path. */
		Name,
		/** Several names with separators between them. */
		List,
		/** JSON in which each key and each string is a name. */
		JsonNames,
		/** JSON in which each key is a name. The values are free text. */
		JsonKeys,
		/** The graph text of the reader. */
		Graph,
		/** Free text. The tool that reads names from it checks them. */
		Text
	};

	struct FContent
	{
		EContent Kind = EContent::Name;
		const TCHAR* Separators = nullptr;
	};

	/**
	 * What each string argument holds. "Function.Argument" comes before "Argument", and "[]" marks an array of strings.
	 * An argument that is not here is one name, so a missing entry refuses a call and does not stop the editor.
	 * The separators are those that the tool splits at. Another separator would let a long name pass.
	 */
	const TMap<FString, FContent>& Contents()
	{
		static const TMap<FString, FContent> Table = []
		{
			const FContent List{EContent::List, TEXT(",|")};
			const FContent CommaList{EContent::List, TEXT(",")};
			const FContent LineList{EContent::List, TEXT("\n")};
			const FContent WordList{EContent::List, TEXT(" \t\r\n,|")};
			const FContent EntryList{EContent::List, TEXT(",|=")};
			const FContent JsonNames{EContent::JsonNames};
			const FContent JsonKeys{EContent::JsonKeys};
			const FContent Graph{EContent::Graph};
			const FContent Text{EContent::Text};

			TMap<FString, FContent> Map;
			auto Add = [&Map](const FContent& Content, std::initializer_list<const TCHAR*> Names)
			{
				for (const TCHAR* Name : Names) { Map.Add(Name, Content); }
			};
			Add(List, {TEXT("Assets"), TEXT("Exclude"), TEXT("GraphFilter"), TEXT("MainPath"), TEXT("NodeIds"), TEXT("Nodes"),
				TEXT("Toolsets"), TEXT("Widgets"), TEXT("WrapAfter"), TEXT("ReadTurboMCPDataAssetProperty.Asset"),
				TEXT("ReadTurboMCPDataAssetProperty.Property"), TEXT("EditTurboMCPTrace.NodeId"),
				TEXT("LookTurboMCPCapture.Target")});
			Add(CommaList, {TEXT("Checks"), TEXT("Columns"), TEXT("Inputs"), TEXT("Kinds"), TEXT("Outputs"), TEXT("ReadTurboMCPBPLint.Assets")});
			Add(LineList, {TEXT("LookTurboMCPGraphPositions.NodeIds")});
			Add(WordList, {TEXT("Query"), TEXT("Words")});
			Add(EntryList, {TEXT("Values")});
			Add(JsonNames, {TEXT("Groups"), TEXT("Links"), TEXT("MovableNodeIdsJson"), TEXT("Names"), TEXT("Operations"), TEXT("Options"),
				TEXT("Positions"), TEXT("Rules"), TEXT("PreviewTurboMCPGraphRemove.Nodes"), TEXT("EditTurboMCPGraphRemove.Nodes")});
			Add(JsonKeys, {TEXT("Arguments"), TEXT("InitialFieldsJSON"), TEXT("QueryJSON"), TEXT("SampleValuesJson"), TEXT("SlotFieldsJSON")});
			Add(Graph, {TEXT("PreviewTurboMCPGraphCheck.Text"), TEXT("PreviewTurboMCPGraphAppend.Text"), TEXT("EditTurboMCPGraphAppend.Text"),
				TEXT("PreviewTurboMCPGraphPatch.Text"), TEXT("EditTurboMCPGraphPatch.Text"),
				TEXT("PreviewTurboMCPGraphReplace.Text"), TEXT("EditTurboMCPGraphReplace.Text")});
			Add(Text, {TEXT("Changes"), TEXT("Command"), TEXT("Confirm"), TEXT("Confirmation"), TEXT("Contains"), TEXT("Cursor"), TEXT("Default"),
				TEXT("EntryFilter"), TEXT("Fields"), TEXT("Filter"), TEXT("Key"), TEXT("Overrides[]"), TEXT("PreviewToken"), TEXT("Revision"),
				TEXT("RowFilter"), TEXT("Rows[]"), TEXT("Text"), TEXT("Value"), TEXT("Values[]"), TEXT("Variables")});
			// The tool compares the complete text with a type ID.
			Add(FContent(), {TEXT("PreviewTurboMCPNodeType.Words")});
			return Map;
		}();
		return Table;
	}

	/** The first item that is too long, or empty. A quoted item can hold separators. */
	FString LongItem(const FString& InText, const TCHAR* InSeparators)
	{
		int32 Quotes = 0;
		for (const TCHAR Character : InText) { Quotes += Character == TEXT('"') ? 1 : 0; }
		// The list readers ignore quotes that have no partner.
		const bool bQuotes = Quotes % 2 == 0;
		bool bQuoted = false;
		int32 Start = 0;
		for (int32 Index = 0; Index <= InText.Len(); ++Index)
		{
			const TCHAR Character = Index < InText.Len() ? InText[Index] : TEXT('\0');
			if (bQuotes && Character == TEXT('"')) { bQuoted = !bQuoted; }
			if (Index < InText.Len() && (bQuoted || !FCString::Strchr(InSeparators, Character))) { continue; }
			if (Index - Start > TurboMCPNameLength::MaxLength) { return InText.Mid(Start, Index - Start); }
			Start = Index + 1;
		}
		return FString();
	}

	/** The first key, or also the first string, that is too long. */
	FString LongJsonString(const TSharedPtr<FJsonValue>& InValue, bool bInKeysOnly)
	{
		if (!InValue.IsValid()) { return FString(); }
		if (InValue->Type == EJson::String)
		{
			const FString Text = InValue->AsString();
			return bInKeysOnly || TurboMCPNameLength::Fits(Text) ? FString() : Text;
		}
		if (InValue->Type == EJson::Array)
		{
			for (const TSharedPtr<FJsonValue>& Item : InValue->AsArray())
			{
				FString Long = LongJsonString(Item, bInKeysOnly);
				if (!Long.IsEmpty()) { return Long; }
			}
		}
		if (InValue->Type == EJson::Object)
		{
			for (const auto& Pair : InValue->AsObject()->Values)
			{
				FString Long(*Pair.Key);
				if (TurboMCPNameLength::Fits(Long)) { Long = LongJsonString(Pair.Value, bInKeysOnly); }
				if (!Long.IsEmpty()) { return Long; }
			}
		}
		return FString();
	}

	FString LongJsonText(const FString& InText, bool bInKeysOnly)
	{
		TSharedPtr<FJsonValue> Value;
		// The tool itself reports text that is not valid JSON, and reads no name from it.
		return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(InText), Value) ? LongJsonString(Value, bInKeysOnly) : FString();
	}

	/** The first node type, node ID, label, pin or directive string that is too long. A literal has no limit here. */
	FString LongGraphName(const FString& InText, int32& OutLine)
	{
		using namespace TurboMCPGraphTextLex;
		for (const FLine& Line : SplitLines(InText))
		{
			// No name is longer than its line. This is the usual case.
			if (TurboMCPNameLength::Fits(Line.Text)) { continue; }
			OutLine = Line.Number;
			FString Name, Value;
			int32 Column = 0;
			int32 After = 0;
			if (ExtractHeadTypeId(Line.Text, Name, Column, After) && !TurboMCPNameLength::Fits(Name)) { return Name; }
			if (ParsePinLine(Line.Text.Mid(After), Name, Value, Column))
			{
				if (!TurboMCPNameLength::Fits(Name)) { return Name; }
				FLinkForm Link;
				FString Reason;
				if (ValueIsALink(Value) && ParseLinkValue(Value, Link, Reason))
				{
					if (!TurboMCPNameLength::Fits(Link.FromNode)) { return Link.FromNode; }
					if (!TurboMCPNameLength::Fits(Link.FromPin)) { return Link.FromPin; }
				}
			}
			const int32 Comment = CommentStart(Line.Text);
			if (Comment == INDEX_NONE) { continue; }
			const FString Body = Line.Text.Mid(Comment + 1).TrimStartAndEnd();
			int32 Json = INDEX_NONE;
			if (Body.StartsWith(TEXT("tmcp-")) && Body.FindChar(TEXT('{'), Json)) { Name = LongJsonText(Body.Mid(Json), false); }
			else
			{
				Name = NodeIdFromComment(Body);
				if (Name.IsEmpty()) { Name = LocalLabelFromComment(Body); }
			}
			if (!TurboMCPNameLength::Fits(Name)) { return Name; }
		}
		OutLine = INDEX_NONE;
		return FString();
	}
}

FString TurboMCPNameLength::Limit()
{
	return FString::Printf(TEXT("a name or a path has at most %d characters"), MaxLength);
}

bool TurboMCPNameLength::FitsPin(const FEdGraphPinType& InType, const FString& InLiteral)
{
	const FName Category = InType.PinCategory;
	return Fits(InLiteral) || InType.IsContainer() || Category == UEdGraphSchema_K2::PC_String
		|| Category == UEdGraphSchema_K2::PC_Text || Category == UEdGraphSchema_K2::PC_Struct;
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
		if (It->HasAnyPropertyFlags(CPF_ReturnParm)) { continue; }
		const bool bArray = CastField<FArrayProperty>(*It) != nullptr;
		if (!bArray && !CastField<FStrProperty>(*It)) { continue; }
		const FString Argument = It->GetName() + (bArray ? TEXT("[]") : TEXT(""));
		const FContent* Found = Contents().Find(InFunction.GetName() + TEXT(".") + Argument);
		if (!Found) { Found = Contents().Find(Argument); }
		const FContent Content = Found ? *Found : FContent();
		if (Content.Kind == EContent::Text) { continue; }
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
				if (!Value.IsValid() || !Value->TryGetString(Text) || Fits(Text)) { continue; }
				FString Long;
				int32 Line = INDEX_NONE;
				switch (Content.Kind)
				{
				case EContent::List: Long = LongItem(Text, Content.Separators); break;
				case EContent::JsonNames: Long = LongJsonText(Text, false); break;
				case EContent::JsonKeys: Long = LongJsonText(Text, true); break;
				case EContent::Graph: Long = LongGraphName(Text, Line); break;
				default:
					OutError = FString::Printf(TEXT("error: argument '%s' is too long: %s. This call did not execute."), *Key, *Limit());
					return false;
				}
				if (Long.IsEmpty()) { continue; }
				OutError = FString::Printf(TEXT("error: argument '%s' holds a name that is too long%s: %s, and '%s...' has %d. This call did not execute."),
					*Key, Line == INDEX_NONE ? TEXT("") : *FString::Printf(TEXT(" in line %d"), Line), *Limit(), *Long.TrimStart().Left(40), Long.Len());
				return false;
			}
		}
	}
	return true;
}
