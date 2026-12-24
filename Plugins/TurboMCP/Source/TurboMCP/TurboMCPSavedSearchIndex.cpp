// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#include "TurboMCPSavedSearchIndex.h"

#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Blueprint/BlueprintSupport.h"
#include "Dom/JsonObject.h"
#include "FindInBlueprintManager.h"
#include "HAL/FileManager.h"
#include "Misc/PackageName.h"
#include "String/Find.h"

// The tag format of Unreal 5.9.0, from FFindInBlueprintJsonWriter::Close (FindInBlueprintManager.cpp):
//   int32 version | int32 table size in bytes | table: TMap<int32, FText> | condensed JSON
// Each byte of the first three parts is one character with the value byte + 1. Each JSON name and string is
// a decimal index into the table. An engine upgrade that changes a text layout needs a new entry in
// TextLayouts, and the round trip test of TurboMCPSavedSearchIndexTest.cpp fails without it.
namespace TurboMCPSavedSearchIndex
{
namespace
{
	constexpr int32 MaxTagCharacters = 8 * 1024 * 1024;
	constexpr int32 MaxTextDepth = 8;
	constexpr int32 MaxFormatArguments = 64;
	/** A format text can repeat a long argument, so its size is not limited by the tag length. */
	constexpr int32 MaxRenderedCharacters = 1024;
	constexpr int32 MaxJsonDepth = 64;
	/** One bit per term in a table entry. */
	constexpr int32 MaxTerms = 64;
	constexpr int32 MaxNodeRows = 5;
	/** More than the largest usual row: MaxNodeRows nodes with cut display fields. */
	constexpr int32 RowReserve = 3000;
	constexpr int32 HeaderCharacters = 2 * sizeof(int32);
	/** Table index, text flags and text type. */
	constexpr int32 MinEntryBytes = 2 * sizeof(int32) + 1;

	/** Values of ETextHistoryType, which is in a private engine header. The engine saves them by index. */
	enum class ETextType : int8
	{
		None = -1,
		Base = 0,
		NamedFormat = 1,
		OrderedFormat = 2,
		ArgumentFormat = 3,
		Transform = 10,
		StringTableEntry = 11,
	};

	/**
	 * The text layouts that saved packages use, newest first.
	 *
	 * The tag does not state its layout. The engine takes it from the custom versions of the package file,
	 * and that is wrong when an editor saves a package again with an old cached tag. Here a layout fits only
	 * when the indexes are 0, 1, 2... and the last text ends at the last byte, so the bytes decide.
	 */
	struct FTextLayout
	{
		/** FFortniteMainBranchObjectVersion::AddDevNotesToFText. */
		bool bDevNotes;
		/** FUE5ReleaseStreamObjectVersion::TextFormatArgumentData64bitSupport. */
		bool bInt64Arguments;
		/** FEditorObjectVersion::CultureInvariantTextSerializationKeyStability. */
		bool bInvariantString;
	};
	constexpr FTextLayout TextLayouts[] = {
		{true, true, true}, {false, true, true}, {false, false, true}, {false, false, false}};

	enum class EKey : uint8
	{
		Other, Graphs, Nodes, Pins, Name, NativeName, ClassName, NodeGuid, Comment, DefaultValue,
	};

	struct FKeyName { FStringView Text; EKey Key; };
	/** Source strings of FFindInBlueprintSearchTags. The tag holds the source string, not the translation. */
	constexpr FKeyName KeyNames[] = {
		{TEXTVIEW("Uber"), EKey::Graphs}, {TEXTVIEW("Functions"), EKey::Graphs}, {TEXTVIEW("Macros"), EKey::Graphs},
		{TEXTVIEW("Sub"), EKey::Graphs}, {TEXTVIEW("ExtGraphs"), EKey::Graphs}, {TEXTVIEW("Nodes"), EKey::Nodes},
		{TEXTVIEW("Pins"), EKey::Pins}, {TEXTVIEW("Name"), EKey::Name}, {TEXTVIEW("Native Name"), EKey::NativeName},
		{TEXTVIEW("ClassName"), EKey::ClassName}, {TEXTVIEW("NodeGuid"), EKey::NodeGuid},
		{TEXTVIEW("Comment"), EKey::Comment}, {TEXTVIEW("DefaultValue"), EKey::DefaultValue}};

	/** Bit order of FTagScanner::MatchedFields. */
	constexpr const TCHAR* FieldNames[] = {
		TEXT("title"), TEXT("native_name"), TEXT("class"), TEXT("comment"), TEXT("pin_name"), TEXT("default_text")};
	enum EField : uint8 { Title = 1, NativeName = 2, Class = 4, Comment = 8, PinName = 16, DefaultText = 32 };

	/** Reads the byte-per-character part of the tag. Each read checks the remaining length first. */
	class FByteReader
	{
	public:
		explicit FByteReader(FStringView InData) : Data(InData) {}

		int32 GetPosition() const { return Position; }
		int32 GetRemaining() const { return Data.Len() - Position; }

		template <typename ValueType>
		bool Read(ValueType& Out)
		{
			if (GetRemaining() < static_cast<int32>(sizeof(ValueType))) return false;
			uint8 Bytes[sizeof(ValueType)];
			for (uint8& Byte : Bytes)
			{
				const uint32 Value = static_cast<uint32>(Data[Position]) - 1;
				if (Value > MAX_uint8) return false;
				Byte = static_cast<uint8>(Value);
				++Position;
			}
			FMemory::Memcpy(&Out, Bytes, sizeof(ValueType));
			return true;
		}

		bool ReadBool(bool& bOut)
		{
			uint32 Value = 0;
			if (!Read(Value) || Value > 1) return false;
			bOut = Value == 1;
			return true;
		}

		/** Read a saved FString. A null Out skips the characters. */
		bool ReadString(FString* Out)
		{
			int32 Saved = 0;
			if (!Read(Saved)) return false;
			if (Out) Out->Reset();
			if (Saved == 0) return true;
			const bool bWide = Saved < 0;
			const int64 Count = FMath::Abs(static_cast<int64>(Saved));
			if (Count * (bWide ? 2 : 1) > GetRemaining()) return false;
			if (Out) Out->Reserve(static_cast<int32>(Count));
			for (int64 Index = 0; Index < Count; ++Index)
			{
				uint16 Character = 0;
				uint8 Narrow = 0;
				if (bWide ? !Read(Character) : !Read(Narrow)) return false;
				if (!bWide) Character = Narrow;
				if (Index == Count - 1) return Character == 0;
				if (Out) Out->AppendChar(static_cast<TCHAR>(Character));
			}
			return false;
		}

	private:
		FStringView Data;
		int32 Position = 0;
	};

	struct FTableEntry
	{
		int32 Start = 0;
		int32 Length = 0;
		uint64 TermMask = 0;
		EKey Key = EKey::Other;
	};

	/** Reads the lookup table with one layout. */
	class FTableReader
	{
	public:
		FTableReader(FStringView Bytes, const FTextLayout& InLayout) : Reader(Bytes), Layout(InLayout) {}

		bool ReadTable(FString& OutCharacters, TArray<FTableEntry>& OutEntries)
		{
			OutCharacters.Reset();
			OutEntries.Reset();
			int32 Count = 0;
			if (!Reader.Read(Count) || Count < 0 || Count > Reader.GetRemaining() / MinEntryBytes) return false;
			OutEntries.Reserve(Count);
			OutCharacters.Reserve(Reader.GetRemaining());
			FString Text;
			for (int32 Index = 0; Index < Count; ++Index)
			{
				int32 SavedIndex = 0;
				if (!Reader.Read(SavedIndex) || SavedIndex != Index || !ReadText(Text, 0)) return false;
				FTableEntry& Entry = OutEntries.AddDefaulted_GetRef();
				Entry.Start = OutCharacters.Len();
				Entry.Length = Text.Len();
				OutCharacters += Text;
			}
			return Reader.GetRemaining() == 0;
		}

		int32 GetPosition() const { return Reader.GetPosition(); }
		TOptional<ETextType> GetRefusedType() const { return RefusedType; }

	private:
		bool ReadText(FString& Out, int32 Depth)
		{
			Out.Reset();
			uint32 Flags = 0;
			ETextType Type = ETextType::None;
			if (Depth > MaxTextDepth || !Reader.Read(Flags) || !Reader.Read(Type)) return false;
			switch (Type)
			{
			case ETextType::None:
			{
				bool bHasString = false;
				if (!Layout.bInvariantString) return true;
				return Reader.ReadBool(bHasString) && (!bHasString || Reader.ReadString(&Out));
			}
			case ETextType::Base:
				// Namespace, key, source string, developer notes.
				return Reader.ReadString(nullptr) && Reader.ReadString(nullptr) && Reader.ReadString(&Out)
					&& (!Layout.bDevNotes || Reader.ReadString(nullptr));
			case ETextType::NamedFormat:
			case ETextType::OrderedFormat:
			case ETextType::ArgumentFormat:
				return ReadFormat(Out, Type, Depth);
			case ETextType::Transform:
			{
				// Upper case or lower case: the search ignores case.
				uint8 TransformType = 0;
				return ReadText(Out, Depth + 1) && Reader.Read(TransformType);
			}
			default:
				RefusedType = Type;
				return false;
			}
		}

		bool ReadFormat(FString& Out, ETextType Type, int32 Depth)
		{
			FString Format;
			int32 Count = 0;
			if (!ReadText(Format, Depth + 1) || !Reader.Read(Count) || Count < 0 || Count > MaxFormatArguments) return false;
			TArray<TPair<FString, FString>, TInlineAllocator<4>> Arguments;
			for (int32 Index = 0; Index < Count; ++Index)
			{
				TPair<FString, FString>& Argument = Arguments.AddDefaulted_GetRef();
				if (Type == ETextType::OrderedFormat) Argument.Key.AppendInt(Index);
				else if (!Reader.ReadString(&Argument.Key)) return false;
				if (!ReadArgument(Argument.Value, Type == ETextType::ArgumentFormat, Depth)) return false;
				Argument.Value.LeftInline(MaxRenderedCharacters);
			}

			// Replace the names only. Argument modifiers such as |plural() stay as text.
			Format.LeftInline(MaxRenderedCharacters);
			for (int32 Index = 0; Index < Format.Len() && Out.Len() < MaxRenderedCharacters; ++Index)
			{
				const int32 End = Format[Index] == TEXT('{')
					? Format.Find(TEXT("}"), ESearchCase::CaseSensitive, ESearchDir::FromStart, Index + 1) : INDEX_NONE;
				const FStringView Name = End == INDEX_NONE
					? FStringView() : FStringView(Format).Mid(Index + 1, End - Index - 1);
				const TPair<FString, FString>* Argument = End == INDEX_NONE ? nullptr
					: Arguments.FindByPredicate([Name](const TPair<FString, FString>& Entry)
						{ return Name.Equals(Entry.Key, ESearchCase::IgnoreCase); });
				if (Argument)
				{
					Out += Argument->Value;
					Index = End;
				}
				else
				{
					Out.AppendChar(Format[Index]);
				}
			}
			Out.LeftInline(MaxRenderedCharacters);
			return true;
		}

		/** The binary forms of FFormatArgumentValue and, for ArgumentFormat, FFormatArgumentData. */
		bool ReadArgument(FString& Out, bool bArgumentData, int32 Depth)
		{
			uint8 Type = 0;
			if (!Reader.Read(Type)) return false;
			switch (Type)
			{
			case EFormatArgumentType::Int:
			{
				int64 Value = 0;
				int32 ShortValue = 0;
				const bool bShort = bArgumentData && !Layout.bInt64Arguments;
				if (bShort ? !Reader.Read(ShortValue) : !Reader.Read(Value)) return false;
				Out = LexToString(bShort ? static_cast<int64>(ShortValue) : Value);
				return true;
			}
			case EFormatArgumentType::UInt:
			{
				uint64 Value = 0;
				if (bArgumentData || !Reader.Read(Value)) return false;
				Out = LexToString(Value);
				return true;
			}
			case EFormatArgumentType::Float:
			{
				float Value = 0.0f;
				if (!Reader.Read(Value)) return false;
				Out = LexToString(Value);
				return true;
			}
			case EFormatArgumentType::Double:
			{
				double Value = 0.0;
				if (!Reader.Read(Value)) return false;
				Out = LexToString(Value);
				return true;
			}
			case EFormatArgumentType::Text:
				return ReadText(Out, Depth + 1);
			case EFormatArgumentType::Gender:
			{
				uint8 ShortValue = 0;
				uint64 Value = 0;
				return bArgumentData ? Reader.Read(ShortValue) : Reader.Read(Value);
			}
			default:
				return false;
			}
		}

		FByteReader Reader;
		const FTextLayout& Layout;
		TOptional<ETextType> RefusedType;
	};

	/** Walks the JSON part once, with no document tree, and matches the nodes. */
	class FTagScanner
	{
	public:
		FTagScanner(FStringView InJson, const FString& InCharacters, const TArray<FTableEntry>& InEntries,
			const FQuery& InQuery, FResult& InResult)
			: Json(InJson), Characters(InCharacters), Entries(InEntries), Query(InQuery), Result(InResult)
			, AllTerms(InQuery.Terms.Num() == MaxTerms ? MAX_uint64 : (uint64(1) << InQuery.Terms.Num()) - 1)
			, bEveryClass(InQuery.NodeClass.IsEmpty() || InQuery.NodeClass == TEXT("any"))
			, ClassFilter(InQuery.NodeClass)
		{
			// The tag has the short class name only, so a class path matches by its last name.
			int32 Dot = INDEX_NONE;
			if (ClassFilter.FindLastChar(TEXT('.'), Dot)) ClassFilter.RightChopInline(Dot + 1);
		}

		/** False when the text is not one complete object in the form that the engine writes. */
		bool Scan()
		{
			bool bAfterValue = false;
			bool bNeedItem = false;
			while (true)
			{
				if (Position >= Json.Len()) return false;
				const TCHAR Character = Json[Position];
				if (Stack.Num() > 0)
				{
					if (bAfterValue && Character == TEXT(','))
					{
						++Position;
						bAfterValue = false;
						bNeedItem = true;
						continue;
					}
					if (Character == (Stack.Last().bArray ? TEXT(']') : TEXT('}')) && !bNeedItem)
					{
						if (Stack.Last().Role == ERole::Node) FinishNode();
						Stack.Pop(EAllowShrinking::No);
						++Position;
						bAfterValue = true;
						if (Stack.Num() == 0) return Position == Json.Len();
						continue;
					}
					if (bAfterValue) return false;
				}
				bNeedItem = false;

				EKey Key = EKey::Other;
				int32 Index = INDEX_NONE;
				if (Stack.Num() > 0 && !Stack.Last().bArray)
				{
					if (!ReadIndex(Index) || Position >= Json.Len() || Json[Position] != TEXT(':')) return false;
					++Position;
					Key = Entries[Index].Key;
					if (Position >= Json.Len()) return false;
				}
				const TCHAR First = Json[Position];
				if (First == TEXT('{') || First == TEXT('['))
				{
					if (Stack.Num() >= MaxJsonDepth || (Stack.Num() == 0 && First != TEXT('{'))) return false;
					Open(Key, First == TEXT('['));
					++Position;
				}
				else if (Stack.Num() == 0)
				{
					return false;
				}
				else if (First == TEXT('"'))
				{
					if (!ReadIndex(Index)) return false;
					ReadField(Key, Index);
					bAfterValue = true;
				}
				else
				{
					// A number, true, false or null. No searched field has such a value.
					const int32 Start = Position;
					while (Position < Json.Len() && (FChar::IsAlnum(Json[Position]) || Json[Position] == TEXT('.')
						|| Json[Position] == TEXT('+') || Json[Position] == TEXT('-'))) ++Position;
					if (Position == Start) return false;
					bAfterValue = true;
				}
			}
		}

	private:
		enum class ERole : uint8 { Other, Root, GraphList, Graph, NodeList, Node, PinList, Pin };
		struct FFrame { ERole Role; bool bArray; };

		/** Read a quoted table index. The writer uses no other string form. */
		bool ReadIndex(int32& OutIndex)
		{
			if (Position >= Json.Len() || Json[Position] != TEXT('"')) return false;
			++Position;
			int64 Value = 0;
			const int32 Start = Position;
			while (Position < Json.Len() && Json[Position] >= TEXT('0') && Json[Position] <= TEXT('9'))
			{
				Value = Value * 10 + (Json[Position] - TEXT('0'));
				if (Value >= Entries.Num()) return false;
				++Position;
			}
			if (Position == Start || Position >= Json.Len() || Json[Position] != TEXT('"')) return false;
			++Position;
			OutIndex = static_cast<int32>(Value);
			return true;
		}

		void Open(EKey Key, bool bArray)
		{
			ERole Role = ERole::Other;
			switch (Stack.Num() > 0 ? Stack.Last().Role : ERole::Other)
			{
			case ERole::Other: if (Stack.Num() == 0) Role = ERole::Root; break;
			case ERole::Root: if (bArray && Key == EKey::Graphs) Role = ERole::GraphList; break;
			case ERole::GraphList: if (!bArray) Role = ERole::Graph; break;
			case ERole::Graph: if (bArray && Key == EKey::Nodes) Role = ERole::NodeList; break;
			case ERole::NodeList: if (!bArray) Role = ERole::Node; break;
			case ERole::Node: if (bArray && Key == EKey::Pins) Role = ERole::PinList; break;
			case ERole::PinList: if (!bArray) Role = ERole::Pin; break;
			case ERole::Pin: break;
			}
			if (Role == ERole::Graph)
			{
				GraphIndex = INDEX_NONE;
				bGraphSelected = Query.GraphName.IsEmpty();
			}
			else if (Role == ERole::Node)
			{
				TitleIndex = ClassIndex = GuidIndex = INDEX_NONE;
				MatchedTerms = 0;
				MatchedFields = 0;
			}
			Stack.Add({Role, bArray});
		}

		void ReadField(EKey Key, int32 Index)
		{
			const ERole Role = Stack.Last().Role;
			if (Role == ERole::Graph && Key == EKey::Name)
			{
				GraphIndex = Index;
				const FStringView Name = Text(Index);
				// The tag shows the construction script under its display name.
				bGraphSelected = Query.GraphName.IsEmpty() || Name.Equals(Query.GraphName, ESearchCase::IgnoreCase)
					|| (Name == TEXTVIEW("ConstructionScript") && Query.GraphName == TEXT("UserConstructionScript"));
			}
			else if (Role == ERole::Node)
			{
				switch (Key)
				{
				case EKey::Name: TitleIndex = Index; Match(Index, EField::Title); break;
				case EKey::NativeName: Match(Index, EField::NativeName); break;
				case EKey::ClassName: ClassIndex = Index; Match(Index, EField::Class); break;
				case EKey::NodeGuid: GuidIndex = Index; break;
				case EKey::Comment: Match(Index, EField::Comment); break;
				default: break;
				}
			}
			else if (Role == ERole::Pin)
			{
				if (Key == EKey::Name) Match(Index, EField::PinName);
				else if (Key == EKey::DefaultValue && Query.bIncludeLiterals) Match(Index, EField::DefaultText);
			}
		}

		void Match(int32 Index, uint8 Field)
		{
			if (const uint64 Mask = Entries[Index].TermMask)
			{
				MatchedTerms |= Mask;
				MatchedFields |= Field;
			}
		}

		void FinishNode()
		{
			const bool bTerms = Query.bAnyTerm ? MatchedTerms != 0 : MatchedTerms == AllTerms;
			if (!bTerms || !bGraphSelected
				|| !(bEveryClass || Text(ClassIndex).Equals(ClassFilter, ESearchCase::IgnoreCase))) return;
			++Result.MatchedNodes;
			if (Result.Nodes.Num() >= MaxNodeRows) return;
			FNode& Node = Result.Nodes.AddDefaulted_GetRef();
			Node.Graph = Display(GraphIndex, 64);
			Node.Guid = Display(GuidIndex, 32);
			Node.Title = Display(TitleIndex, 128);
			Node.NodeClass = Display(ClassIndex, 64);
			for (int32 Bit = 0; Bit < UE_ARRAY_COUNT(FieldNames); ++Bit)
				if (MatchedFields & (1 << Bit)) Node.MatchedFields.Add(FieldNames[Bit]);
		}

		FStringView Text(int32 Index) const
		{
			return Index == INDEX_NONE ? FStringView()
				: FStringView(Characters).Mid(Entries[Index].Start, Entries[Index].Length);
		}

		FString Display(int32 Index, int32 MaxCharacters) const { return FString(Text(Index).Left(MaxCharacters)); }

		FStringView Json;
		const FString& Characters;
		const TArray<FTableEntry>& Entries;
		const FQuery& Query;
		FResult& Result;
		uint64 AllTerms = 0;
		bool bEveryClass = false;
		FString ClassFilter;
		TArray<FFrame, TInlineAllocator<16>> Stack;
		int32 Position = 0;
		int32 GraphIndex = INDEX_NONE;
		int32 TitleIndex = INDEX_NONE;
		int32 ClassIndex = INDEX_NONE;
		int32 GuidIndex = INDEX_NONE;
		uint64 MatchedTerms = 0;
		uint8 MatchedFields = 0;
		bool bGraphSelected = false;
	};

	FString EscapeLines(const FString& Text)
	{
		return Text.Replace(TEXT("\r"), TEXT("\\r")).Replace(TEXT("\n"), TEXT("\\n"));
	}
}

void SearchTag(FStringView Tag, const FQuery& Query, FResult& OutResult)
{
	OutResult = FResult();
	if (Query.Terms.Num() > MaxTerms)
	{
		OutResult.Gap = FString::Printf(TEXT("the saved search supports at most %d terms"), MaxTerms);
		return;
	}
	if (Tag.IsEmpty())
	{
		OutResult.Gap = TEXT("empty saved search tag");
		return;
	}
	if (Tag.Len() > MaxTagCharacters)
	{
		OutResult.Gap = TEXT("saved search tag above the size limit");
		return;
	}
	FByteReader Header(Tag.Left(HeaderCharacters));
	int32 TableSize = 0;
	if (!Header.Read(OutResult.TagVersion))
	{
		OutResult.Gap = TEXT("damaged saved search header");
		return;
	}
	// FIB_VER_BASE tags have no version field. They use another tag name, so this field never holds that value.
	if (OutResult.TagVersion <= EFiBVersion::FIB_VER_BASE || OutResult.TagVersion > EFiBVersion::FIB_VER_LATEST)
	{
		OutResult.Gap = FString::Printf(TEXT("unsupported saved search version %d"), OutResult.TagVersion);
		return;
	}
	if (!Header.Read(TableSize) || TableSize < 0 || TableSize > Tag.Len() - HeaderCharacters)
	{
		OutResult.Gap = TEXT("invalid lookup table size");
		return;
	}

	FString Characters;
	TArray<FTableEntry> Entries;
	bool bRead = false;
	int32 Furthest = INDEX_NONE;
	TOptional<ETextType> RefusedType;
	for (const FTextLayout& Layout : TextLayouts)
	{
		FTableReader Reader(Tag.Mid(HeaderCharacters, TableSize), Layout);
		bRead = Reader.ReadTable(Characters, Entries);
		if (bRead) break;
		// A wrong layout stops early. The furthest attempt is the one that names the real cause.
		if (Reader.GetPosition() > Furthest)
		{
			Furthest = Reader.GetPosition();
			RefusedType = Reader.GetRefusedType();
		}
	}
	if (!bRead)
	{
		OutResult.Gap = !RefusedType.IsSet() ? FString(TEXT("damaged or unknown lookup table"))
			: *RefusedType == ETextType::StringTableEntry ? FString(TEXT("text type: string table entry"))
			: FString::Printf(TEXT("text type: %d"), static_cast<int32>(*RefusedType));
		return;
	}

	for (FTableEntry& Entry : Entries)
	{
		const FStringView Text = FStringView(Characters).Mid(Entry.Start, Entry.Length);
		for (int32 Term = 0; Term < Query.Terms.Num(); ++Term)
			if (UE::String::FindFirst(Text, Query.Terms[Term], ESearchCase::IgnoreCase) != INDEX_NONE)
				Entry.TermMask |= uint64(1) << Term;
		for (const FKeyName& KeyName : KeyNames)
			if (Text.Equals(KeyName.Text, ESearchCase::CaseSensitive))
			{
				Entry.Key = KeyName.Key;
				break;
			}
	}

	if (!FTagScanner(Tag.RightChop(HeaderCharacters + TableSize), Characters, Entries, Query, OutResult).Scan())
	{
		OutResult.Gap = TEXT("damaged or unknown search text");
		// A match before the damage is not evidence of a readable tag.
		OutResult.MatchedNodes = 0;
		OutResult.Nodes.Reset();
	}
}

bool FPage::HasRoom(int32 UsedCharacters, int32 PageCharacters) const
{
	return (UsedCharacters == 0 || UsedCharacters + RowReserve <= PageCharacters) && TagCharactersRead < MaxTagCharacters;
}

int32 FPage::Add(const IAssetRegistry& Registry, const FAssetData& Asset)
{
	const FString Path = Asset.GetObjectPathString();
	FResult Result;
	const FAssetData Saved = Registry.GetAssetByObjectPath(Asset.GetSoftObjectPath(), true);
	const FAssetTagValueRef Tag = Saved.TagsAndValues.FindTag(FBlueprintTags::FindInBlueprintsData);
	if (Tag.IsSet())
	{
		// GetValue resolves a value that looks like a text macro, and LOCTABLE can load a string table asset.
		const FString Value = Tag.GetStorageString();
		TagCharactersRead += Value.Len();
		SearchTag(Value, Query, Result);
	}
	else
	{
		Result.Gap = TEXT("no saved search tag");
	}

	const int32 PreviousLength = TextRows.Len();
	if (!Result.Gap.IsEmpty())
	{
		TextRows += FString::Printf(TEXT("saved index gap: %s: %s\n"), *Path, *Result.Gap);
		if (bJson)
		{
			const TSharedRef<FJsonObject> Row = MakeShared<FJsonObject>();
			Row->SetStringField(TEXT("asset"), Path);
			Row->SetStringField(TEXT("reason"), Result.Gap);
			JsonGaps.Add(MakeShared<FJsonValueObject>(Row));
		}
		return TextRows.Len() - PreviousLength;
	}
	++AssetsRead;
	if (Result.MatchedNodes == 0) return 0;

	++CandidateRows;
	FString Filename;
	const FString FileTime = FPackageName::DoesPackageExist(Asset.PackageName.ToString(), &Filename)
		? IFileManager::Get().GetTimeStamp(*Filename).ToIso8601() : FString(TEXT("unknown"));
	TextRows += FString::Printf(TEXT("saved index candidate: %s: matched_nodes=%d; tag_version=%d; package_file_time=%s\n"),
		*Path, Result.MatchedNodes, Result.TagVersion, *FileTime);
	TArray<TSharedPtr<FJsonValue>> JsonNodes;
	if (!bCountOnly)
	{
		for (const FNode& Node : Result.Nodes)
		{
			TextRows += FString::Printf(TEXT("    node_guid: %s; graph: %s; title: %s; class: %s; matched_fields: %s\n"),
				*EscapeLines(Node.Guid), *EscapeLines(Node.Graph), *EscapeLines(Node.Title), *EscapeLines(Node.NodeClass),
				*FString::Join(Node.MatchedFields, TEXT(", ")));
			if (!bJson) continue;
			const TSharedRef<FJsonObject> Row = MakeShared<FJsonObject>();
			Row->SetStringField(TEXT("node_guid"), Node.Guid);
			Row->SetStringField(TEXT("graph"), Node.Graph);
			Row->SetStringField(TEXT("title"), Node.Title);
			Row->SetStringField(TEXT("class"), Node.NodeClass);
			TArray<TSharedPtr<FJsonValue>> Fields;
			for (const TCHAR* Field : Node.MatchedFields) Fields.Add(MakeShared<FJsonValueString>(Field));
			Row->SetArrayField(TEXT("matched_fields"), Fields);
			JsonNodes.Add(MakeShared<FJsonValueObject>(Row));
		}
	}
	if (bJson)
	{
		const TSharedRef<FJsonObject> Row = MakeShared<FJsonObject>();
		Row->SetStringField(TEXT("asset"), Path);
		Row->SetNumberField(TEXT("matched_nodes"), Result.MatchedNodes);
		Row->SetArrayField(TEXT("nodes"), JsonNodes);
		Row->SetNumberField(TEXT("tag_version"), Result.TagVersion);
		Row->SetStringField(TEXT("package_file_time"), FileTime);
		JsonCandidates.Add(MakeShared<FJsonValueObject>(Row));
	}
	return TextRows.Len() - PreviousLength;
}

void FPage::AppendJson(FJsonObject& Object) const
{
	Object.SetArrayField(TEXT("saved_index_candidates"), JsonCandidates);
	Object.SetArrayField(TEXT("saved_index_gaps"), JsonGaps);
	Object.SetNumberField(TEXT("saved_index_assets_read_this_page"), AssetsRead);
}

void FPage::AppendText(FString& Text) const
{
	Text += TextRows;
	if (CandidateRows > 0)
		Text += TEXT("A saved index candidate is not a match: its tag can be old. Open the asset in the editor, then search again.\n");
}
}
