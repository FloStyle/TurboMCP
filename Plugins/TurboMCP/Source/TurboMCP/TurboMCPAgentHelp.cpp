// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// The tool declarations live with the rest of the toolsets, so that one header
// describes the whole tool surface and UnrealHeaderTool sees them together.
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPEngineCompat.h"

#include "Containers/UnrealString.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Serialization/JsonReader.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonSerializer.h"
#include "ToolsetRegistry/UToolsetRegistry.h"

#include "Logging.h"
#include "TurboMCPToolPolicy.h"
#include "TurboMCPToolsetsInternal.h"
#include "TurboMCPTraps.h"

/**
 * Shared helpers for the agent help tools.
 *
 * Everything here has internal linkage (an anonymous namespace) so it cannot
 * collide with another translation unit, and so only the two AICallable
 * functions above are part of the tool surface.
 */
namespace
{
	/**
	 * The four kinds, in the order a result must print them.
	 *
	 * `03_TOOLS.md` section 1.4 fixes this order: Read, Look, Preview, Edit.
	 */
	const TCHAR* KindNames[] = { TEXT("Read"), TEXT("Look"), TEXT("Preview"), TEXT("Edit") };

	/** Character budget for one tool's help, from `03_TOOLS.md` R-TOOL-SCHEMA. */
	constexpr int32 HelpBudgetChars = 2000;
	constexpr int32 IndexBudgetChars = 4000;

	/** The call rule of the Unreal 5.9 registry, so that a client does not learn it from a refusal. */
	constexpr TCHAR RequiredParameterRule[] =
		TEXT("Send each required parameter, also with an empty value. Unreal 5.9 refuses a call that omits one. It also refuses an unknown parameter name.");

	/**
	 * Budget of one name listing page, and of the one line after each name. The largest
	 * TurboMCP toolset (Edit, 85 tools in 2.1.0) fits on one page at 64 characters a line, where
	 * the engine toolset description of the same toolset is about 130000 characters.
	 */
	constexpr int32 NamesBudgetChars = 9000;
	constexpr int32 NameLineChars = 64;

	/** Where a too-long single description is cut when it has no sentence stop. */
	constexpr int32 MaxSentenceFallbackChars = 160;

	/**
	 * Native toolsets on Unreal 5.9. Agents otherwise learn of the native-only areas from
	 * describe_toolsets answers that are too large to read, and the guard rule is the fact
	 * they need before a native write.
	 */
	const TCHAR* const NativeToolsetsSection =
		TEXT("\nNative toolsets on Unreal 5.9 (names checked in the 5.9.0 source; the editor list above is authoritative):")
		TEXT("\n- A native tool skips the TurboMCP guards: no preview, no confirmation, no transaction guard, no recovery lock, no call record. Read its traps here first.")
		TEXT("\n- Widget move, wrap, replace, animations: UMGEditor.WidgetBlueprintEditorSubsystem")
		TEXT("\n- View models and widget analysis: MVVMToolset, WidgetStaticAnalysisToolset")
		TEXT("\n- UI state and input: CommonUIToolset, InputToolset, SlateInspectorToolset, WidgetFinderSubsystem, SlateDebuggerSubsystem")
		TEXT("\n- Animation and Sequencer: AnimBlueprintDslToolset, IK Rig toolsets, LevelSequenceEditorSubsystem, SequencerScripting libraries")
		TEXT("\n- Gameplay: GameplayTagsToolset, GASToolsets, StateTreeToolset, AIModuleToolset, GameFeaturesToolset")
		TEXT("\n- Effects and procedural content: NiagaraToolsets, PCGToolset, MetaSoundToolset, TextureGraphTools")
		TEXT("\n- Material authoring: MaterialToolset, MaterialInstanceToolset (no undo entry over MCP)")
		TEXT("\n- Levels, actors, meshes: LevelToolset, ActorToolset, StaticMeshToolset, SkeletalMeshToolset")
		TEXT("\n- Asset move, folders, tags: AssetToolset")
		TEXT("\n- Source control history and changelists: SourceControl.SourceControlHelpers")
		TEXT("\n- Logs, console variables, performance: LogSubsystem, ConsoleSubsystem, PerfToolset")
		TEXT("\n- Scene and viewport images: SceneCaptureToolset")
		TEXT("\n- Plugins, settings, tests, Live Coding: PluginToolset, ConfigSettingsToolset, AutomationTestToolset, LiveCodingToolset");

	/** One line for a native tool's help, because the guards are what an agent assumes. */
	const TCHAR* const NativeGuardLine =
		TEXT("\nguards: native tool. It skips the TurboMCP preview, confirmation, transaction guard, recovery lock and call record.");

    // Kinds describe only our four declared toolsets. Never infer effects from
    // a third-party name containing words such as Read or Edit.
    FString KindOf(const FString& InToolsetName)
    {
        for (const TCHAR* Kind : KindNames)
        {
            if (InToolsetName == FString::Printf(TEXT("TurboMCP.TurboMCP%sToolset"), Kind))
                return Kind;
        }
        return TEXT("Engine");
    }

	FString KindForTool(const FString& Toolset, const FString& Bare)
	{
		if (Toolset.StartsWith(TEXT("TurboMCP.")) && Bare == TEXT("ReadTurboMCPPlayCheck"))
			return TEXT("Execute (starts PIE / runs project code)");
		if (Toolset.StartsWith(TEXT("TurboMCP.")) && Bare == TEXT("LookTurboMCPWidgetPreview"))
            return TEXT("Execute (renders widget / runs project code)");
        return KindOf(Toolset);
	}

	/**
	 * The bare tool name.
	 *
	 * The registry publishes a tool's name as the full `Toolset.Function`, as
	 * verified against the live server, but `call_tool` wants the bare function
	 * name. Printing the wrong one costs a caller a failed call, which is what
	 * `P7` exists to prevent.
	 */
	FString BareToolName(const FString& InName)
	{
		int32 LastDot = INDEX_NONE;
		if (InName.FindLastChar(TEXT('.'), LastDot) && LastDot >= 0 && LastDot < InName.Len() - 1)
		{
			return InName.Mid(LastDot + 1);
		}
		return InName;
	}

	/** Source label: `TurboMCP` for our own tools, `Unreal MCP` for the engine's. */
	FString SourceOf(const FString& InName)
	{
		return InName.StartsWith(TEXT("TurboMCP."), ESearchCase::IgnoreCase)
			? TEXT("TurboMCP")
			: TEXT("Unreal MCP");
	}

	/**
	 * The first sentence of a description.
	 *
	 * `03_TOOLS.md` section 1.4 asks for the first sentence in a list, and `P6`
	 * exists because engine help runs to tens of thousands of characters, so a
	 * list must never carry a whole description.
	 */
	FString FirstSentence(const FString& InText)
	{
		FString Text = InText;
		Text.TrimStartAndEndInline();

		if (Text.IsEmpty())
		{
			return TEXT("(no description)");
		}

        // Dots inside paths, decimals and common abbreviations are not sentence ends.
        for (int32 Stop = 0; Stop < Text.Len(); ++Stop)
        {
            if (Text[Stop] != TEXT('.') || (Stop + 1 < Text.Len() && !FChar::IsWhitespace(Text[Stop + 1]))) continue;
            const FString Prefix = Text.Left(Stop + 1);
            if (Prefix.EndsWith(TEXT("e.g.")) || Prefix.EndsWith(TEXT("i.e."))) continue;
            return Prefix;
        }

		// No usable stop: take the first line, capped so one runaway description
		// cannot flood a list.
		FString FirstLine = Text;
		int32 Newline = INDEX_NONE;
		if (FirstLine.FindChar(TEXT('\n'), Newline))
		{
			FirstLine = FirstLine.Left(Newline);
		}
		FirstLine.TrimEndInline();

		if (FirstLine.Len() > MaxSentenceFallbackChars)
		{
			FirstLine = FirstLine.Left(MaxSentenceFallbackChars).TrimEnd() + TEXT("...");
		}
		return FirstLine;
	}

	/**
	 * Splits a `Toolset.Tool` name.
	 *
	 * Splits at the LAST dot, because the toolset part itself contains a dot:
	 * `TurboMCP.TurboMCPReadToolset.ReadTurboMCPStatus` is toolset
	 * `TurboMCP.TurboMCPReadToolset` plus tool `ReadTurboMCPStatus`. Splitting at
	 * the first dot gives toolset `TurboMCP`, which no toolset answers to.
	 */
	void SplitName(const FString& InName, FString& OutToolset, FString& OutTool)
	{
		int32 LastDot = INDEX_NONE;
		if (InName.FindLastChar(TEXT('.'), LastDot) && LastDot > 0 && LastDot < InName.Len() - 1)
		{
			OutToolset = InName.Left(LastDot);
			OutTool = InName.Mid(LastDot + 1);
		}
		else
		{
			OutToolset.Reset();
			OutTool = InName;
		}
	}

	/** One registered toolset and its available tools. */
	struct FToolsetEntry
	{
		FString Name;
		TArray<TSharedPtr<FJsonObject>> Tools;
	};

	/**
	 * Reads every registered toolset out of the registry.
	 *
	 * Returns false only when the registry answered with something unreadable,
	 * because an empty list and a broken list must not look the same (`P1`).
	 */
	bool ReadAllToolsets(TArray<FToolsetEntry>& OutEntries)
	{
		const FString AllSchemas = UToolsetRegistry::GetAllToolsetJsonSchemas();

		TArray<TSharedPtr<FJsonValue>> Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(AllSchemas);
		if (!FJsonSerializer::Deserialize(Reader, Root))
		{
			return false;
		}

		for (const TSharedPtr<FJsonValue>& Value : Root)
		{
			const TSharedPtr<FJsonObject>* Object = nullptr;
			if (!Value.IsValid() || !Value->TryGetObject(Object) || Object == nullptr)
			{
				continue;
			}

			FToolsetEntry Entry;
			(*Object)->TryGetStringField(TEXT("name"), Entry.Name);
			const bool bTurboMCP = KindOf(Entry.Name) != TEXT("Engine");

			const TArray<TSharedPtr<FJsonValue>>* Tools = nullptr;
			if ((*Object)->TryGetArrayField(TEXT("tools"), Tools) && Tools != nullptr)
			{
				for (const TSharedPtr<FJsonValue>& ToolValue : *Tools)
				{
					const TSharedPtr<FJsonObject>* ToolObject = nullptr;
					if (ToolValue.IsValid()
						&& ToolValue->TryGetObject(ToolObject)
						&& ToolObject != nullptr)
					{
						FString Name;
						if (!(*ToolObject)->TryGetStringField(TEXT("name"), Name) || Name.IsEmpty())
						{
							continue;
						}
						FString Reason;
						if (!bTurboMCP || TurboMCPToolPolicy::IsAllowed(BareToolName(Name), Reason))
						{
							Entry.Tools.Add(*ToolObject);
						}
					}
				}
			}

			Entry.Tools.Sort([](const TSharedPtr<FJsonObject>& A, const TSharedPtr<FJsonObject>& B)
			{
				FString AName, BName;
				A->TryGetStringField(TEXT("name"), AName);
				B->TryGetStringField(TEXT("name"), BName);
				return AName.Compare(BName, ESearchCase::CaseSensitive) < 0;
			});

			if (!Entry.Name.IsEmpty())
			{
				OutEntries.Add(MoveTemp(Entry));
			}
		}
		return true;
	}

	/** Reads one string field, or returns an empty string. */
	FString Field(const TSharedPtr<FJsonObject>& InObject, const TCHAR* InName)
	{
		FString Value;
		if (InObject.IsValid())
		{
			InObject->TryGetStringField(InName, Value);
		}
		return Value;
	}
}

FString UTurboMCPReadToolset::ReadTurboMCPToolIndex()
{
	FString Result = TurboMCPToolsets::DescribeServerState();
	int32 FirstLineEnd = INDEX_NONE;
	if (Result.FindChar(TEXT('\n'), FirstLineEnd))
	{
		Result.LeftInline(FirstLineEnd);
	}
	if (Result.Len() > IndexBudgetChars / 2)
	{
		Result = TEXT("server: state details exceed the index budget. Use ReadTurboMCPStatus for the full state.");
	}

	if (!UToolsetRegistry::IsAvailable())
	{
		return Result + TEXT("\nToolset registry unavailable.");
	}

	TArray<FToolsetEntry> Toolsets;
	if (!ReadAllToolsets(Toolsets))
	{
		return Result + TEXT("\nThe registry schema list could not be read.");
	}
	// TurboMCP's own toolsets come first, then the others by name. Unreal 5.9 registers many more engine
	// toolsets, and in plain name order they filled the index budget before any TurboMCP toolset appeared.
	Toolsets.Sort([](const FToolsetEntry& A, const FToolsetEntry& B)
	{
		const bool bTurboMCPA = SourceOf(A.Name) == TEXT("TurboMCP");
		const bool bTurboMCPB = SourceOf(B.Name) == TEXT("TurboMCP");
		if (bTurboMCPA != bTurboMCPB)
		{
			return bTurboMCPA;
		}
		return A.Name < B.Name;
	});

	int32 ToolCount = 0;
	int32 TurboMCPCount = 0;
	for (const FToolsetEntry& Toolset : Toolsets)
	{
		ToolCount += Toolset.Tools.Num();
		TurboMCPCount += SourceOf(Toolset.Name) == TEXT("TurboMCP");
	}
	Result += FString::Printf(TEXT("\n%d toolsets in total, %d of them TurboMCP, %d available tools"),
		Toolsets.Num(), TurboMCPCount, ToolCount);

	const FString Guide = TEXT("\nUse ReadTurboMCPToolHelp with an exact ToolsetName and ToolName=names for every tool name with one line. ")
		TEXT("Empty ToolName gives compact pages; continue with the returned list:<offset>. To search, use ToolName=find:0:<words> and set ToolsetName ")
		TEXT("to one toolset or leave it empty to search all. Pass a bare tool name for its parameters and traps, or schema:<bare name> for its full schema.");
	int32 Shown = 0;
	for (const FToolsetEntry& Toolset : Toolsets)
	{
		const FString Row = FString::Printf(TEXT("\n%s (source: %s, %d tools)"),
			*Toolset.Name, *SourceOf(Toolset.Name), Toolset.Tools.Num());
		// Leave room to disclose omissions and give the existing search route.
		if (Result.Len() + Row.Len() + Guide.Len() + 100 > IndexBudgetChars)
		{
			break;
		}
		Result += Row;
		++Shown;
	}
	if (Shown < Toolsets.Num())
	{
		Result += FString::Printf(TEXT("\nShowing %d of %d toolsets. ToolHelp search covers the full registry."), Shown, Toolsets.Num());
	}
	return Result + Guide;
}

FString UTurboMCPReadToolset::ReadTurboMCPToolHelp(
	const FString& ToolsetName,
	const FString& ToolName)
{
	FString WantedToolset = ToolsetName;
	FString WantedTool = ToolName;
	WantedToolset.TrimStartAndEndInline();
	WantedTool.TrimStartAndEndInline();
    if (WantedToolset == TEXT("*")) WantedToolset.Empty();
    if (WantedTool == TEXT("*")) WantedTool.Empty();
	// A continuation uses the existing string field, preserving the public call schema.
	int32 ListOffset = 0;
	if (WantedTool.StartsWith(TEXT("list:")))
	{
		const FString OffsetText = WantedTool.Mid(5);
		if (WantedToolset.IsEmpty() || OffsetText.IsEmpty() || OffsetText.Len() > 8)
			return TEXT("error: use ToolsetName with ToolName=list:<nonnegative offset> from the previous page");
		for (TCHAR Ch : OffsetText)
			if (Ch < TEXT('0') || Ch > TEXT('9'))
				return TEXT("error: list offset must contain decimal digits only");
		ListOffset = FCString::Atoi(*OffsetText);
		WantedTool.Empty();
	}
	// names and names:<offset> list every tool of one toolset with one line each.
	bool bNamesMode = false;
	if (WantedTool == TEXT("names") || WantedTool.StartsWith(TEXT("names:")))
	{
		const FString OffsetText = WantedTool == TEXT("names") ? FString(TEXT("0")) : WantedTool.Mid(6);
		if (WantedToolset.IsEmpty() || OffsetText.IsEmpty() || OffsetText.Len() > 8)
			return TEXT("error: use ToolsetName with ToolName=names, or names:<nonnegative offset> from the previous page");
		for (TCHAR Ch : OffsetText)
			if (Ch < TEXT('0') || Ch > TEXT('9'))
				return TEXT("error: names offset must contain decimal digits only");
		ListOffset = FCString::Atoi(*OffsetText);
		bNamesMode = true;
		WantedTool.Empty();
	}


	if (!UToolsetRegistry::IsAvailable())
	{
		return TEXT("error: the toolset registry is not available, so no tool help could be read.");
	}

	TArray<FToolsetEntry> Toolsets;
	if (!ReadAllToolsets(Toolsets))
	{
		return TEXT("error: the registry answered, but its schema list could not be read.");
	}

	TArray<FString> KnownToolsetNames;
	for (const FToolsetEntry& Entry : Toolsets)
	{
		KnownToolsetNames.Add(Entry.Name);
	}

    if (WantedToolset.IsEmpty() && WantedTool.IsEmpty())
    {
        KnownToolsetNames.Sort();
        return TEXT("Available toolsets:\n") + FString::Join(KnownToolsetNames, TEXT("\n"))
            + TEXT("\nPass ToolsetName to list its tools. For ReadTurboMCPToolSchema, use Toolset and Tool instead.")
            + NativeToolsetsSection;
    }

	// Does this name already name a toolset exactly? Checked before any split,
	// because a toolset name may itself contain dots, for example
	// `editor_toolset.toolsets.asset.AssetTools`. Splitting that on the last dot
	// would truncate it to a name no toolset answers to.
	auto IsKnownToolset = [&KnownToolsetNames](const FString& InName)
	{
		for (const FString& Known : KnownToolsetNames)
		{
			if (Known.Equals(InName, ESearchCase::IgnoreCase))
			{
				return true;
			}
		}
		return false;
	};

	// Only treat the toolset argument as a joined `Toolset.Tool` when the tool
	// name was left empty AND the argument does not name a toolset as given. That
	// keeps both supported: a toolset name with dots, and one joined name.
	if (!bNamesMode && WantedTool.IsEmpty() && !WantedToolset.IsEmpty() && !IsKnownToolset(WantedToolset))
	{
		FString JoinedToolset;
		FString JoinedTool;
		SplitName(WantedToolset, JoinedToolset, JoinedTool);
		if (!JoinedToolset.IsEmpty() && IsKnownToolset(JoinedToolset))
		{
			WantedToolset = JoinedToolset;
			WantedTool = JoinedTool;
		}
	}

	const FTurboMCPTraps& Traps = FTurboMCPTraps::Get();

	// Match a toolset by its full name or by its short form, because the full
	// name carries the module prefix and nobody types that from memory.
	auto ToolsetMatches = [&WantedToolset](const FString& InName)
	{
		return WantedToolset.IsEmpty()
			|| InName.Equals(WantedToolset, ESearchCase::IgnoreCase)
			|| InName.EndsWith(TEXT(".") + WantedToolset, ESearchCase::IgnoreCase);
	};

	const FToolsetEntry* ScopedToolset = WantedToolset.IsEmpty() ? nullptr
		: Toolsets.FindByPredicate([&ToolsetMatches](const FToolsetEntry& Entry)
		{
			return ToolsetMatches(Entry.Name);
		});
	if (!WantedToolset.IsEmpty() && ScopedToolset == nullptr)
	{
		FString Error = FString::Printf(TEXT("error: no toolset named '%s'."),
			*WantedToolset.Left(96).Replace(TEXT("\r"), TEXT("\\r")).Replace(TEXT("\n"), TEXT("\\n")));
		TArray<FString> Close;
		for (const FString& Known : KnownToolsetNames)
		{
			if (Known.Len() <= 128 && Known.Contains(WantedToolset, ESearchCase::IgnoreCase))
			{
				Close.Add(Known);
			}
		}
		Close.Sort();
		if (Close.Num() > 3) Close.SetNum(3);
		if (!Close.IsEmpty())
		{
			Error += TEXT(" Matching toolsets: ") + FString::Join(Close, TEXT(", ")) + TEXT(".");
		}
		return Error + TEXT(" ReadTurboMCPToolIndex lists registered toolsets.");
	}

    // schema:<tool> returns the registry object of one tool. The engine meta-tool of Unreal 5.8
    // describes a whole toolset only, which is about 130000 characters for the Edit toolset.
    if (WantedTool.StartsWith(TEXT("schema:")))
    {
        const FString SchemaTool = WantedTool.Mid(7).TrimStartAndEnd();
        if (SchemaTool.IsEmpty() || SchemaTool.Len() > 256)
            return TEXT("error: use ToolName=schema:<bare tool name>; ToolsetName may be empty to search all toolsets");
        const TSharedPtr<FJsonObject>* Found = nullptr;
        TArray<FString> Owners;
        for (const FToolsetEntry& Entry : Toolsets)
        {
            if (!ToolsetMatches(Entry.Name)) continue;
            for (const TSharedPtr<FJsonObject>& Tool : Entry.Tools)
            {
                if (!BareToolName(Field(Tool, TEXT("name"))).Equals(SchemaTool, ESearchCase::IgnoreCase)) continue;
                Owners.Add(Entry.Name);
                if (Found == nullptr) Found = &Tool;
            }
        }
        if (Found == nullptr)
            return FString::Printf(TEXT("error: no available tool named '%s' in the requested toolset scope. Use ToolName=names with a ToolsetName to list exact names."),
                *SchemaTool.Left(96).Replace(TEXT("\r"), TEXT("\\r")).Replace(TEXT("\n"), TEXT("\\n")));
        if (Owners.Num() > 1)
            return TEXT("error: the tool name is in more than one toolset: ") + FString::Join(Owners, TEXT(", ")) + TEXT(". Pass the exact ToolsetName.");
        FString SchemaJson;
        const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
            TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&SchemaJson);
        if (!FJsonSerializer::Serialize(Found->ToSharedRef(), Writer))
            return TEXT("error: the registry schema of this tool could not be serialized");
        // The required list is in the JSON too, but a client reads the first line before it parses the schema.
        TArray<FString> Required;
        const TSharedPtr<FJsonObject>* InputSchema = nullptr;
        if ((*Found)->TryGetObjectField(TEXT("inputSchema"), InputSchema) && InputSchema != nullptr)
            (*InputSchema)->TryGetStringArrayField(TEXT("required"), Required);
        return FString::Printf(TEXT("read: full registry schema of %s.%s, %d characters, not shortened; required parameters: %s. %s\n"),
            *Owners[0], *BareToolName(Field(*Found, TEXT("name"))), SchemaJson.Len(),
            Required.IsEmpty() ? TEXT("none") : *FString::Join(Required, TEXT(", ")), RequiredParameterRule) + SchemaJson;
    }

    // Read-only discovery over the live registry; sorted pages do not imply routing preference.
    // Syntax: find:<offset>:<words>. Keep the query intact after the first separator.
    if (WantedTool.StartsWith(TEXT("find:")))
    {
        FString OffsetText, Query;
        if (!WantedTool.Mid(5).Split(TEXT(":"), &OffsetText, &Query)
            || OffsetText.IsEmpty() || OffsetText.Len() > 8 || Query.Len() > 256 || Query.TrimStartAndEnd().IsEmpty())
            return TEXT("error: use ToolName=find:0:<search words>; ToolsetName may be empty; query maximum 256 characters");
        for (TCHAR Ch : OffsetText)
            if (Ch < TEXT('0') || Ch > TEXT('9')) return TEXT("error: search offset must contain decimal digits only");
        const int32 Offset = FCString::Atoi(*OffsetText);
        TArray<FString> Words;
        Query.ParseIntoArrayWS(Words);
        TArray<FString> Matches;
        for (const FToolsetEntry& Entry : Toolsets)
        {
            if (!ToolsetMatches(Entry.Name)) continue;
            for (const TSharedPtr<FJsonObject>& Tool : Entry.Tools)
            {
                const FString Name = Entry.Name + TEXT(".") + BareToolName(Field(Tool, TEXT("name")));
                const FString Searchable = Name + TEXT(" ") + Field(Tool, TEXT("description"));
                bool bMatches = true;
                for (const FString& Word : Words)
                    if (!Searchable.Contains(Word, ESearchCase::IgnoreCase)) { bMatches = false; break; }
                if (bMatches) Matches.Add(Name);
            }
        }
        Matches.Sort();
        if (Matches.IsEmpty()) return TEXT("read: no registered tools match all search words in the requested toolset scope");
        if (Offset >= Matches.Num()) return TEXT("error: search offset outside current results; restart with find:0:<search words>");
        FString Result = FString::Printf(TEXT("read: %d matching registered tools; offset %d; alphabetical, not a recommendation"), Matches.Num(), Offset);
        int32 End = Offset;
        // Reserve the bounded query plus routing guidance; never split a tool identity.
        const int32 FooterReserve = Query.Len() + 220;
        for (; End < Matches.Num() && End < Offset + 20; ++End)
        {
            const FString Row = TEXT("\n  ") + Matches[End];
            if (Result.Len() + Row.Len() + FooterReserve > HelpBudgetChars)
            {
                if (End == Offset)
                    return TEXT("error: a tool name exceeds the search budget; inspect ") TURBOMCP_DESCRIBE_TOOLSET_TOOL TEXT(" directly");
                break;
            }
            Result += Row;
        }
        if (End < Matches.Num()) Result += FString::Printf(TEXT("\nnext: keep ToolsetName; ToolName=find:%d:%s"), End, *Query);
        Result += TEXT("\nUse an exact tool name for parameters and traps. Search does not authorize edits or bypass refusals.");
        return Result;
    }

	// Name mode: every tool of the named toolset, one line each, on as few pages as the budget allows.
	if (bNamesMode && ScopedToolset != nullptr)
	{
		const FToolsetEntry& Entry = *ScopedToolset;
		if (ListOffset > 0 && ListOffset >= Entry.Tools.Num())
			return FString::Printf(TEXT("error: names offset %d is outside this toolset's %d tools; restart with ToolName=names"), ListOffset, Entry.Tools.Num());
		FString Names = FString::Printf(TEXT("read: %s, %d tools, names from offset %d"), *Entry.Name, Entry.Tools.Num(), ListOffset);
		Names.Reserve(NamesBudgetChars);
		// Reserve the continuation and the routing footer so that they are never cut. The reserve is the
		// real footer length plus one continuation line, so the rows get the rest of the budget.
		static const FString RoutingFooter = TEXT("\nFor one tool: ToolName=<bare name> gives compact help and traps; ToolName=schema:<bare name> gives its full registry schema.");
		constexpr int32 ContinuationReserve = 96;
		const int32 FooterReserve = RoutingFooter.Len() + ContinuationReserve;
		int32 Next = ListOffset;
		for (; Next < Entry.Tools.Num(); ++Next)
		{
			const TSharedPtr<FJsonObject>& Tool = Entry.Tools[Next];
			FString Line = FirstSentence(Field(Tool, TEXT("description")));
			Line.ReplaceInline(TEXT("\r"), TEXT(" "));
			Line.ReplaceInline(TEXT("\n"), TEXT(" "));
			Line.RemoveFromEnd(TEXT("."));
			if (Line.Len() > NameLineChars) Line = Line.Left(NameLineChars - 3).TrimEnd() + TEXT("...");
			const FString Row = FString::Printf(TEXT("\n%s - %s"), *BareToolName(Field(Tool, TEXT("name"))), *Line);
			if (Names.Len() + Row.Len() > NamesBudgetChars - FooterReserve)
			{
				if (Next == ListOffset)
					return TEXT("error: a tool name exceeds the names budget; use ToolName=find:0:<words> instead");
				break;
			}
			Names += Row;
		}
		if (Next < Entry.Tools.Num())
			Names += FString::Printf(TEXT("\n%d more. Continue with the same ToolsetName and ToolName=\"names:%d\"."), Entry.Tools.Num() - Next, Next);
		else Names += TEXT("\nEnd of toolset.");
		Names += RoutingFooter;
		return Names;
	}

	// Summary mode: one page of the named toolset.
	if (WantedTool.IsEmpty() && ScopedToolset != nullptr)
	{
		const FToolsetEntry& Entry = *ScopedToolset;
		if (ListOffset > 0 && ListOffset >= Entry.Tools.Num())
			return FString::Printf(TEXT("error: list offset %d is outside this toolset's %d tools; restart with ToolName empty"), ListOffset, Entry.Tools.Num());
		FString Summary = FString::Printf(TEXT("read: %s, %d tools, offset %d"),
			*Entry.Name, Entry.Tools.Num(), ListOffset);
		int32 Next = ListOffset;
		for (; Next < Entry.Tools.Num() && Next - ListOffset < 12; ++Next)
		{
			const TSharedPtr<FJsonObject>& Tool = Entry.Tools[Next];
			const FString Bare = BareToolName(Field(Tool, TEXT("name")));
			FString Description = FirstSentence(Field(Tool, TEXT("description")));
			Description.ReplaceInline(TEXT("\r"), TEXT(" "));
			Description.ReplaceInline(TEXT("\n"), TEXT(" "));
			if (Description.Len() > 120) Description = Description.Left(117) + TEXT("...");
			const FString Row = FString::Printf(TEXT("\n%s %s - %s"), *KindForTool(Entry.Name, Bare), *Bare, *Description);
			// Reserve space for the continuation, never cut a tool name in half.
			if (Summary.Len() + Row.Len() > HelpBudgetChars - 250)
			{
				if (Next == ListOffset)
					return TEXT("error: a tool name exceeds the summary budget; inspect the registry schema directly");
				break;
			}
			Summary += Row;
		}
		if (Next < Entry.Tools.Num())
			Summary += FString::Printf(TEXT("\n%d more. Continue with the same ToolsetName and ToolName=\"list:%d\"."), Entry.Tools.Num() - Next, Next);
		else Summary += TEXT("\nEnd of toolset.");
		Summary += TEXT("\nPass a listed bare tool name for full parameters and traps. ToolName=names lists every tool with one line.");

		return Summary;
	}

	// One tool: full help.
	for (const FToolsetEntry& Entry : Toolsets)
	{
		if (!ToolsetMatches(Entry.Name))
		{
			continue;
		}

		for (const TSharedPtr<FJsonObject>& Tool : Entry.Tools)
		{
			const FString Bare = BareToolName(Field(Tool, TEXT("name")));
			if (!Bare.Equals(WantedTool, ESearchCase::IgnoreCase))
			{
				continue;
			}

			FString Help = FString::Printf(TEXT("read: %s.%s"), *Entry.Name, *Bare);
			Help += FString::Printf(TEXT("\nkind: %s   source: %s"),
				*KindForTool(Entry.Name, Bare), *SourceOf(Entry.Name));
			if (!Entry.Name.StartsWith(TEXT("TurboMCP.")))
			{
				Help += NativeGuardLine;
			}
            // The play-session rule decides whether the call runs at all, so it precedes optional detail.
            if (Entry.Name.StartsWith(TEXT("TurboMCP.")) && KindForTool(Entry.Name, Bare) == TEXT("Read"))
            {
                const FString PlayRule = TurboMCPToolPolicy::DescribePlaySessionRule(Bare);
                if (!PlayRule.IsEmpty()) Help += TEXT("\n") + PlayRule;
            }
            // Keep execution and destructive effects before optional detail and truncation.
            if (Entry.Name.StartsWith(TEXT("TurboMCP.")))
            {
                if (Bare == TEXT("ReadTurboMCPBulkExport"))
                    Help += TEXT("\nusage: Export one bulk query without filling the client context. Reader=ReadTurboMCPRefsBatch with QueryJSON={\"folder\":\"/Game/UI\",\"recursive\":true,\"includeSeeds\":false} writes one JSON file containing every collected page. NodeFind uses asset, words, scope and graphName; WidgetInventory uses rules as a JSON string plus folder. Query names are lower-camel and case-sensitive. Do not supply cursor or format. Read complete and traversalFinished separately: a finished scan with skipped assets is incomplete. Limits produce a partial file, with nextCursor for continuing through the original reader. The file is on the editor machine. No project assets are explicitly saved; loading may execute project code. Export is not a cancellation or snapshot-isolation guarantee.");
                if (Bare == TEXT("ReadTurboMCPNodeFind"))
                    Help += TEXT("\nusage: Format=json returns one JSON document with hits, skipped assets, coverage and next_cursor. Follow every cursor until null; scan_finished does not imply complete when assets were skipped. saved_index_candidates are unconfirmed nodes of skipped assets: open the asset in the editor and search again to confirm one. CountOnly omits hit rows, not counts. Keep search arguments and assets unchanged between pages. Data Asset properties are outside graph search: use ReadTurboMCPRefsBatch and ReadTurboMCPDataAssetProperty before concluding an asset is unused.");
                else if (Bare == TEXT("ReadTurboMCPPlayCheck"))
                    Help += TEXT("\neffects: starts PIE and executes project code; NOT a passive read.");
                else if (Bare == TEXT("LookTurboMCPCapture"))
                    Help += TEXT("\neffects: no automatic undo; editor callbacks may run; a capture is not proof of graph correctness.");
                else if (Bare == TEXT("LookTurboMCPWidgetPreview"))
                    Help += TEXT("\neffects: Execution=allow runs widget/project code, including construction. The requested callback runs after construction; it does not simulate pointer/focus input. Empty/deny refuses. Effects are not sandboxed or reversible; this is NOT a passive image read.");
                else if (Bare == TEXT("EditTurboMCPSave"))
                    Help += TEXT("\neffects: writes packages even when not dirty. Widgets skip thumbnail drawing; other assets may execute thumbnail code. Partial saves are not rolled back; inspect each result. No explicit compile.");
                else if (Bare == TEXT("EditTurboMCPSaveWithoutThumbnail"))
                    Help += TEXT("\neffects: writes packages without thumbnail drawing; save callbacks still run. Partial saves are not rolled back; inspect each result. No explicit compile. Thumbnails may remain stale.");
                else if (Bare == TEXT("EditTurboMCPCompile"))
                    Help += TEXT("\neffects: compilation can reinstance classes and affect dependents. Does not save; inspect each asset's diagnostics before saving.");
                else if (Bare == TEXT("PreviewTurboMCPGraphTidy") || Bare == TEXT("EditTurboMCPGraphTidy"))
                {
                    // The safety limits come first, because the shortened help cuts from the end.
                    // The schema help of the parameters repeats the layout modes.
                    Help += TEXT("\nscope: unselected nodes stay fixed. Only the first explicit MainPath node may be an outside-selection fixed predecessor, connected to the next selected node; later path nodes must be selected. Scoped groups are placed near their connections. Force does not bypass collision, comment membership or fixed-boundary wire-growth limits (64..256 graph units of clearance per wire; aggregate allowance is the largest individual allowance). Preview does not move graph nodes. Edit rechecks the current graph and rolls back rejected geometry; no compile or save.\nlayout: LayoutMode=rows preserves the existing default. LayoutMode=blocks requests compact control-flow placement. Whole-graph blocks mode may move and resize existing comments around their original members; empty notes stay fixed. RouteWires=off is the default. RouteWires=orthogonal adds measured reroute chains with ChannelWidth=60 (20..400); selected-boundary links and routes without a clear channel are retained and reported. Movement, comment fitting and added knots share one undo; compile and save remain separate. CreateBoxes=false is the default; true adds nested block comments in whole-graph blocks mode and refuses partial overlaps. Local promotion is a separate explicit operation. Compact mode ranks seven straight-segment measures and refuses any >10% regression unless Force is explicit; visual review remains necessary. Compact previews include native 1:1 block detail tiles (up to 24 per side); omitted tiles are reported explicitly. Empty wire-only tiles are not exported, so use the overview to inspect long routes.");
                    Help += TEXT("\nscoped compact loop: an unforced edit refuses a LoopBody handoff that increases vertical pin separation across the selected boundary. The refusal names both nodes and pins; expand nodeIds to include the fixed controller and body to plan them together. Force explicitly reports an accepted row tradeoff, but still obeys the general fixed-boundary and overlap limits.");
                if (Bare == TEXT("PreviewTurboMCPGraphTidy"))
                    Help += TEXT("\nlarge plans: use PlanOffset=0 and PlanLimit=1..20 for numbered planned node, reader, generated-box and route-knot coordinates. Continue at the reported next offset while the graph is unchanged. Request GeometryOffset/GeometryLimit in separate calls for measured score evidence; a page replans the current graph and never reserves a later edit.");
                }
                else if (Bare == TEXT("EditTurboMCPAssetUndo"))
                    Help += TEXT("\neffects: undoes only the latest matching TurboMCP transaction. Requires its preview GUID; never skips unrelated edits. No explicit compile or save. The undone record is removed, so editor Redo is not available.");
                else if (Bare == TEXT("PreviewTurboMCPAssetRevert"))
                    Help += TEXT("\neffects: preview only; does not discard edits. Returns a one-use confirmation for EditTurboMCPAssetRevert, valid for 60 seconds and invalidated by memory or disk changes. Supports saved Blueprint and data-asset packages only; refuses open asset editors and detected live-world references. The edit discards ALL unsaved edits in the named package and may reset undo.");
                else if (Bare == TEXT("EditTurboMCPAssetRevert"))
                    Help += TEXT("\neffects: discards ALL unsaved edits in the named saved Blueprint or data-asset package; may reset undo. Confirm must be the current preview confirmation, expires after 60 seconds and is consumed before reload. Changes to memory or disk invalidate it. Refuses open asset editors and detected live-world references. Re-read values and references afterward. This is not a save or a normal undo.");
            }
            // Usage comes from the current tool contract; placeholders are not real asset IDs.
            if (Entry.Name.StartsWith(TEXT("TurboMCP.")))
            {
                if (Bare == TEXT("ReadTurboMCPTrace"))
                    Help += TEXT("\nusage: Action=status, NodeId empty. This reads trace state; arm/clear require EditTurboMCPTrace.");
                else if (Bare == TEXT("EditTurboMCPTrace"))
                    Help += TEXT("\nusage: Action=arm, NodeId=<actual node ID from the reader>; Action=clear, NodeId empty clears the trace registry. Action=status is also accepted. No start/stop action exists. Arming does not itself execute the graph.");
                else if (Bare == TEXT("ReadTurboMCPAssetSearch"))
                    Help += TEXT("\nusage: Query=type:Blueprint menu, Path=/Game/UI. Path includes subfolders by default. Set Recursive=false for direct assets. The path: filter inside Query matches folder text within the selected scope. Search uses registry data without loading or editing assets.");
                else if (Bare == TEXT("PreviewTurboMCPDataAssetCreate") || Bare == TEXT("EditTurboMCPDataAssetCreate"))
                    Help += TEXT("\nusage: ClassPath=<exact loaded UDataAsset class path>, PackagePath=/Game/Data/DA_New, InitialFieldsJSON={}, Save=false, AddToSourceControl=false. Preview first. Edit returns the exact asset path and current property revision. Class defaults are retained; use property edits afterward for containers and owned children. Creation is not idempotent. A partial save/add result does not mean creation failed; inspect the reported asset instead of retrying creation. Undo cannot remove a saved file.");
                else if (Bare == TEXT("ReadTurboMCPDataAssetProperty"))
                    Help += TEXT("\nusage: Asset=/Game/Icons/DA_Keyboard|/Game/Icons/DA_Gamepad, Property=Icons, Mode=keys. For loaded Blueprint defaults use Source=blueprint_defaults and Mode=values or keys. The JSON total includes empty and error rows. Keep the request fixed and copy nextOffset until -1. Re-read with Mode=legacy to get an edit revision.");
                else if (Bare == TEXT("ReadTurboMCPWidgetInventory"))
                    Help += TEXT("\nusage: Folder=/Game/UI, Rules={\"class\":\"/Script/UMG.Image\",\"assetFolder\":\"/Game/UI/Icons\"}. all combines rules across one Blueprint; any accepts one. Use an exact loaded CommonUI class path when that plugin is available. Each page scans at most PageSize candidates. Keep the filters and copy nextCursor. Use LoadUnloaded=false to skip package loads; missing candidates leave totals unknown. Evidence covers designer values and owned graph sites; runtime and embedded internals are separate.");
                else if (Bare == TEXT("PreviewTurboMCPGraphAppend") || Bare == TEXT("EditTurboMCPGraphAppend"))
                    Help += TEXT("\nusage: choose the existing Asset and exact GraphName. Discover creation IDs with PreviewTurboMCPNodeType and pin names with PreviewTurboMCPNodePins; engine search IDs may differ. In a function graph, Function|Result creates another Return with the existing function output pins; connect its execute input to a reachable branch and supply each required result value. It is unavailable in event, macro and construction graphs.\nLink grammar: write DestinationInput (-> SourceNode:SourceOutput). Example template:\n(<creation ID>\n    InputPin (-> <existing source ID>:OutputPin)) ; label Added\n(<existing destination type ID> ; <existing destination node ID>\n    InputPin (-> Added:OutputPin))\nReplace placeholders with exact discovered types, reader IDs and pins. The second form refers to an existing node, not a copy. Labels name preceding forms. Double-quote pin names containing spaces: \"Index Value\" 7 or InputPin (-> Added:\"Output Value\"). Use the exact discovered pin name, not a guessed display label. Do not write reverse links on output pins. Occupied inputs may be rewired: inspect the preview. Enhanced Input events are supported; unreachable calls are refused. Preview first; edit replans. No compile or save. New forms are not idempotent; do not blindly retry an uncertain edit.");
                else if (Bare == TEXT("PreviewTurboMCPGraphPatch") || Bare == TEXT("EditTurboMCPGraphPatch"))
                    Help += TEXT("\nusage template: Asset=<existing Blueprint path>, GraphName=<explicit existing graph>. For an existing PrintString call, replace <full reader node ID> below with that node's actual identity:\n(Development|PrintString ; <full reader node ID>\n    InString \"Hello\")\nPreview first. Patch changes literal defaults and links of existing nodes; it adds and removes no node. To make a link, write it on the input pin: execute (-> <full source node ID>:then). To break a link, put this line before the first form: ; tmcp-unlink-v1: {\"fromNode\":\"<source node ID>\",\"fromPin\":\"then\",\"toNode\":\"<destination node ID>\",\"toPin\":\"execute\"}. The schema checks each link; the preview lists every link made or broken, including a link that the schema displaces. The type and pin must match the target node; placeholders are not accepted IDs.");
            }

            // Batch recovery and scope restrictions are part of safe use, not
            // optional detail. Keep them in compact help as well as the schema.
            const bool bBatch = Bare == TEXT("PreviewTurboMCPBatchEdit") || Bare == TEXT("EditTurboMCPBatchEdit");
            const FString Description = Field(Tool, TEXT("description"));
            Help += FString::Printf(TEXT("\nwhat: %s"), *(bBatch ? Description : FirstSentence(Description)));

            FString RequiredSummary = TEXT("\nrequired parameters (live schema):");
            bool bHasRequiredParameters = false;
            FString OptionalSummary;
			// Parameters, straight out of the schema the registry published.
			const TSharedPtr<FJsonObject>* InputSchema = nullptr;
			if (Tool->TryGetObjectField(TEXT("inputSchema"), InputSchema) && InputSchema != nullptr)
			{
				const TSharedPtr<FJsonObject>* Properties = nullptr;
				if ((*InputSchema)->TryGetObjectField(TEXT("properties"), Properties)
					&& Properties != nullptr)
				{
					TArray<FString> RequiredParameters;
					(*InputSchema)->TryGetStringArrayField(TEXT("required"), RequiredParameters);
					const int32 ParamCount = (*Properties)->Values.Num();
					Help += FString::Printf(TEXT("\nparameters: %d"), ParamCount);
					if (ParamCount > 0)
					{
						Help += TEXT(". ");
						Help += RequiredParameterRule;
					}

					// JsonObject keys can be FString or FSharedString depending on engine configuration.
					TArray<TPair<FString, TSharedPtr<FJsonValue>>> OrderedProperties;
					OrderedProperties.Reserve(ParamCount);
					for (const auto& Property : (*Properties)->Values)
					{
						OrderedProperties.Emplace(FString(*Property.Key), Property.Value);
					}
					OrderedProperties.Sort([](const auto& A, const auto& B) { return A.Key < B.Key; });
					for (const TPair<FString, TSharedPtr<FJsonValue>>& Property : OrderedProperties)
					{
						FString Type = TEXT("any");
						FString PropDescription;
						const TSharedPtr<FJsonObject>* PropObject = nullptr;
						if (Property.Value.IsValid()
							&& Property.Value->TryGetObject(PropObject)
							&& PropObject != nullptr)
						{
							Type = Field(*PropObject, TEXT("type"));
							if (Type.IsEmpty())
							{
								Type = TEXT("any");
							}
							PropDescription = Field(*PropObject, TEXT("description"));
						}

                        if (RequiredParameters.Contains(Property.Key))
                        {
                            RequiredSummary += FString::Printf(TEXT("\n  %s: %s"), *Property.Key, *Type);
                            bHasRequiredParameters = true;
                        }
                        else
                        {
                            OptionalSummary += OptionalSummary.IsEmpty() ? TEXT("\noptional parameters (live schema): ") : TEXT(", ");
                            OptionalSummary += FString::Printf(TEXT("%s: %s"), *Property.Key, *Type);
                        }
						const TCHAR* Requirement = RequiredParameters.Contains(Property.Key)
							? TEXT("required") : TEXT("optional");
						Help += PropDescription.IsEmpty()
							? FString::Printf(TEXT("\n  %s: %s [%s]"), *Property.Key, *Type, Requirement)
							: FString::Printf(TEXT("\n  %s: %s [%s] - %s"),
								*Property.Key, *Type, Requirement, *PropDescription.TrimStartAndEnd());
						if (PropObject && (*PropObject).IsValid())
						{
							TSharedRef<FJsonObject> Constraints = MakeShared<FJsonObject>();
							for (const TCHAR* Key : { TEXT("enum"), TEXT("const"), TEXT("default"), TEXT("minimum"), TEXT("maximum"), TEXT("pattern") })
							{
								const TSharedPtr<FJsonValue>* Value = (*PropObject)->Values.Find(Key);
								if (Value && Value->IsValid()) Constraints->SetField(Key, *Value);
							}
							if (Constraints->Values.Num() > 0)
							{
								FString ConstraintText;
								auto Writer = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&ConstraintText);
								if (FJsonSerializer::Serialize(Constraints, Writer))
									Help += TEXT("\n    schema: ") + ConstraintText;
							}
						}

					}

					if (ParamCount == 0)
					{
						Help += TEXT(" (this tool takes no parameters)");
					}
				}
				else
				{
					Help += TEXT("\nparameters: unavailable (schema has no properties object). Use ") TURBOMCP_DESCRIBE_TOOLSET_TOOL TEXT("; do not assume this tool takes no arguments.");
				}
            }
            else
            {
                Help += TEXT("\nparameters: unavailable (schema has no inputSchema object). Use ") TURBOMCP_DESCRIBE_TOOLSET_TOOL TEXT("; do not guess arguments.");
            }

			if (Bare == TEXT("ReadTurboMCPRefsBatch") && KindOf(Entry.Name) == TEXT("Read"))
			{
				Help += TEXT("\nRead the JSON records and reuse nextCursor until it is empty. Check complete and totalIsExact before treating the observed count as final.");
			}

			// Traps come from the data file, never from code (D-07).
			const FTurboMCPTraps::FToolInfo* Info = Traps.FindForTool(Entry.Name, Bare);
			if (Info != nullptr && Info->Parameters.Num() > 0)
			{
				// Supplemental notes describe engine-specific forms; the registry
				// above remains authoritative for parameter names and requiredness.
				TArray<FString> NoteNames;
				Info->Parameters.GetKeys(NoteNames);
				NoteNames.Sort();
				Help += TEXT("\nparameter notes (supplemental; use the live schema above):");
				for (const FString& NoteName : NoteNames)
				{
					Help += FString::Printf(TEXT("\n  %s: %s"), *NoteName, *Info->Parameters.FindChecked(NoteName));
				}
			}
			if (Info != nullptr && Info->Traps.Num() > 0)
			{
				Help += FString::Printf(TEXT("\ntraps: %d"), Info->Traps.Num());
				for (const FString& Trap : Info->Traps)
				{
					Help += TEXT("\n  - ") + Trap;
				}
			}
			else if (Info != nullptr)
			{
				Help += TEXT("\ntraps: none recorded for this tool.");
			}
			else if (!Traps.GetLoadError().IsEmpty())
			{
				// P1: say the notes could not be read rather than implying that
				// none exist.
				Help += FString::Printf(TEXT("\ntraps: not available. %s"), *Traps.GetLoadError());
			}
			else
			{
				Help += FString::Printf(
					TEXT("\ntraps: none recorded for this tool. Notes were read from %s."),
					*Traps.GetLoadedFrom());
			}

            // Every parameter name and type must survive compact-help truncation:
            // a caller cannot ask for an optional parameter that the help omits.
            // Reserve their space before shortening descriptive details. If the
            // schema itself exceeds the budget, completeness takes precedence.
            if (!bHasRequiredParameters) RequiredSummary.Empty();
            const int32 DetailBudget = FMath::Max(0, HelpBudgetChars - RequiredSummary.Len());
            if (Help.Len() > DetailBudget)
            {
                // Point to the one-tool schema: the engine meta-tool returns the whole toolset.
                const FString Notice = FString::Printf(TEXT("\n[Compact help shortened. Call ReadTurboMCPToolHelp with this ToolsetName and ToolName=schema:%s for full parameter descriptions and constraints.]"), *Bare);
                FString Prefix = Help.Left(FMath::Max(0, DetailBudget - Notice.Len() - OptionalSummary.Len()));
                // Cut at the end of a line or of a sentence. A line cut alone can drop the whole
                // description of a parameter, because each description is one line.
                int32 LastLine = INDEX_NONE;
                Prefix.FindLastChar(TEXT('\n'), LastLine);
                const int32 LastSentence = Prefix.Find(TEXT(". "), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
                if (LastSentence > LastLine) Prefix.LeftInline(LastSentence + 1);
                else if (LastLine != INDEX_NONE) Prefix.LeftInline(LastLine);
                Help = Prefix + Notice + OptionalSummary;
            }

            Help += RequiredSummary;
			return Help;
		}
	}

	// A name error describes the discovery result, not editor health.
	FString Error = FString::Printf(TEXT("error: no tool named '%s'"),
		*WantedTool.Left(96).Replace(TEXT("\r"), TEXT("\\r")).Replace(TEXT("\n"), TEXT("\\n")));
	if (ScopedToolset != nullptr)
	{
		Error += FString::Printf(TEXT(" in toolset '%s'. Call ReadTurboMCPToolHelp with the same ToolsetName ")
			TEXT("and an empty ToolName to list available tools."), *ScopedToolset->Name);
	}
	else
	{
		Error += TEXT(" in the available toolsets. Use ToolName=find:0:<words> to search.");
	}
	return Error;
}
