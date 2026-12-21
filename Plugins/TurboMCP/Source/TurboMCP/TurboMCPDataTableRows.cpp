// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPDataTableRows.h"
#include "TurboMCPTransactionGuard.h"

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

	/** True when the struct declares this field. */
	bool StructHasField(const UScriptStruct* Struct, const FString& Name)
	{
		for (TFieldIterator<FProperty> It(Struct); It; ++It)
		{
			if (SameField(It->GetName(), Name))
			{
				return true;
			}
		}
		return false;
	}

	/** The struct's own spelling of a field the caller may have spelled any way. */
	FString CanonicalField(const UScriptStruct* Struct, const FString& Name)
	{
		for (TFieldIterator<FProperty> It(Struct); It; ++It)
		{
			if (SameField(It->GetName(), Name))
			{
				return It->GetName();
			}
		}
		return Name;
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

	// ROWS THIS CALL WOULD ITSELF ADD, so an op later in the same call may address one. THIS IS THE ONLY WAY A NAME
	// THAT IS NOT IN THE TABLE YET CAN BE LEGITIMATE, and keeping it as a SET OF NAMES rather than as a growing
	// table is what keeps the plan from depending on writes that have not happened.
	TSet<FName> PlannedAdditions;
	TMap<FName, ERowOp> SeenOperations;
    TMap<FName, TMap<FName, FString>> PlannedFieldValues;

	for (FRowOp Op : RequestedOps)
	{
		bool bFieldsResolved = true;
		for (FFieldEdit& Edit : Op.Fields)
		{
			FString ResolvedName;
			if (!ResolveFieldLabel(Struct, Edit.Name, ResolvedName))
			{
				Out.Refusals.Add(FString::Printf(TEXT("field '%s' is unknown or has an ambiguous display label. Use an internal name. Fields: %s"), *Edit.Name, *FieldNames(Struct)));
				bFieldsResolved = false;
			}
			else Edit.Name = MoveTemp(ResolvedName);
		}
		// Persist canonical fields so preview, merging and apply share identity.
		Out.Ops.Add(Op);
		if (!bFieldsResolved) continue;
		if (Op.Op == ERowOp::Set && Op.Fields.IsEmpty())
		{
			Out.Refusals.Add(TEXT("Set operations require at least one field=value pair"));
			continue;
		}

		const FName RowName(*Op.RowName);
        if (RowName.IsNone())
        {
            Out.Refusals.Add(TEXT("Empty/None row names are not writable"));
            continue;
        }
        if (const ERowOp* Previous = SeenOperations.Find(RowName))
        {
            if (*Previous != Op.Op || Op.Op == ERowOp::Remove)
            {
                Out.Refusals.Add(FString::Printf(TEXT("Conflicting/repeated removal for row '%s'; split the operations"), *Op.RowName));
                continue;
            }
        }
        SeenOperations.Add(RowName, Op.Op);
        TSet<FName> Fields;
        for (const FFieldEdit& Edit : Op.Fields)
        {
            const FName Field(*CanonicalField(Struct, Edit.Name));
            if (Fields.Contains(Field)) Out.Refusals.Add(FString::Printf(TEXT("Duplicate field '%s' in one row operation"), *Edit.Name));
            Fields.Add(Field);
        }
		const bool bExistsNow = Rows.Contains(RowName);
		const bool bSetEarlier = PlannedAdditions.Contains(FName(*Op.RowName));
		const bool bWillExist = bExistsNow || bSetEarlier;

		if (Op.Op == ERowOp::Remove)
		{
			if (!bWillExist)
			{
				Out.Refusals.Add(FString::Printf(
					TEXT("'%s' removes the row '%s', which the table does not have and this call does not add. ")
					TEXT("Its rows are: %s"),
					*Op.Source, *Op.RowName, *RowNames(Rows)));
				continue;
			}
			// BY NAME, NEVER A COUNT. `D-45`: a count says how much is gone and a list says what.
			Out.Removals.AddUnique(Op.RowName);
			continue;
		}

		// A FIELD THE STRUCT DOES NOT DECLARE IS REFUSED WITH THE REAL FIELD NAMES, which the spec requires.
		for (const FFieldEdit& Edit : Op.Fields)
		{
			if (!StructHasField(Struct, Edit.Name))
			{
				Out.Refusals.Add(FString::Printf(
					TEXT("'%s' names the field '%s', which the row struct does not declare. Its fields are: %s"),
					*Op.Source, *Edit.Name, *FieldNames(Struct)));
			}
		}

		for (const FFieldEdit& Edit : Op.Fields)
		{
			FFieldChange Change;
			Change.RowName = Op.RowName;
			Change.Field = CanonicalField(Struct, Edit.Name);
			Change.NewText = Edit.Text;

            const TMap<FName, FString>* EarlierFields = PlannedFieldValues.Find(RowName);
            const FString* EarlierValue = EarlierFields ? EarlierFields->Find(FName(*Change.Field)) : nullptr;
            if (EarlierValue)
            {
                Change.OldText = *EarlierValue;
                Change.bUnchanged = Change.OldText.Equals(Edit.Text, ESearchCase::CaseSensitive);
            }
            else if (bExistsNow)
            {
                const uint8* Row = Rows.FindChecked(RowName);
				Change.OldText = OneFieldText(Struct, Row, Edit.Name);
				// A SET THAT CHANGES NOTHING IS REPORTED AND FLAGGED rather than hidden, because a caller who
				// asked for it should be able to see that the table already agreed.
				Change.bUnchanged = Change.OldText.Equals(Edit.Text, ESearchCase::CaseSensitive);
			}
			else if (bSetEarlier)
			{
				Change.OldText = TEXT("(set earlier in this call)");
			}
			else
			{
				Change.OldText = TEXT("(new row)");
				Out.Additions.AddUnique(Op.RowName);
			}

            PlannedFieldValues.FindOrAdd(RowName).Add(FName(*Change.Field), Edit.Text);
			Out.Changes.Add(MoveTemp(Change));
		}

		PlannedAdditions.Add(FName(*Op.RowName));
	}

    // Validate the same merged row text Apply will import, on initialized scratch
    // storage only. A preview must not advertise values the engine cannot import.
    if (Out.Refusals.IsEmpty())
    {
        TMap<FName, FString> PreviewRows;
        for (const FRowOp& Op : Out.Ops)
        {
            if (Op.Op != ERowOp::Set) continue;
            const FName PreviewName(*Op.RowName);
            const FString Base = PreviewRows.Contains(PreviewName)
                ? PreviewRows.FindChecked(PreviewName)
                : (Rows.Contains(PreviewName)
                    ? WholeRowText(Struct, Rows.FindChecked(PreviewName), Table)
                    : DefaultRowText(Struct));
            FString Merged;
            MergeIntoExport(Base, Op.Fields, Merged);
            PreviewRows.Add(PreviewName, MoveTemp(Merged));
        }
        TArray<FName> PreviewNames;
        PreviewRows.GetKeys(PreviewNames);
        PreviewNames.Sort([](const FName& A, const FName& B) { return A.ToString() < B.ToString(); });
        for (const FName& PreviewName : PreviewNames)
        {
            FStructOnScope Scratch(Struct);
            FString ValidationError;
            if (!ImportRow(Struct, Scratch.GetStructMemory(), Table, PreviewRows.FindChecked(PreviewName), ValidationError))
                Out.Refusals.Add(FString::Printf(TEXT("invalid row '%s': %s"), *PreviewName.ToString(), *ValidationError));
        }
    }

    // A refused batch has no accepted effects. Keep requests/refusal reasons for
    // diagnostics, but never advertise a subset as an executable preview.
    if (!Out.Refusals.IsEmpty())
    {
        Out.Changes.Reset();
        Out.Additions.Reset();
        Out.Removals.Reset();
    }
    return FString();
}

FString Apply(UDataTable* Table, const FPlan& Plan, FString& OutReport)
{
	OutReport.Reset();
	if (!NamesFit(Plan.Ops)) return TEXT("error: oversized row or field name; nothing was written.");
	for (const FString& Name : Plan.Removals)
	{
		if (Name.Len() >= NAME_SIZE) return TEXT("error: oversized removal name; nothing was written.");
	}

    if (!IsInGameThread()) return TEXT("unchanged: DataTable edits require the game thread");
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
	TMap<FName, FString> FinalText;
	// The final requested text for every field that this call sets. A row can occur more than once;
	// just as FinalText keeps its final whole-row import, this map keeps the last requested value per field.
	TMap<FName, TMap<FName, FString>> ExpectedFields;
	TArray<FString> Order;

	for (const FRowOp& Op : Plan.Ops)
	{
		if (Op.Op != ERowOp::Set)
		{
			continue;
		}

		const FName RowName(*Op.RowName);
		if (!Order.ContainsByPredicate([&RowName](const FString& Existing) { return FName(*Existing) == RowName; }))
		{
			Order.Add(Op.RowName);
		}

		// EVERY SET IS FOLDED INTO ONE FINAL TEXT PER ROW, because a row named twice in one call must end with the
		// LAST value rather than with whichever write happened to run last.
		const FString Base = FinalText.Contains(RowName)
			? FinalText.FindChecked(RowName)
			: (Table->GetRowMap().Contains(RowName)
				? WholeRowText(Struct, Table->GetRowMap().FindChecked(RowName), Table)
				: DefaultRowText(Struct));

		FString Merged;
		MergeIntoExport(Base, Op.Fields, Merged);
		FinalText.Add(RowName, Merged);

		TMap<FName, FString>& ExpectedForRow = ExpectedFields.FindOrAdd(RowName);
		for (const FFieldEdit& Edit : Op.Fields)
		{
			// Use the struct's spelling in the result, while FName makes the caller's case-insensitive
			// field spelling refer to the same expected value.
			ExpectedForRow.Add(FName(*CanonicalField(Struct, Edit.Name)), Edit.Text);
		}
	}

	const int32 RowsBefore = Table->GetRowMap().Num();

	// ONE TRANSACTION: the removals and the sets, with no early exit, so a failure part-way is REPORTED rather than
	// silently leaving half the request applied.
    // Validate every full row on initialized scratch memory before any removal or write.
    TMap<FName, TUniquePtr<FStructOnScope>> PreparedRows;
    for (const TPair<FName, FString>& Pair : FinalText)
    {
        TUniquePtr<FStructOnScope> Scratch = MakeUnique<FStructOnScope>(Struct);
        FString ValidationError;
        if (!ImportRow(Struct, Scratch->GetStructMemory(), Table, Pair.Value, ValidationError))
            return FString::Printf(TEXT("unchanged: invalid row '%s': %s"), *Pair.Key.ToString(), *ValidationError);
        // Compare read-back with the engine's canonical representation, not input spelling.
        if (TMap<FName, FString>* Fields = ExpectedFields.Find(Pair.Key))
            for (TPair<FName, FString>& Field : *Fields)
                Field.Value = OneFieldText(Struct, Scratch->GetStructMemory(), Field.Key.ToString());
        PreparedRows.Add(Pair.Key, MoveTemp(Scratch));
    }
    if (!IsInGameThread() || !GEditor || !GEditor->CanTransact() || TurboMCPTransactionGuard::IsForeignTransactionActive() || GEditor->IsPlaySessionInProgress())
        return TEXT("unchanged: DataTable edit requires an idle editor outside an active transaction");
    // Retain value evidence, never live row pointers, for failure restoration checks.
    const bool bDirtyBefore = Table->GetOutermost()->IsDirty();
    TMap<FName, FString> RowsBeforeEdit;
    for (const TPair<FName, uint8*>& Pair : Table->GetRowMap())
    {
        if (!Pair.Value) return TEXT("unchanged: null row storage prevents rollback verification");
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
        return TEXT("unchanged: DataTable edit could not acquire an owned undo record");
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

	TArray<FString> Failures;
	int32 Removed = 0;
	for (const FString& Name : Plan.Removals)
	{
		if (FDataTableEditorUtils::RemoveRow(Table, FName(*Name))
            && !Table->GetRowMap().Contains(FName(*Name)))
		{
			++Removed;
		}
        else
        {
            Failures.Add(FString::Printf(TEXT("row '%s' could not be removed"), *Name));
            break;
        }
	}

	// A composite table rebuilds its rows only when a parent table broadcasts a change. The row
	// editor sends this pre/post pair around a value write, so a direct struct copy must send it too.
	const bool bNotifyRowData = !Order.IsEmpty();
	if (bNotifyRowData)
	{
		FDataTableEditorUtils::BroadcastPreChange(Table, FDataTableEditorUtils::EDataTableChangeInfo::RowData);
	}

	// Stop at the first mutation failure; the common failure path undoes this batch.
	int32 Written = 0;
	for (const FString& OrderedName : Order)
	{
        const FName RowKey(*OrderedName);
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
		Table->HandleDataTableChanged(Order.Num() == 1 ? FName(*Order[0]) : NAME_None);
		FDataTableEditorUtils::BroadcastPostChange(Table, FDataTableEditorUtils::EDataTableChangeInfo::RowData);
	}

	Table->MarkPackageDirty();

	// AND THE READ BACK, THROUGH THE TABLE rather than through this function's own variables, so the report is a
	// MEASUREMENT OF THE RESULT rather than a restatement of the request. The spec asks for exactly this: *"then
	// re-reads the row names and each changed value back from the table."*
	FString ReadBack;
	TArray<FString> VerificationFailures;
	for (const FString& Name : Plan.Removals)
		if (Table->GetRowMap().Contains(FName(*Name)))
			VerificationFailures.Add(FString::Printf(TEXT("removed row '%s' is still present after edits"), *Name));
	for (const FString& Name : Order)
	{
        if (Table->GetRowStruct() != Struct)
        {
            VerificationFailures.Add(TEXT("row struct changed; read-back stopped"));
            break;
        }
		const FName RowName(*Name);
		const uint8* Row = Table->GetRowMap().FindRef(RowName);
		ReadBack += FString::Printf(TEXT("\n  %s = %s"), *Name,
			Row != nullptr ? *WholeRowText(Struct, Row, Table) : TEXT("MISSING AFTER WRITE"));

		const TMap<FName, FString>* ExpectedForRow = ExpectedFields.Find(RowName);
		if (ExpectedForRow == nullptr)
		{
			continue;
		}
		for (const TPair<FName, FString>& Expected : *ExpectedForRow)
		{
			if (Row == nullptr)
			{
				VerificationFailures.Add(FString::Printf(
					TEXT("row '%s', field '%s' is missing after the write (requested %s)"),
					*Name, *Expected.Key.ToString(), *Expected.Value));
				continue;
			}

			const FString Actual = OneFieldText(Struct, Row, Expected.Key.ToString());
			if (!Actual.Equals(Expected.Value, ESearchCase::CaseSensitive))
			{
				VerificationFailures.Add(FString::Printf(
					TEXT("row '%s', field '%s' differs after the write (requested %s, read back %s)"),
					*Name, *Expected.Key.ToString(), *Expected.Value, *Actual));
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
	TouchedRows.Reserve(Order.Num() + Plan.Removals.Num());
	for (const FString& Name : Order) TouchedRows.Add(FName(*Name));
	for (const FString& Name : Plan.Removals) TouchedRows.AddUnique(FName(*Name));
	OutReport += CompositeReport(Table, TouchedRows);

	return FString();
}

} // namespace FTurboMCPDataTableRows
