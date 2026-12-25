// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPDataTableRows.h"
#include "TurboMCPTransactionGuard.h"
#include "TurboMCPResult.h"

#include "DataTableEditorUtils.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "UObject/StructOnScope.h"
#include "Editor/TransBuffer.h"
#include "Engine/CompositeDataTable.h"
#include "Engine/DataTable.h"
#include "Misc/OutputDevice.h"
#include "UObject/Class.h"
#include "UObject/NameTypes.h"
#include "UObject/Package.h"
#include "UObject/UObjectHash.h"
#include "UObject/UnrealType.h"
#include "TurboMCPAssetResolver.h"

namespace FTurboMCPDataTableRows
{
namespace
{
	/** The engine's own port flags for a copy, which is what the data table editor's paste path uses. */
	constexpr int32 CopyFlags = PPF_Copy;

	bool NamesFit(const TArray<FRowOp>& Ops)
	{
		for (const FRowOp& Op : Ops)
		{
			if (Op.RowName.Len() >= NAME_SIZE) return false;
			for (const FFieldEdit& Edit : Op.Fields)
			{
				if (Edit.Name.Len() >= NAME_SIZE) return false;
			}
		}
		return true;
	}


	/**
	 * CAPTURES WHAT THE ENGINE'S IMPORTER SAYS, INSTEAD OF PRINTING IT TO THE LOG.
	 *
	 * MEASURED REASON: `UScriptStruct::ImportText` takes an `FOutputDevice*` for its errors
	 * (`Class.h:2457`). The obvious-looking `&GError` IS NOT A CAPTURING DEVICE - it is a global that writes to the
	 * log - so a refusal would arrive at the caller as a bare "the struct refused the text" with the engine's own
	 * wording lost in a log nobody reads. **A REFUSAL THAT DOES NOT SAY WHY IS THE DEFECT THIS PROJECT KEEPS
	 * RECORDING**, and this four-line device is what keeps the engine's own words.
	 */
	class FRowLogCapture : public FOutputDevice
	{
	public:
		FString Text;
        bool bHadError = false;

		virtual void Serialize(const TCHAR* Message, ELogVerbosity::Type Verbosity, const FName& Category) override
		{
            if (Verbosity == ELogVerbosity::Error || Verbosity == ELogVerbosity::Fatal) bHadError = true;
			if (!Text.IsEmpty())
			{
				Text += TEXT("; ");
			}
			Text += Message;
		}
	};

	/**
	 * SPLIT `(A=1,B=(C=2))` INTO ITS TOP-LEVEL `A=1` AND `B=(C=2)` PAIRS.
	 *
	 * A NESTED STRUCT'S VALUE CONTAINS COMMAS AND ITS OWN PARENTHESES, so a plain split on a comma would cut a
	 * struct field in half and the import would then fail on text this function had corrupted. Depth is tracked and
	 * only depth-1 commas separate fields. **THE NESTED CASE IS THE EXPECTED CASE RATHER THAN AN EDGE CASE, because
	 * `Spec/06_ACCEPTANCE.md` gives TA-14 four fields and says ONE OF THEM IS A STRUCT TYPE.**
	 */
	bool SplitTopLevel(const FString& Body, TArray<FString>& Out, bool bValidateSyntax = false)
	{
		Out.Reset();
		int32 Depth = 0;
		bool bInQuotes = false;
		FString Current;

		for (int32 Index = 0; Index < Body.Len(); ++Index)
		{
			const TCHAR Ch = Body[Index];

			// A QUOTED STRING MAY CONTAIN COMMAS AND PARENTHESES THAT ARE DATA RATHER THAN STRUCTURE.
			if (Ch == TCHAR('"'))
			{
                int32 Backslashes = 0;
                for (int32 Previous = Index - 1; Previous >= 0 && Body[Previous] == TCHAR('\\'); --Previous)
                    ++Backslashes;
                if ((Backslashes % 2) == 0) bInQuotes = !bInQuotes;
				Current.AppendChar(Ch);
				continue;
			}

			if (!bInQuotes)
			{
				if (Ch == TCHAR('('))
				{
					++Depth;
				}
				else if (Ch == TCHAR(')'))
				{
					if (bValidateSyntax && Depth == 0) { Out.Reset(); return false; }
					--Depth;
				}
				else if (Ch == TCHAR(',') && Depth == 0)
				{
					Out.Add(Current);
					Current.Reset();
					continue;
				}
			}

			Current.AppendChar(Ch);
		}

		if (bValidateSyntax && (bInQuotes || Depth != 0)) { Out.Reset(); return false; }
		if (!Current.IsEmpty())
		{
			Out.Add(Current);
		}
		return true;
	}

	/** The name to the left of the first `=`, trimmed. Empty when there is no `=` at all. */
	FString PairName(const FString& Pair)
	{
		int32 Equals = INDEX_NONE;
		if (!Pair.FindChar(TCHAR('='), Equals))
		{
			return FString();
		}
		return Pair.Left(Equals).TrimStartAndEnd();
	}

	/** True when two field names are the same field. */
	bool SameField(const FString& A, const FString& B)
	{
		// `FName` COMPARISON IS CASE-INSENSITIVE. The struct's fields come back from the engine and the caller's
		// spelling comes from a person, so comparing case-sensitively would refuse `health` for a field the engine
		// calls `Health` - A REFUSAL ABOUT SPELLING RATHER THAN ABOUT THE REQUEST.
		return A.Equals(B, ESearchCase::IgnoreCase);
	}

	/** Every field name the struct declares, for a refusal that names the real ones. */
	FString FieldNames(const UScriptStruct* Struct)
	{
		TArray<FString> Names;
		for (TFieldIterator<FProperty> It(Struct); It; ++It)
		{
			Names.Add(FString::Printf(TEXT("%s [internal: %s]"), *It->GetDisplayNameText().ToString(), *It->GetName()));
		}
		return FString::Join(Names, TEXT(", "));
	}

	/** Preserve internal-name calls; otherwise accept one unambiguous display label. */
	bool ResolveFieldLabel(const UScriptStruct* Struct, const FString& Name, FString& ResolvedName)
	{
		for (TFieldIterator<FProperty> It(Struct); It; ++It)
		{
			if (SameField(It->GetName(), Name)) { ResolvedName = It->GetName(); return true; }
		}
		int32 Matches = 0;
		for (TFieldIterator<FProperty> It(Struct); It; ++It)
		{
			if (SameField(It->GetDisplayNameText().ToString(), Name))
			{
				ResolvedName = It->GetName();
				++Matches;
			}
		}
		return Matches == 1;
	}

	/** The engine's text for one field of a row, so the preview can print what is there now. */
	FString OneFieldText(const UScriptStruct* Struct, const uint8* Row, const FString& FieldName)
	{
		if (Row == nullptr)
		{
			return FString();
		}

		for (TFieldIterator<FProperty> It(Struct); It; ++It)
		{
			if (SameField(It->GetName(), FieldName))
			{
				FString Text;
				It->ExportTextItem_Direct(Text, It->ContainerPtrToValuePtr<void>(Row), nullptr, nullptr, CopyFlags);
				return Text;
			}
		}
		return FString();
	}

	/**
	 * THE WHOLE ROW AS THE ENGINE PRINTS IT, which is the base the merge works on.
	 *
	 * `UScriptStruct::ExportText` (`Class.h:2443`) is the matching half of the `ImportText` the values go through,
	 * so the text this function produces is text the engine is guaranteed to accept back - WHICH IS THE WHOLE REASON
	 * A FIELD THE CALLER DID NOT MENTION SURVIVES: it is in the export, so it is in the import.
	 */
	FString WholeRowText(const UScriptStruct* Struct, const uint8* Row, UObject* Owner)
	{
		FString Text;
		Struct->ExportText(Text, Row, nullptr, Owner, CopyFlags, nullptr);
		return Text;
	}

	/**
	 * The text for a row that does not exist yet: THE STRUCT'S OWN DEFAULTS, so an unmentioned field of a new row
	 * gets its default rather than an indeterminate value.
	 *
	 * *** AND THIS IS WHERE A GUESS WAS WRONG, WHICH IS WHY THE ENGINE IS READ RATHER THAN RECALLED. *** The first
	 * version called `UScriptStruct::GetDefaultInstance()`. MEASURED: THAT METHOD DOES NOT EXIST -
	 * `error C2039: 'GetDefaultInstance' is not a member of 'UScriptStruct'`. What DOES exist is
	 * `UStruct::InitializeStruct(void*, int32)` (`Class.h:754`) and `UStruct::DestroyStruct(void*, int32)`
	 * (`Class.h:763`), which apply and release the struct's defaults IN PLACE. So the buffer is allocated, the
	 * DEFAULTS ARE APPLIED TO IT rather than the buffer being assumed to hold them, it is exported, and it is
	 * destroyed - so a nested struct field gets its own defaults applied instead of being zeroed.
	 */
	FString DefaultRowText(const UScriptStruct* Struct)
	{
		const int32 Size = Struct->GetStructureSize();
		if (Size <= 0)
		{
			return FString();
		}

		uint8* Buffer = (uint8*)FMemory::Malloc(Size, Struct->GetMinAlignment());
		// THE DEFAULTS ARE APPLIED, NOT ASSUMED: `InitializeStruct` is what the engine itself calls to make a
		// struct instance valid, so this cannot disagree with what `AddRow` will produce.
		Struct->InitializeStruct(Buffer);

		FString Text;
		Struct->ExportText(Text, Buffer, nullptr, nullptr, CopyFlags, nullptr);

		// RELEASED WITH THE MATCHING CALL, so a struct holding a container does not leak it.
		Struct->DestroyStruct(Buffer);
		FMemory::Free(Buffer);

		return Text;
	}

	/** Every row name, for a refusal that names them. */
	FString RowNames(const TMap<FName, uint8*>& Rows)
	{
		TArray<FString> Names;
		for (const TPair<FName, uint8*>& Pair : Rows)
		{
			Names.Add(Pair.Key.ToString());
		}
		return Names.Num() > 0 ? FString::Join(Names, TEXT(", ")) : TEXT("(none)");
	}

	/** Merge the caller's `Field=Value` pairs into the engine's own export of the row. */
	void MergeIntoExport(const FString& Exported, const TArray<FFieldEdit>& Fields, FString& Out)
	{
		// The export is `(A=1,B=2)`. Strip ONE outer pair of parentheses; anything else is left alone and the
		// import will report it, which is better than this function guessing at a shape it did not expect.
		FString Body = Exported;
		if (Body.Len() >= 2 && Body[0] == TCHAR('(') && Body[Body.Len() - 1] == TCHAR(')'))
		{
			Body = Body.Mid(1, Body.Len() - 2);
		}

		TArray<FString> Pairs;
		SplitTopLevel(Body, Pairs);

		// A field the caller named is REPLACED IN PLACE, so the order the engine printed is preserved and the
		// preview's text and the written text cannot disagree about order.
		for (const FFieldEdit& Edit : Fields)
		{
			bool bReplaced = false;
			for (FString& Pair : Pairs)
			{
				if (SameField(PairName(Pair), Edit.Name))
				{
					Pair = FString::Printf(TEXT("%s=%s"), *Edit.Name, *Edit.Text);
					bReplaced = true;
					break;
				}
			}
			if (!bReplaced)
			{
				Pairs.Add(FString::Printf(TEXT("%s=%s"), *Edit.Name, *Edit.Text));
			}
		}

		Out = FString::Printf(TEXT("(%s)"), *FString::Join(Pairs, TEXT(",")));
	}

	/** Import text into an existing struct instance, returning the engine's own error text when it refuses. */
	bool ImportRow(const UScriptStruct* Struct, uint8* Row, UObject* Owner, const FString& Text, FString& OutError)
	{
		FRowLogCapture Capture;
		const TCHAR* After = Struct->ImportText(*Text, Row, Owner, CopyFlags, &Capture,
			Struct->GetPathName());

		if (After == nullptr || Capture.bHadError)
		{
			OutError = FString::Printf(
				TEXT("the row struct refused '%s'. The accepted spelling is the struct's own export text, for ")
				TEXT("example (Health=100,Name=\"x\"). Its fields are: %s%s"),
				*Text, *FieldNames(Struct),
				Capture.Text.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(". The engine said: %s"), *Capture.Text));
			return false;
		}
        if (!FString(After).TrimStartAndEnd().IsEmpty())
        {
            OutError = TEXT("row import left trailing text; the entire value must be valid engine export text");
            return false;
        }
		return true;
	}

	/** Most composite tables named in one report. */
	constexpr int32 MaxCompositeLines = 20;

	/**
	 * Loaded composite tables that include Table, directly or through another composite table.
	 * Unloaded composite tables are out of scope: a composite table builds its rows from its parents when it loads.
	 */
	void FindIncludingComposites(const UDataTable* Table, TArray<const UCompositeDataTable*>& Out)
	{
		Out.Reset();
		TArray<UObject*> Candidates;
		GetObjectsOfClass(UCompositeDataTable::StaticClass(), Candidates, /*bIncludeDerivedClasses=*/true);
		TSet<const UDataTable*> Included;
		Included.Add(Table);
		// Repeat until no composite table is added, so a composite of a composite is found in any object order.
		for (bool bAdded = true; bAdded;)
		{
			bAdded = false;
			for (const UObject* Candidate : Candidates)
			{
				const UCompositeDataTable* Composite = Cast<UCompositeDataTable>(Candidate);
				if (!IsValid(Composite) || Included.Contains(Composite)) continue;
				for (const UDataTable* Parent : Composite->GetParentTables())
				{
					if (Parent != nullptr && Included.Contains(Parent))
					{
						Included.Add(Composite);
						Out.Add(Composite);
						bAdded = true;
						break;
					}
				}
			}
		}
		Out.Sort([](const UCompositeDataTable& A, const UCompositeDataTable& B) { return A.GetPathName() < B.GetPathName(); });
	}

	/**
	 * The requested rows of a composite table that differ from the parent table that supplies them.
	 * The last parent with the row and the same row struct supplies it, as in UCompositeDataTable::UpdateCachedRowMap.
	 */
	void FindStaleCompositeRows(const UCompositeDataTable* Composite, const TArray<FName>& RowNames, TArray<FString>& OutStale)
	{
		const UScriptStruct* Struct = Composite->GetRowStruct();
		for (const FName& RowName : RowNames)
		{
			const uint8* Expected = nullptr;
			for (const UDataTable* Parent : Composite->GetParentTables())
			{
				if (Parent == nullptr || Parent->GetRowStruct() != Struct) continue;
				if (const uint8* ParentRow = Parent->GetRowMap().FindRef(RowName)) Expected = ParentRow;
			}
			const uint8* Actual = Composite->GetRowMap().FindRef(RowName);
			const bool bCurrent = Expected == nullptr
				? Actual == nullptr
				: (Actual != nullptr && Struct != nullptr && Struct->CompareScriptStruct(Actual, Expected, PPF_None));
			if (!bCurrent) OutStale.Add(RowName.ToString());
		}
	}

	/** One report section: each loaded composite table that includes Table, and whether its requested rows are current. */
	FString CompositeReport(const UDataTable* Table, const TArray<FName>& RowNames)
	{
		TArray<const UCompositeDataTable*> Composites;
		FindIncludingComposites(Table, Composites);
		if (Composites.IsEmpty())
		{
			return TEXT("\ncomposite tables that include this table: none loaded. A composite table that loads later ")
				TEXT("builds its rows from its parent tables.");
		}
		FString Out = FString::Printf(TEXT("\ncomposite tables that include this table: %d loaded"), Composites.Num());
		int32 Shown = 0;
		for (const UCompositeDataTable* Composite : Composites)
		{
			if (Shown++ >= MaxCompositeLines)
			{
				Out += FString::Printf(TEXT("\n  (%d more composite table(s) not checked)"), Composites.Num() - MaxCompositeLines);
				break;
			}
			TArray<FString> Stale;
			FindStaleCompositeRows(Composite, RowNames, Stale);
			Out += Stale.IsEmpty()
				? FString::Printf(TEXT("\n  %s: current for the %d requested row(s)"), *Composite->GetPathName(), RowNames.Num())
				: FString::Printf(TEXT("\n  %s: STALE rows %s. The composite table did not rebuild; reload it or edit ")
					TEXT("one row of a parent table in the editor."), *Composite->GetPathName(), *FString::Join(Stale, TEXT(", ")));
		}
		return Out;
	}

	/** One named row while the operations run in order. */
	struct FSequenceRow
	{
		FName Name;
		/** The spelling of the first operation that named the row. */
		FString Spelling;
		bool bExistedBefore = false;
		bool bExists = false;
		/** True when a removal ran on the row, so its values from before the call are gone. */
		bool bRemoved = false;
		/** True when `Text` holds the merged row text. */
		bool bHasText = false;
		FString Text;
		/** The last requested text of each field since the row was last added. */
		TMap<FName, FString> Expected;
	};

	/** How the row ends. A kept row without a removal gives `Changed`, even when its text is the same. */
	ERowFinal EndOf(const FSequenceRow& Row)
	{
		if (!Row.bExists) return Row.bExistedBefore ? ERowFinal::Removed : ERowFinal::Absent;
		if (!Row.bExistedBefore) return ERowFinal::Added;
		return Row.bRemoved ? ERowFinal::Replaced : ERowFinal::Changed;
	}

	/**
	 * Runs the operations in order on row names and row texts. Writes nothing. The field names must be internal
	 * names. `Skip` marks refused operations and can be null. `OutChanges` can be null.
	 */
	void Simulate(UDataTable* Table, const UScriptStruct* Struct, const TArray<FRowOp>& Ops, const TBitArray<>* Skip,
		TArray<FSequenceRow>& OutRows, TArray<FString>& OutRefusals, TArray<FFieldChange>* OutChanges)
	{
		const TMap<FName, uint8*>& Rows = Table->GetRowMap();
		OutRows.Reset();
		TMap<FName, int32> SlotByName;
		SlotByName.Reserve(Ops.Num());
		// The struct defaults are exported at most once per call, and only when a set adds a row.
		FString DefaultText;
		bool bHasDefaultText = false;
		// After one refused operation the state of its row is unknown, so a later refusal can be false.
		TSet<FName> UnknownRows;

		for (int32 OpIndex = 0; OpIndex < Ops.Num(); ++OpIndex)
		{
			const FRowOp& Op = Ops[OpIndex];
			const FName Name(*Op.RowName);
			if (Skip != nullptr && (*Skip)[OpIndex])
			{
				UnknownRows.Add(Name);
				continue;
			}
			if (UnknownRows.Contains(Name)) continue;
			const int32* KnownSlot = SlotByName.Find(Name);
			int32 Slot = KnownSlot != nullptr ? *KnownSlot : INDEX_NONE;
			if (Slot == INDEX_NONE)
			{
				Slot = OutRows.AddDefaulted();
				SlotByName.Add(Name, Slot);
				FSequenceRow& First = OutRows[Slot];
				First.Name = Name;
				First.Spelling = Op.RowName;
				First.bExistedBefore = Rows.Contains(Name);
				First.bExists = First.bExistedBefore;
			}
			FSequenceRow& Row = OutRows[Slot];

			if (Op.Op == ERowOp::Remove)
			{
				if (!Row.bExists)
				{
					OutRefusals.Add(FString::Printf(
						TEXT("'%s' removes the row '%s', which is absent at that point of the request: the table does ")
						TEXT("not have it, or an earlier operation of this call removed it. Its rows are: %s"),
						*Op.Source, *Op.RowName, *RowNames(Rows)));
					continue;
				}
				Row.bExists = false;
				Row.bRemoved = true;
				Row.bHasText = false;
				Row.Text.Reset();
				Row.Expected.Reset();
				continue;
			}

			const bool bAdds = !Row.bExists;
			// Only a row that existed before the call and was never removed still holds its old values.
			const bool bOriginal = Row.bExists && Row.bExistedBefore && !Row.bRemoved;
			if (!Row.bHasText)
			{
				if (bAdds)
				{
					if (!bHasDefaultText)
					{
						DefaultText = DefaultRowText(Struct);
						bHasDefaultText = true;
					}
					Row.Text = DefaultText;
				}
				else
				{
					Row.Text = WholeRowText(Struct, Rows.FindChecked(Name), Table);
				}
				Row.bHasText = true;
			}

			if (OutChanges != nullptr)
			{
				for (const FFieldEdit& Edit : Op.Fields)
				{
					FFieldChange Change;
					Change.RowName = Op.RowName;
					Change.Field = Edit.Name;
					Change.NewText = Edit.Text;
					if (const FString* Earlier = Row.Expected.Find(FName(*Change.Field)))
					{
						Change.OldText = *Earlier;
						Change.bUnchanged = Earlier->Equals(Edit.Text, ESearchCase::CaseSensitive);
					}
					else if (bAdds)
					{
						Change.OldText = TEXT("(new row)");
					}
					else if (bOriginal)
					{
						Change.OldText = OneFieldText(Struct, Rows.FindChecked(Name), Edit.Name);
						// A SET THAT CHANGES NOTHING IS REPORTED AND FLAGGED rather than hidden, because a caller who
						// asked for it should be able to see that the table already agreed.
						Change.bUnchanged = Change.OldText.Equals(Edit.Text, ESearchCase::CaseSensitive);
					}
					else
					{
						Change.OldText = TEXT("(struct default)");
					}
					OutChanges->Add(MoveTemp(Change));
				}
			}

			FString Merged;
			MergeIntoExport(Row.Text, Op.Fields, Merged);
			Row.Text = MoveTemp(Merged);
			Row.bExists = true;
			for (const FFieldEdit& Edit : Op.Fields)
			{
				Row.Expected.Add(FName(*Edit.Name), Edit.Text);
			}
		}
	}
}

FString Parse(const TArray<FString>& Lines, TArray<FRowOp>& Out)
{
	Out.Reset();
	TArray<FRowOp> Parsed;
	if (Lines.Num() == 0)
	{
		return TEXT("error: no row operations given. Each line is `name = field=value, field=value` to set a row ")
			TEXT("or `- name` to remove one.");
	}

	for (const FString& Raw : Lines)
	{
		const FString Line = Raw.TrimStartAndEnd();
		if (Line.IsEmpty())
		{
			continue;
		}

		FRowOp Op;
		Op.Source = Line;

		// A LEADING `-` IS THE REMOVAL FORM, and it is spelled out in the refusal below so a caller who wrote
		// something else is told BOTH forms rather than only the one they missed.
		if (Line.StartsWith(TEXT("-")))
		{
			Op.Op = ERowOp::Remove;
			Op.RowName = Line.RightChop(1).TrimStartAndEnd();
			if (Op.RowName.IsEmpty())
			{
				return FString::Printf(TEXT("error: '%s' removes a row but names none."), *Line);
			}
			Parsed.Add(MoveTemp(Op));
			continue;
		}

		int32 Equals = INDEX_NONE;
		if (!Line.FindChar(TCHAR('='), Equals))
		{
			return FString::Printf(
				TEXT("error: '%s' is neither form. Write `name = field=value, field=value` to set a row, ")
				TEXT("or `- name` to remove one."), *Line);
		}

		Op.Op = ERowOp::Set;
		Op.RowName = Line.Left(Equals).TrimStartAndEnd();
		if (Op.RowName.IsEmpty())
		{
			return FString::Printf(TEXT("error: '%s' sets fields but names no row."), *Line);
		}

		const FString Body = Line.RightChop(Equals + 1).TrimStartAndEnd();
		if (Body.IsEmpty())
		{
			return FString::Printf(
				TEXT("error: '%s' names a row and gives no field. Naming no field changes nothing, which is not ")
				TEXT("something to ask for."), *Line);
		}

		TArray<FString> Pairs;
		if (!SplitTopLevel(Body, Pairs, /*bValidateSyntax=*/true))
		{
			return FString::Printf(TEXT("error: row '%s' has unbalanced parentheses or an unterminated quoted value; quote text containing literal delimiters. Nothing was parsed."), *Op.RowName);
		}
		for (const FString& Pair : Pairs)
		{
			const FString Trimmed = Pair.TrimStartAndEnd();
			if (Trimmed.IsEmpty())
			{
				continue;
			}

			int32 FieldEquals = INDEX_NONE;
			if (!Trimmed.FindChar(TCHAR('='), FieldEquals))
			{
				return FString::Printf(
					TEXT("error: '%s' has no `=` between a field name and its value. Write `field=value`."),
					*Trimmed);
			}

			FFieldEdit Edit;
			Edit.Name = Trimmed.Left(FieldEquals).TrimStartAndEnd();
			Edit.Text = Trimmed.RightChop(FieldEquals + 1).TrimStartAndEnd();
			if (Edit.Name.IsEmpty())
			{
				return FString::Printf(TEXT("error: '%s' has a value and no field name."), *Trimmed);
			}
			Op.Fields.Add(MoveTemp(Edit));
		}

		if (Op.Fields.IsEmpty())
		{
			return TEXT("error: a set operation must contain at least one field=value pair; separators alone do not create a row.");
		}
		Parsed.Add(MoveTemp(Op));
	}

	if (Parsed.Num() == 0)
	{
		return TEXT("error: every line was empty, so there is nothing to do.");
	}
	Out = MoveTemp(Parsed);
	return FString();
}

FString Plan(UDataTable* Table, const TArray<FRowOp>& Ops, FPlan& Out)
{
	// Preserve input even if the caller replans from Out.Ops.
	const TArray<FRowOp> RequestedOps = Ops;
	Out = FPlan();
	// FName conversion can terminate the editor for oversized caller input.
	if (!NamesFit(RequestedOps))
	{
		const FString Error = FString::Printf(TEXT("error: row and field names must be shorter than %d characters; nothing was written."), NAME_SIZE);
		Out.Refusals.Add(Error);
		return Error;
	}

	if (Table == nullptr)
	{
		Out.Refusals.Add(TEXT("No data table"));
		return TEXT("error: no data table.");
	}

	const UScriptStruct* Struct = Table->GetRowStruct();
	if (Struct == nullptr)
	{
		Out.Refusals.Add(TEXT("The table has no row struct"));
		return TEXT("error: the table has no row struct; its rows cannot be interpreted. ")
			TEXT("Restore or assign a valid row struct in the editor before retrying; nothing was written.");
	}

	const TMap<FName, uint8*>& Rows = Table->GetRowMap();

	// Per-operation checks first. A refused operation is skipped by the sequence, so every refusal is reported.
	TBitArray<> Skip(false, RequestedOps.Num());
	Out.Ops.Reserve(RequestedOps.Num());
	for (FRowOp Op : RequestedOps)
	{
		const int32 OpIndex = Out.Ops.Num();
		bool bValid = true;
		for (FFieldEdit& Edit : Op.Fields)
		{
			FString ResolvedName;
			if (!ResolveFieldLabel(Struct, Edit.Name, ResolvedName))
			{
				Out.Refusals.Add(FString::Printf(TEXT("field '%s' is unknown or has an ambiguous display label. Use an internal name. Fields: %s"), *Edit.Name, *FieldNames(Struct)));
				bValid = false;
			}
			else Edit.Name = MoveTemp(ResolvedName);
		}
		if (bValid && Op.Op == ERowOp::Set && Op.Fields.IsEmpty())
		{
			Out.Refusals.Add(TEXT("Set operations require at least one field=value pair"));
			bValid = false;
		}
		if (bValid && FName(*Op.RowName).IsNone())
		{
			Out.Refusals.Add(TEXT("Empty/None row names are not writable"));
			bValid = false;
		}
		if (bValid)
		{
			TSet<FName> Fields;
			for (const FFieldEdit& Edit : Op.Fields)
			{
				bool bAlreadyNamed = false;
				Fields.Add(FName(*Edit.Name), &bAlreadyNamed);
				if (bAlreadyNamed)
				{
					Out.Refusals.Add(FString::Printf(TEXT("Duplicate field '%s' in one row operation"), *Edit.Name));
					bValid = false;
				}
			}
		}
		Skip[OpIndex] = !bValid;
		// Persist canonical fields so preview, merging and apply share identity.
		Out.Ops.Add(MoveTemp(Op));
	}

	// A set after a removal adds the row again from the struct defaults.
	TArray<FSequenceRow> Sequence;
	Simulate(Table, Struct, Out.Ops, &Skip, Sequence, Out.Refusals, &Out.Changes);

	// Validate the final text of each kept row on initialized scratch storage, as Apply imports it.
	// A preview must not advertise values the engine cannot import.
	if (Out.Refusals.IsEmpty())
	{
		Out.Finals.Reserve(Sequence.Num());
		for (const FSequenceRow& Row : Sequence)
		{
			FRowFinal Final;
			Final.RowName = Row.Spelling;
			Final.State = EndOf(Row);
			if (!Row.bExists)
			{
				// BY NAME, NEVER A COUNT. `D-45`: a count says how much is gone and a list says what.
				if (Row.bExistedBefore) Out.Removals.Add(Row.Spelling);
				Out.Finals.Add(MoveTemp(Final));
				continue;
			}
			FStructOnScope Scratch(Struct);
			FString ValidationError;
			if (!ImportRow(Struct, Scratch.GetStructMemory(), Table, Row.Text, ValidationError))
			{
				Out.Refusals.Add(FString::Printf(TEXT("invalid row '%s': %s"), *Row.Spelling, *ValidationError));
				continue;
			}
			Final.Text = WholeRowText(Struct, Scratch.GetStructMemory(), Table);
			if (Final.State == ERowFinal::Added)
			{
				Out.Additions.Add(Row.Spelling);
			}
			else if (Final.State == ERowFinal::Changed
				&& Final.Text.Equals(WholeRowText(Struct, Rows.FindChecked(Row.Name), Table), ESearchCase::CaseSensitive))
			{
				Final.State = ERowFinal::Unchanged;
			}
			Out.Finals.Add(MoveTemp(Final));
		}
	}

    // A refused batch has no accepted effects. Keep requests/refusal reasons for
    // diagnostics, but never advertise a subset as an executable preview.
    if (!Out.Refusals.IsEmpty())
    {
        Out.Changes.Reset();
        Out.Additions.Reset();
        Out.Removals.Reset();
        Out.Finals.Reset();
    }
    return FString();
}

FString Apply(UDataTable* Table, const FPlan& Plan, FString& OutReport)
{
	OutReport.Reset();
	if (!NamesFit(Plan.Ops)) return TEXT("error: oversized row or field name; nothing was written.");

    if (!IsInGameThread()) return TurboMCPRefuse(ETurboMCPRefusal::UnsafeScope, TEXT("unchanged: DataTable edits require the game thread"));
	if (Table == nullptr)
	{
		return TEXT("error: no data table.");
	}
	if (!Plan.bAcceptable())
	{
		return TEXT("error: the plan has refusals, so nothing was written.");
	}

	const UScriptStruct* Struct = Table->GetRowStruct();
	if (Struct == nullptr)
	{
		return TEXT("error: the table has no row struct.");
	}

	// *** THE RE-RESOLUTION, AND IT IS `D-45`'S REQUIREMENT RATHER THAN A PRECAUTION. *** Every name in the plan is
	// looked up AGAIN here, against the table as it is NOW. `Plan` and `Apply` are TWO CALLS and the table can
	// change between them - another editor, another tool - SO A PLAN THAT STORED A POINTER OR AN OFFSET WOULD WRITE
	// INTO WHATEVER NOW OCCUPIES THAT POSITION. A NAME CANNOT BE STALE IN THAT WAY.
	//
	// AND IT IS WHY THE INDEX SHIFT IS NOT A PROBLEM HERE: the storage is a `TMap<FName, uint8*>`, which has NO
	// ORDER TO SHIFT, and NOTHING IN THIS FILE CONSULTS A ROW'S POSITION. Removing a row cannot invalidate any
	// other row's identity because identity IS the name.
	// The sequence runs again against the table as it is now. A name cannot go stale, but the row behind it
	// can, and an order that was valid at planning time can be invalid now.
	TArray<FSequenceRow> Sequence;
	TArray<FString> StaleReasons;
	Simulate(Table, Struct, Plan.Ops, nullptr, Sequence, StaleReasons, nullptr);
	if (!StaleReasons.IsEmpty())
	{
		return TurboMCPRefuse(ETurboMCPRefusal::StaleState, TEXT("unchanged: the table changed after planning, so the operations no longer apply in order; nothing was written: ")
			+ FString::Join(StaleReasons, TEXT("; ")));
	}

	const int32 RowsBefore = Table->GetRowMap().Num();

	// ONE TRANSACTION: the removals and the sets, with no early exit, so a failure part-way is REPORTED rather than
	// silently leaving half the request applied.
    // Validate every kept row on initialized scratch memory before any removal or write.
    TMap<FName, TUniquePtr<FStructOnScope>> PreparedRows;
    int32 KeptRows = 0;
    FName OnlyKeptRow;
    for (FSequenceRow& Row : Sequence)
    {
        if (!Row.bExists) continue;
        TUniquePtr<FStructOnScope> Scratch = MakeUnique<FStructOnScope>(Struct);
        FString ValidationError;
        if (!ImportRow(Struct, Scratch->GetStructMemory(), Table, Row.Text, ValidationError))
            return TurboMCPRefuse(ETurboMCPRefusal::InvalidArgument, FString::Printf(TEXT("unchanged: invalid row '%s': %s"), *Row.Spelling, *ValidationError));
        // Compare read-back with the engine's canonical representation, not input spelling.
        Row.Text = WholeRowText(Struct, Scratch->GetStructMemory(), Table);
        for (TPair<FName, FString>& Field : Row.Expected)
            Field.Value = OneFieldText(Struct, Scratch->GetStructMemory(), Field.Key.ToString());
        PreparedRows.Add(Row.Name, MoveTemp(Scratch));
        ++KeptRows;
        OnlyKeptRow = Row.Name;
    }
    // The write must do what the plan listed. A row that appeared, disappeared or changed gives another result.
    bool bAsPlanned = Sequence.Num() == Plan.Finals.Num();
    for (int32 Index = 0; bAsPlanned && Index < Sequence.Num(); ++Index)
    {
        const FRowFinal& Final = Plan.Finals[Index];
        const ERowFinal Planned = Final.State == ERowFinal::Unchanged ? ERowFinal::Changed : Final.State;
        bAsPlanned = EndOf(Sequence[Index]) == Planned
            && (!Sequence[Index].bExists || Sequence[Index].Text.Equals(Final.Text, ESearchCase::CaseSensitive));
    }
    if (!bAsPlanned) return TurboMCPRefuse(ETurboMCPRefusal::StaleState, TEXT("unchanged: the table changed after planning. Preview again; nothing was written."));
    if (!IsInGameThread() || !GEditor || !GEditor->CanTransact() || TurboMCPTransactionGuard::IsForeignTransactionActive() || GEditor->IsPlaySessionInProgress())
        return TurboMCPRefuse(ETurboMCPRefusal::UnsafeScope, TEXT("unchanged: DataTable edit requires an idle editor outside an active transaction"));
    // Retain value evidence, never live row pointers, for failure restoration checks.
    const bool bDirtyBefore = Table->GetOutermost()->IsDirty();
    TMap<FName, FString> RowsBeforeEdit;
    for (const TPair<FName, uint8*>& Pair : Table->GetRowMap())
    {
        if (!Pair.Value) return TurboMCPRefuse(ETurboMCPRefusal::UnsafeScope, TEXT("unchanged: null row storage prevents rollback verification"));
        RowsBeforeEdit.Add(Pair.Key, WholeRowText(Struct, Pair.Value, Table));
    }
    auto RowStateRestored = [&]()
    {
        if (Table->GetRowStruct() != Struct
            || Table->GetOutermost()->IsDirty() != bDirtyBefore
            || Table->GetRowMap().Num() != RowsBeforeEdit.Num()) return false;
        for (const TPair<FName, FString>& Pair : RowsBeforeEdit)
        {
            const uint8* RestoredRow = Table->GetRowMap().FindRef(Pair.Key);
            if (!RestoredRow || WholeRowText(Struct, RestoredRow, Table) != Pair.Value) return false;
        }
        return true;
    };
    TUniquePtr<FScopedTransaction> Transaction = MakeUnique<FScopedTransaction>(TurboMCPTransactionGuard::TransactionContext, NSLOCTEXT("TurboMCP", "DataTableRows", "TurboMCP DataTable rows"), nullptr);
    UTransBuffer* Buffer = Cast<UTransBuffer>(GEditor->Trans);
    // Inside a host undo capture the capture transaction is the outer one, so this one is a level deeper.
    const FGuid OwnedId = Transaction->IsOutstanding() && Buffer && Buffer->ActiveCount == TurboMCPTransactionGuard::OwnedTransactionDepth()
        && !Buffer->UndoBuffer.IsEmpty() ? Buffer->UndoBuffer.Last()->GetId() : FGuid();
    if (!OwnedId.IsValid())
        return TurboMCPRefuse(ETurboMCPRefusal::UnsafeScope, TEXT("unchanged: DataTable edit could not acquire an owned undo record"));
    auto RollbackRows = [&]()
    {
        // Finalize this scope exactly once. Never adopt another edit's record.
        Transaction.Reset();
        const int32 Index = Buffer->GetQueueLength() - Buffer->GetUndoCount() - 1;
        const FTransaction* Record = Index >= 0 ? Buffer->GetTransaction(Index) : nullptr;
        return Buffer->ActiveCount == 0 && Record && Record->GetId() == OwnedId
            && GEditor->UndoTransaction(false);
    };
	Table->Modify();

	// Each kept row is written once, in place when it exists. Each row that existed and ends absent is removed once.
	TArray<FString> Failures;
	int32 Removed = 0;
	for (const FSequenceRow& Row : Sequence)
	{
		if (Row.bExists || !Row.bExistedBefore) continue;
		if (FDataTableEditorUtils::RemoveRow(Table, Row.Name)
            && !Table->GetRowMap().Contains(Row.Name))
		{
			++Removed;
		}
        else
        {
            Failures.Add(FString::Printf(TEXT("row '%s' could not be removed"), *Row.Spelling));
            break;
        }
	}

	// A composite table rebuilds its rows only when a parent table broadcasts a change. The row
	// editor sends this pre/post pair around a value write, so a direct struct copy must send it too.
	const bool bNotifyRowData = KeptRows > 0;
	if (bNotifyRowData)
	{
		FDataTableEditorUtils::BroadcastPreChange(Table, FDataTableEditorUtils::EDataTableChangeInfo::RowData);
	}

	// Stop at the first mutation failure; the common failure path undoes this batch.
	int32 Written = 0;
	for (const FSequenceRow& Kept : Sequence)
	{
        if (!Kept.bExists) continue;
        const FName RowKey = Kept.Name;
		if (!Failures.IsEmpty()) break;
		if (Table->GetRowStruct() != Struct)
		{
			Failures.Add(TEXT("row struct changed during editor callbacks; remaining writes stopped"));
			break;
		}
		uint8* Row = Table->GetRowMap().FindRef(RowKey);
		if (Row == nullptr)
		{
			// `AddRow` initialises the new row from the struct's OWN defaults, which is what the engine's editor
			// does, so an unmentioned field of a NEW row gets its default rather than an indeterminate value.
			FDataTableEditorUtils::AddRow(Table, RowKey);
            // Editor callbacks may replace row storage; never retain their returned pointer.
            Row = Table->GetRowMap().FindRef(RowKey);
		}
		if (Row == nullptr)
		{
			Failures.Add(FString::Printf(TEXT("the engine refused to add the row '%s'"), *RowKey.ToString()));
			break;
		}

        if (Table->GetRowStruct() != Struct)
        {
            Failures.Add(TEXT("row struct changed during editor callbacks; remaining writes stopped"));
            break;
        }
        // Import once, before mutation. Copy from initialized, validated storage
        // using reflected assignment (never memcpy for strings/arrays/objects).
        const TUniquePtr<FStructOnScope>* Prepared = PreparedRows.Find(RowKey);
        if (!Prepared || !Prepared->IsValid())
        {
            Failures.Add(TEXT("prepared row data missing; remaining writes stopped"));
            break;
        }
        Struct->CopyScriptStruct(Row, (*Prepared)->GetStructMemory());
		++Written;
	}

	if (bNotifyRowData)
	{
		// One named row keeps the per-row callback narrow. Several rows use one table-wide call,
		// so the composite rebuild count does not grow with the row count.
		Table->HandleDataTableChanged(KeptRows == 1 ? OnlyKeptRow : NAME_None);
		FDataTableEditorUtils::BroadcastPostChange(Table, FDataTableEditorUtils::EDataTableChangeInfo::RowData);
	}

	Table->MarkPackageDirty();

	// AND THE READ BACK, THROUGH THE TABLE rather than through this function's own variables, so the report is a
	// MEASUREMENT OF THE RESULT rather than a restatement of the request. The spec asks for exactly this: *"then
	// re-reads the row names and each changed value back from the table."*
	FString ReadBack;
	TArray<FString> VerificationFailures;
	for (const FSequenceRow& Final : Sequence)
	{
		if (!Final.bExists)
		{
			if (Table->GetRowMap().Contains(Final.Name))
				VerificationFailures.Add(FString::Printf(TEXT("row '%s' is present after edits, but the request leaves no such row"), *Final.Spelling));
			continue;
		}
        if (Table->GetRowStruct() != Struct)
        {
            VerificationFailures.Add(TEXT("row struct changed; read-back stopped"));
            break;
        }
		const uint8* Row = Table->GetRowMap().FindRef(Final.Name);
		const FString Actual = Row != nullptr ? WholeRowText(Struct, Row, Table) : FString();
		ReadBack += FString::Printf(TEXT("\n  %s = %s"), *Final.Spelling,
			Row != nullptr ? *Actual : TEXT("MISSING AFTER WRITE"));

		for (const TPair<FName, FString>& Expected : Final.Expected)
		{
			if (Row == nullptr)
			{
				VerificationFailures.Add(FString::Printf(
					TEXT("row '%s', field '%s' is missing after the write (requested %s)"),
					*Final.Spelling, *Expected.Key.ToString(), *Expected.Value));
				continue;
			}

			const FString ActualField = OneFieldText(Struct, Row, Expected.Key.ToString());
			if (!ActualField.Equals(Expected.Value, ESearchCase::CaseSensitive))
			{
				VerificationFailures.Add(FString::Printf(
					TEXT("row '%s', field '%s' differs after the write (requested %s, read back %s)"),
					*Final.Spelling, *Expected.Key.ToString(), *Expected.Value, *ActualField));
			}
		}
	}

	OutReport = FString::Printf(
		TEXT("written: %d row(s) set, %d removed; the table had %d row(s) and now has %d")
		TEXT("\nread back from the table:%s"),
		Written, Removed, RowsBefore, Table->GetRowMap().Num(), *ReadBack);

	// *** AND THE FAILURE, REPORTED WITH THE COUNTS RATHER THAN INSTEAD OF THEM. *** A refusal that says only
	// "the engine refused to add the row 'X'" leaves the caller unable to tell a request that did NOTHING from
	// one that applied nine rows and failed on the tenth. The counts and the before/after row count are the
	// difference, and the package is dirty either way.
	Failures.Append(VerificationFailures);
	if (Failures.Num() > 0)
	{
        const bool bUndone = RollbackRows();
        if (!bUndone) TurboMCPTransactionGuard::NoteHostUndo();
        const bool bRestored = bUndone && RowStateRestored();
        OutReport = bRestored
            ? TEXT("rollback=row_state_verified; row names, exported values, row struct and package dirty state match the baseline; external callback effects are not verified; save=not_requested")
            : (bUndone
                ? TEXT("rollback=undo_applied; restoration=not_verified; partial changes may remain; inspect before retrying")
                : TEXT("rollback=failed; partial changes may remain; inspect before retrying"));
        return FString::Printf(TEXT("%s: %s"), bRestored ? TEXT("unchanged") : TEXT("partial"),
            *FString::Join(Failures, TEXT("; ")));
	}

	TArray<FName> TouchedRows;
	TouchedRows.Reserve(Sequence.Num());
	for (const FSequenceRow& Row : Sequence) TouchedRows.Add(Row.Name);
	OutReport += CompositeReport(Table, TouchedRows);

	return FString();
}

} // namespace FTurboMCPDataTableRows
