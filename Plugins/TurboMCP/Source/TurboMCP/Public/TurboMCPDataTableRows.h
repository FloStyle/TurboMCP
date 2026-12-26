// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "CoreMinimal.h"

class UDataTable;

/**
 * ROW OPERATIONS ON A DATA TABLE, AS TEXT, CHECKED BEFORE ANYTHING IS WRITTEN.
 *
 * WHY THIS IS A SEPARATE UNIT FROM `TurboMCPDataTable`. That file is the READER and it stays the reader. This is
 * the writer, and the split is the same one the graph side settled on: ONE traversal, owned by the reader, that the
 * writer calls rather than reimplements.
 *
 * *** HOW THE INDEX SHIFT IS HANDLED, WHICH IS `D-45`'S SUBJECT. ***
 *
 * `D-45`: *"every writer states what it can destroy, and deletes by identity ... it re-resolves every node by key at
 * apply time rather than trusting a plan from an earlier call."* A DataTable makes that concrete and sharp, because
 * THE ROWS HAVE NO STABLE IDENTITY OTHER THAN THEIR NAME: the storage is a `TMap<FName, uint8*>`, so removing one
 * row cannot invalidate another row's identity - BUT ANYTHING THAT ADDRESSED ROWS BY POSITION WOULD BE WRONG THE
 * MOMENT ONE IS REMOVED.
 *
 * SO NOTHING HERE USES AN INDEX. **EVERY OPERATION NAMES ITS ROW BY NAME**, the plan stores names rather than
 * pointers or offsets, and `Apply` RE-RESOLVES EACH NAME AGAINST THE TABLE AS IT FINDS IT AT THAT MOMENT. A row
 * added by this call is also a name, so an operation after it in the same call can change the row it just added.
 *
 * *** AND THE VALUES GO THROUGH THE ENGINE'S OWN TEXT IMPORT, WHICH IS WHAT THE SPEC ASKS FOR AND WHY. ***
 *
 * The spec: *"Values are written through the row struct's own text import, so the accepted spellings are the
 * struct's export text and not a format invented here."* `UScriptStruct::ImportText` is the engine's own entry
 * point - the data table editor's own paste path calls exactly it (`DataTableEditor.cpp:972`) - so a field spelling
 * this plugin accepts is a field spelling the engine accepts, with no second dialect to drift.
 *
 * Copies the current row, then imports only the named fields. So each other field keeps its exact value.
 */
namespace FTurboMCPDataTableRows
{
	/** What one operation asks for. */
	enum class ERowOp : uint8
	{
		/** Create the row, or set the named fields on the row that already has that name. */
		Set,

		/** Remove the row. THE ONLY OP THAT DESTROYS. */
		Remove,
	};

	/** One requested field change, as the caller spelled it. */
	struct FFieldEdit
	{
		FString Name;
		FString Text;
	};

	/** One row operation, re-resolved by NAME at apply time and never by index. */
	struct FRowOp
	{
		ERowOp Op = ERowOp::Set;
		FString RowName;
		TArray<FFieldEdit> Fields;

		/** The caller's spelling, kept so a refusal can quote the line that caused it. */
		FString Source;
	};

	/** One field a Set would change, with both values so the preview can print them. */
	struct FFieldChange
	{
		FString RowName;
		FString Field;
		FString OldText;
		FString NewText;

		/** True when the field's value is already the requested one, so nothing would be written. */
		bool bUnchanged = false;
	};

	/** The state of one named row after every operation of the request, in the given order. */
	enum class ERowFinal : uint8
	{
		/** The row existed and its final values are equal to its current values. The edit does not write it. */
		Unchanged,
		/** The row existed and keeps the fields that no set named. */
		Changed,
		/** The row did not exist and the request adds it. */
		Added,
		/** A removal ran before a later set, so the row starts again from the struct defaults. */
		Replaced,
		/** The row existed and the request removes it. */
		Removed,
		/** The request adds the row and removes it again, so the table keeps no such row. */
		Absent,
	};

	/** One row named by the request, as it is after the last operation. */
	struct FRowFinal
	{
		FString RowName;
		ERowFinal State = ERowFinal::Unchanged;

		/** The engine export text of the final row. Empty for `Removed` and `Absent`. */
		FString Text;
	};

	/** One named row of a plan, with its imported values. Private to the implementation. */
	struct FSequenceRow;

	/** What a plan found, whether or not it is acceptable. */
	struct FPlan
	{
		/** In the order given, so the preview reads like the request. */
		TArray<FRowOp> Ops;

		/** One entry per named row, in the order of first use. Empty when the plan has refusals. */
		TArray<FRowFinal> Finals;

		/** The rows that Apply writes, in the order of `Finals`. Null when the plan has refusals. */
		TSharedPtr<TArray<FSequenceRow>> Sequence;

		/** Every field a Set would change, INCLUDING the ones already at the requested value, flagged. */
		TArray<FFieldChange> Changes;

		/** Every row a Remove would delete, BY NAME. NEVER A COUNT - `D-45` says a count says how much is gone. */
		TArray<FString> Removals;

		/** Names this call would ADD, so the report can say what is new rather than only what changed. */
		TArray<FString> Additions;

		/** Facts about accepted values, for example a soft reference to an asset that does not exist. */
		TArray<FString> Notes;

		/** Everything that must be reported. A plan with any refusal is NOT acceptable. */
		TArray<FString> Refusals;

		bool bAcceptable() const { return Refusals.Num() == 0; }
	};

	/**
	 * The table that holds the values of a row: Table itself, or for a composite table the parent table that supplies
	 * the row, through each composite parent. Null when no table supplies the row.
	 */
	const UDataTable* FindRowSource(const UDataTable* Table, FName RowName);

	/** Report lines that name the parent tables of a composite table. Empty for another table. */
	FString DescribeParentTables(const UDataTable* Table);

	/** Parse the caller's operation text into operations, or return an error naming the accepted spelling. */
	FString Parse(const TArray<FString>& Lines, TArray<FRowOp>& Out);

	/**
	 * Work out what would change, WITHOUT writing. Everything a writer must refuse is refused here.
	 *
	 * The operations apply in the given order. A set on an absent row adds the row from the
	 * struct defaults. A removal of a row that is absent at that point of the sequence is refused.
	 * A composite table is refused: its rows are copies of the rows of its parent tables.
	 */
	FString Plan(UDataTable* Table, const TArray<FRowOp>& Ops, FPlan& Out);

	/**
	 * Apply the final planned state of each row in one transaction, then RE-READ the rows back and compare.
	 * Writes the values that the plan imported, because a second import can give a text another key.
	 * Refuses when a planned row appeared, disappeared or changed after the plan. Call Apply in the same call as
	 * Plan: the plan does not keep the objects that its values name.
	 * When no row changes, the report starts with `unchanged:` and no transaction is created.
	 * A failure after the first write undoes the edit. The return value is then the complete answer of the tool: it
	 * names each field that differs and what the undo did. In an undo capture of the host, the host must undo the edit.
	 */
	FString Apply(UDataTable* Table, const FPlan& Plan, FString& OutReport);
}
