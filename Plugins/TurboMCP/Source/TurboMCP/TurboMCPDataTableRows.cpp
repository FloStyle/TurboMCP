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
#include "UObject/Class.h"
#include "UObject/NameTypes.h"
#include "UObject/Package.h"
#include "UObject/UObjectHash.h"
#include "UObject/UnrealType.h"
#include "TurboMCPAssetResolver.h"
#include "TurboMCPDataAssetValues.h"
#include "TurboMCPNameLength.h"

namespace FTurboMCPDataTableRows
{
struct FSequenceRow
{
	FName Name;
	/** The spelling of the first operation that named the row. */
	FString Spelling;
	bool bExistedBefore = false;
	bool bExists = false;
	/** True when a removal ran on the row, so its values from before the call are gone. */
	bool bRemoved = false;
	/** Set at apply time: true when the row is new or its final values differ from the table. */
	bool bWrites = false;
	/** The complete row values after the operations so far. Null until a set names the row, and after a removal. */
	TUniquePtr<FStructOnScope> Values;
	/** The table row that `Values` starts from, with its export text. Null for a row that starts from the struct defaults. */
	TUniquePtr<FStructOnScope> Base;
	FString BaseText;
	/** The export text of `Values`. */
	FString Text;
	/** The fields that a set named since the row was last added. */
	TArray<const FProperty*> Named;
};

namespace
{
	/** The engine's own port flags for a copy, which is what the data table editor's paste path uses. */
	constexpr int32 CopyFlags = PPF_Copy;

	bool NamesFit(const TArray<FRowOp>& Ops)
	{
		for (const FRowOp& Op : Ops)
		{
			if (!TurboMCPNameLength::Fits(Op.RowName)) return false;
			for (const FFieldEdit& Edit : Op.Fields)
			{
				if (!TurboMCPNameLength::Fits(Edit.Name)) return false;
			}
		}
		return true;
	}


	/**
	 * SPLIT `(A=1,B=(C=2))` INTO ITS TOP-LEVEL `A=1` AND `B=(C=2)` PAIRS.
	 *
	 * A NESTED STRUCT'S VALUE CONTAINS COMMAS AND ITS OWN PARENTHESES, so a plain split on a comma would cut a
	 * struct field in half and the import would then fail on text this function had corrupted. Depth is tracked and
	 * only depth-1 commas separate fields. **THE NESTED CASE IS THE EXPECTED CASE RATHER THAN AN EDGE CASE, because
	 * `Spec/06_ACCEPTANCE.md` gives TA-14 four fields and says ONE OF THEM IS A STRUCT TYPE.**
	 */
	bool SplitTopLevel(const FString& Body, TArray<FString>& Out)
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
					if (Depth == 0) { Out.Reset(); return false; }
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

		if (bInQuotes || Depth != 0) { Out.Reset(); return false; }
		if (!Current.IsEmpty())
		{
			Out.Add(Current);
		}
		return true;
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

	/** The engine's text for one field value. */
	FString FieldText(const FProperty* Property, const void* Value)
	{
		FString Text;
		Property->ExportTextItem_Direct(Text, Value, nullptr, nullptr, CopyFlags);
		return Text;
	}

	/**
	 * The engine's text for the whole row. The row is also its own default, as in the copy command of the
	 * data table editor. A null default makes the engine omit each field that is equal to zero.
	 * The text is evidence for a report and for a comparison. It rounds numbers, so no row value comes from it.
	 */
	FString WholeRowText(const UScriptStruct* Struct, const uint8* Row, UObject* Owner)
	{
		FString Text;
		Struct->ExportText(Text, Row, Row, Owner, CopyFlags, nullptr);
		return Text;
	}

	/** True when both rows are equal. The text comparison finds a change of letter case, which the engine comparison ignores. */
	bool SameRow(const UScriptStruct* Struct, const uint8* A, const FString& TextA, const uint8* B, const FString& TextB)
	{
		if (!Struct->CompareScriptStruct(A, B, PPF_None)) return false;
		if (TextA.Equals(TextB, ESearchCase::CaseSensitive)) return true;
		for (TFieldIterator<FProperty> It(Struct); It; ++It)
			for (int32 Index = 0; Index < It->ArrayDim; ++Index)
				if (!TurboMCPDataAssetValues::SameValue(*It, It->ContainerPtrToValuePtr<void>(A, Index), It->ContainerPtrToValuePtr<void>(B, Index))) return false;
		return true;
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

	/** True when the table still has what the plan of this row started from. */
	bool IsCurrent(const UDataTable* Table, const UScriptStruct* Struct, const FSequenceRow& Row)
	{
		const uint8* Current = Table->GetRowMap().FindRef(Row.Name);
		if ((Current != nullptr) != Row.bExistedBefore) return false;
		if (Row.Values && Row.Values->GetStruct() != Struct) return false;
		if (!Row.Base) return true;
		const uint8* Base = Row.Base->GetStructMemory();
		// The text finds a change of letter case or of a text key. The comparison finds a change that the text rounds.
		// A row with a NaN is not equal to itself, so only its text decides.
		return WholeRowText(Struct, Current, const_cast<UDataTable*>(Table)).Equals(Row.BaseText, ESearchCase::CaseSensitive)
			&& (Struct->CompareScriptStruct(Current, Base, PPF_None) || !Struct->CompareScriptStruct(Base, Base, PPF_None));
	}

	/** How the row ends. A kept row without a removal gives `Changed`, even when its text is the same. */
	ERowFinal EndOf(const FSequenceRow& Row)
	{
		if (!Row.bExists) return Row.bExistedBefore ? ERowFinal::Removed : ERowFinal::Absent;
		if (!Row.bExistedBefore) return ERowFinal::Added;
		return Row.bRemoved ? ERowFinal::Replaced : ERowFinal::Changed;
	}

	/**
	 * Runs the operations in order on copies of the rows. Writes nothing to the table. The field names must be internal
	 * names. `Skip` marks refused operations.
	 */
	void Simulate(UDataTable* Table, const UScriptStruct* Struct, const TArray<FRowOp>& Ops, const TBitArray<>& Skip,
		TArray<FSequenceRow>& OutRows, TArray<FString>& OutRefusals, TArray<FFieldChange>& OutChanges, TArray<FString>& OutNotes)
	{
		const TMap<FName, uint8*>& Rows = Table->GetRowMap();
		OutRows.Reset();
		TMap<FName, int32> SlotByName;
		SlotByName.Reserve(Ops.Num());
		// After one refused operation the state of its row is unknown, so a later refusal can be false.
		TSet<FName> UnknownRows;

		for (int32 OpIndex = 0; OpIndex < Ops.Num(); ++OpIndex)
		{
			const FRowOp& Op = Ops[OpIndex];
			const FName Name(*Op.RowName);
			if (Skip[OpIndex])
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
				Row.Values.Reset();
				Row.Base.Reset();
				Row.Named.Reset();
				continue;
			}

			const bool bAdds = !Row.bExists;
			// Only a row that existed before the call and was never removed still holds its old values.
			const bool bOriginal = Row.bExists && Row.bExistedBefore && !Row.bRemoved;
			if (!Row.Values)
			{
				// A new row starts from the struct defaults. An existing row starts from its current values, copied with
				// the struct's own assignment, so each field that no set names keeps its exact value.
				Row.Values = MakeUnique<FStructOnScope>(Struct);
				if (!bAdds)
				{
					const uint8* Current = Rows.FindChecked(Name);
					Struct->CopyScriptStruct(Row.Values->GetStructMemory(), Current);
					Row.Base = MakeUnique<FStructOnScope>(Struct);
					Struct->CopyScriptStruct(Row.Base->GetStructMemory(), Current);
					Row.BaseText = WholeRowText(Struct, Current, Table);
				}
			}
			Row.bExists = true;

			for (const FFieldEdit& Edit : Op.Fields)
			{
				const FProperty* Property = FindFProperty<FProperty>(Struct, FName(*Edit.Name));
				void* Value = Property->ContainerPtrToValuePtr<void>(Row.Values->GetStructMemory());
				const bool bNamedBefore = Row.Named.Contains(Property);
				const TurboMCPDataAssetValues::FValue Before(Property, Value);
				FString Error;
				if (!TurboMCPDataAssetValues::ImportValue(Property, Edit.Text, Value, Table, Error, CopyFlags | PPF_Delimited, &OutNotes))
				{
					OutRefusals.Add(FString::Printf(TEXT("invalid row '%s': %s"), *Op.RowName, *Error));
					UnknownRows.Add(Name);
					continue;
				}
				Row.Named.AddUnique(Property);
				FFieldChange& Change = OutChanges.AddDefaulted_GetRef();
				Change.RowName = Op.RowName;
				Change.Field = Edit.Name;
				Change.NewText = Edit.Text;
				if (bNamedBefore || bOriginal)
				{
					Change.OldText = FieldText(Property, Before.Get());
					// Keep an unchanged set in the list with a flag, so that the caller sees that the table already had the value.
					Change.bUnchanged = TurboMCPDataAssetValues::SameValue(Property, Before.Get(), Value);
				}
				else Change.OldText = bAdds ? TEXT("(new row)") : TEXT("(struct default)");
			}
		}

		// The undo cannot restore the letter case of a name, so a row that stays keeps its spelling.
		for (FSequenceRow& Row : OutRows)
		{
			if (!Row.bExists || !Row.bExistedBefore || Row.bRemoved || !Row.Values) continue;
			const uint8* Current = Rows.FindChecked(Row.Name);
			for (const FProperty* Property : Row.Named)
			{
				const void* Old = Property->ContainerPtrToValuePtr<void>(Current);
				void* New = Property->ContainerPtrToValuePtr<void>(Row.Values->GetStructMemory());
				const FString CaseNote = TurboMCPDataAssetValues::LetterCaseNote(Property, Old, New);
				if (CaseNote.IsEmpty()) continue;
				Property->CopyCompleteValue(New, Old);
				OutNotes.Add(FString::Printf(TEXT("row '%s', field '%s' keeps its value. %s"), *Row.Spelling, *Property->GetName(), *CaseNote));
			}
		}
	}

	/** The refusal of a row edit in a composite table. It names the table that supplies each requested row. */
	FString CompositeRefusal(const UDataTable* Table, const TArray<FRowOp>& Ops)
	{
		FString Out = FString::Printf(TEXT("error: %s is a composite data table, which does not support row edits. The engine copies its rows from its ")
			TEXT("parent tables again at each load, and a change here is lost. Edit the row in its parent table. Nothing was written.%s\nrequested rows:"),
			*Table->GetPathName(), *DescribeParentTables(Table));
		TSet<FName> Listed;
		for (const FRowOp& Op : Ops)
		{
			const FName RowName(*Op.RowName);
			if (Listed.Contains(RowName)) continue;
			if (Listed.Num() >= MaxCompositeLines)
			{
				Out += TEXT("\n  (more requested rows not shown)");
				break;
			}
			Listed.Add(RowName);
			const UDataTable* Source = FindRowSource(Table, RowName);
			Out += FString::Printf(TEXT("\n  %s: %s"), *Op.RowName, Source != nullptr ? *Source->GetPathName() : TEXT("no parent table has this row"));
		}
		return Out;
	}
}

const UDataTable* FindRowSource(const UDataTable* Table, FName RowName)
{
	// The engine builds no rows for a composite table that depends on itself, so the limit only stops a loop.
	for (int32 Depth = 0; Table != nullptr && Depth < 64; ++Depth)
	{
		const UCompositeDataTable* Composite = Cast<UCompositeDataTable>(Table);
		if (Composite == nullptr) return Table->GetRowMap().Contains(RowName) ? Table : nullptr;
		// The last parent with the row and the same row struct supplies it, as in UCompositeDataTable::UpdateCachedRowMap.
		Table = nullptr;
		const TArray<UDataTable*>& Parents = Composite->GetParentTables();
		for (int32 Index = Parents.Num() - 1; Index >= 0 && Table == nullptr; --Index)
		{
			const UDataTable* Parent = Parents[Index];
			if (Parent != nullptr && Parent->GetRowStruct() == Composite->GetRowStruct() && Parent->GetRowMap().Contains(RowName)) Table = Parent;
		}
	}
	return nullptr;
}

FString DescribeParentTables(const UDataTable* Table)
{
	const UCompositeDataTable* Composite = Cast<UCompositeDataTable>(Table);
	if (Composite == nullptr) return FString();
	const TArray<UDataTable*>& Parents = Composite->GetParentTables();
	FString Out = FString::Printf(TEXT("\nparent tables: %d; when two tables have the same row, the later table supplies it"), Parents.Num());
	for (int32 Index = 0; Index < Parents.Num(); ++Index)
	{
		if (Index >= MaxCompositeLines)
		{
			Out += FString::Printf(TEXT("\n  (%d more parent table(s) not shown)"), Parents.Num() - MaxCompositeLines);
			break;
		}
		const UDataTable* Parent = Parents[Index];
		if (Parent == nullptr) Out += TEXT("\n  (missing table)");
		else Out += TEXT("\n  ") + Parent->GetPathName() + (Parent->IsA<UCompositeDataTable>() ? TEXT(" (also a composite table)") : TEXT(""));
	}
	return Out;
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
		if (!SplitTopLevel(Body, Pairs))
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
		const FString Error = TEXT("error: a row or field name is too long: ") + TurboMCPNameLength::Limit() + TEXT("; nothing was written.");
		Out.Refusals.Add(Error);
		return Error;
	}

	if (Table == nullptr)
	{
		Out.Refusals.Add(TEXT("No data table"));
		return TEXT("error: no data table.");
	}
	if (Table->IsA<UCompositeDataTable>())
	{
		Out.Refusals.Add(CompositeRefusal(Table, RequestedOps));
		return TurboMCPRefuse(ETurboMCPRefusal::UnsupportedKind, Out.Refusals[0]);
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
			else
			{
				Edit.Name = MoveTemp(ResolvedName);
				// The engine never imports these fields from text, and a save drops their value.
				if (FindFProperty<FProperty>(Struct, FName(*Edit.Name))->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated))
				{
					Out.Refusals.Add(FString::Printf(TEXT("field '%s' is not writable: it is transient or deprecated, so a table does not save its value"), *Edit.Name));
					bValid = false;
				}
			}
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
	Out.Sequence = MakeShared<TArray<FSequenceRow>>();
	Simulate(Table, Struct, Out.Ops, Skip, *Out.Sequence, Out.Refusals, Out.Changes, Out.Notes);

	if (Out.Refusals.IsEmpty())
	{
		Out.Finals.Reserve(Out.Sequence->Num());
		for (FSequenceRow& Row : *Out.Sequence)
		{
			FRowFinal Final;
			Final.RowName = Row.Spelling;
			Final.State = EndOf(Row);
			if (!Row.bExists)
			{
				// List each removed row by name, because a count does not show which data is lost.
				if (Row.bExistedBefore) Out.Removals.Add(Row.Spelling);
				Out.Finals.Add(MoveTemp(Final));
				continue;
			}
			const uint8* Values = Row.Values->GetStructMemory();
			Row.Text = WholeRowText(Struct, Values, Table);
			Final.Text = Row.Text;
			if (Final.State == ERowFinal::Added)
			{
				Out.Additions.Add(Row.Spelling);
			}
			else
			{
				const uint8* Current = Rows.FindChecked(Row.Name);
				if (SameRow(Struct, Values, Final.Text, Current, WholeRowText(Struct, Current, Table))) Final.State = ERowFinal::Unchanged;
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
        Out.Sequence.Reset();
        Out.Notes.Reset();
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
	if (!Plan.bAcceptable() || !Plan.Sequence)
	{
		return TEXT("error: the plan has refusals, so nothing was written.");
	}

	const UScriptStruct* Struct = Table->GetRowStruct();
	if (Struct == nullptr)
	{
		return TEXT("error: the table has no row struct.");
	}

	const int32 RowsBefore = Table->GetRowMap().Num();

	// The write must do what the plan listed. The planned values are complete rows, so each row must still be as the plan found it.
	TArray<FSequenceRow>& Sequence = *Plan.Sequence;
	for (const FSequenceRow& Row : Sequence)
		if (!IsCurrent(Table, Struct, Row)) return TurboMCPRefuse(ETurboMCPRefusal::StaleState, TEXT("unchanged: the table changed after planning. Preview again; nothing was written."));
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
    // A row that keeps its values is not written: no undo step, no dirty package and no rebuild of a composite table.
    int32 RowsToWrite = 0;
    int32 RowsToRemove = 0;
    FName OnlyWrittenRow;
    for (FSequenceRow& Row : Sequence)
    {
        if (!Row.bExists)
        {
            RowsToRemove += Row.bExistedBefore ? 1 : 0;
            continue;
        }
        const FString* Before = RowsBeforeEdit.Find(Row.Name);
        Row.bWrites = Before == nullptr || !SameRow(Struct, Row.Values->GetStructMemory(), Row.Text, Table->GetRowMap().FindChecked(Row.Name), *Before);
        if (!Row.bWrites) continue;
        ++RowsToWrite;
        OnlyWrittenRow = Row.Name;
    }
    if (RowsToWrite == 0 && RowsToRemove == 0)
    {
        OutReport = FString::Printf(TEXT("unchanged: the table already holds the requested result in its %d row(s); no transaction created; save=not_requested"), RowsBefore);
        return FString();
    }
    auto RowStateRestored = [&]()
    {
        if (Table->GetRowStruct() != Struct
            || Table->GetOutermost()->IsDirty() != bDirtyBefore
            || Table->GetRowMap().Num() != RowsBeforeEdit.Num()) return false;
        for (const TPair<FName, FString>& Pair : RowsBeforeEdit)
        {
            const uint8* RestoredRow = Table->GetRowMap().FindRef(Pair.Key);
            if (!RestoredRow || !WholeRowText(Struct, RestoredRow, Table).Equals(Pair.Value, ESearchCase::CaseSensitive)) return false;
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

	// Each row with new values is written once, in place when it exists. Each row that existed and ends absent is removed once.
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
	const bool bNotifyRowData = RowsToWrite > 0;
	if (bNotifyRowData)
	{
		FDataTableEditorUtils::BroadcastPreChange(Table, FDataTableEditorUtils::EDataTableChangeInfo::RowData);
	}

	// Stop at the first mutation failure; the common failure path undoes this batch.
	int32 Written = 0;
	for (const FSequenceRow& Kept : Sequence)
	{
        if (!Kept.bWrites) continue;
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
        // Use reflected assignment, never memcpy, for strings, arrays and objects.
        Struct->CopyScriptStruct(Row, Kept.Values->GetStructMemory());
		++Written;
	}

	if (bNotifyRowData)
	{
		// One named row keeps the per-row callback narrow. Several rows use one table-wide call,
		// so the composite rebuild count does not grow with the row count.
		Table->HandleDataTableChanged(RowsToWrite == 1 ? OnlyWrittenRow : NAME_None);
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

		// The named values were compared with the request at import, so compare the table with those values.
		for (const FProperty* Property : Final.Named)
		{
			const void* Requested = Property->ContainerPtrToValuePtr<void>(Final.Values->GetStructMemory());
			if (Row == nullptr)
			{
				VerificationFailures.Add(FString::Printf(
					TEXT("row '%s', field '%s' is missing after the write (requested %s)"),
					*Final.Spelling, *Property->GetName(), *FieldText(Property, Requested)));
				continue;
			}
			const void* Stored = Property->ContainerPtrToValuePtr<void>(Row);
			if (!TurboMCPDataAssetValues::SameValue(Property, Stored, Requested))
			{
				VerificationFailures.Add(FString::Printf(
					TEXT("row '%s', field '%s' differs after the write (requested %s, read back %s)"),
					*Final.Spelling, *Property->GetName(), *FieldText(Property, Requested), *FieldText(Property, Stored)));
			}
		}
	}

	OutReport = FString::Printf(
		TEXT("written: %d row(s) set, %d removed; the table had %d row(s) and now has %d")
		TEXT("\nread back from the table:%s"),
		Written, Removed, RowsBefore, Table->GetRowMap().Num(), *ReadBack);

	// A failure undoes the whole request, so the report of the partial write is replaced.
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
