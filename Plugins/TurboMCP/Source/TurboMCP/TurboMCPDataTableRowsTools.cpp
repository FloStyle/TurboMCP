// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPDataTableRows.h"

#include "Engine/DataTable.h"
#include "Tools/TurboMCPToolsets.h"
#include "UObject/Object.h"
#include "UObject/UObjectGlobals.h"
#include "TurboMCPAssetResolver.h"
#include "TurboMCPResult.h"

namespace
{
	/** Load the table and hand back a refusal that names what was wrong, or the table. */
	UDataTable* LoadTable(const FString& Asset, FString& OutError)
	{
		if (Asset.IsEmpty())
		{
			return nullptr;
		}

		FTurboMCPAssetResolver::FResolved Resolved;
		OutError = FTurboMCPAssetResolver::Resolve(Asset, Resolved);
		if (!OutError.IsEmpty())
		{
			return nullptr;
		}

		UObject* Loaded = LoadObject<UObject>(nullptr, *Resolved.ObjectPath);
		UDataTable* Table = Cast<UDataTable>(Loaded);
		if (Table == nullptr)
		{
			// THE REFUSAL NAMES WHAT IT FOUND INSTEAD, so a caller who pointed at a Blueprint is told that rather
			// than only that it was not a DataTable.
			OutError = FString::Printf(
				TEXT("error: '%s' resolves to %s, which is a %s and not a DataTable."),
				*Asset, *Resolved.ObjectPath,
				Loaded != nullptr ? *Loaded->GetClass()->GetName() : TEXT("nothing"));
			return nullptr;
		}
		return Table;
	}

	/** The preview text: every item the edit would change, listed rather than counted. */
	FString PreviewText(UDataTable* Table, const FTurboMCPDataTableRows::FPlan& Plan)
	{
		FString Out = FString::Printf(TEXT("data table: %s"), *Table->GetPathName());
		Out += FString::Printf(TEXT("\nrow struct: %s"),
			Table->GetRowStruct() != nullptr ? *Table->GetRowStruct()->GetPathName() : TEXT("none"));
		Out += FString::Printf(TEXT("\nrows now: %d"), Table->GetRowMap().Num());

		Out += FString::Printf(TEXT("\nitems the edit would change: %d"), Plan.Changes.Num());
		for (const FTurboMCPDataTableRows::FFieldChange& Change : Plan.Changes)
		{
			// Named FString values keep variadic format argument types explicit.
			const FString OldText = Change.OldText.IsEmpty() ? FString(TEXT("(empty)")) : Change.OldText;
			const FString Suffix = Change.bUnchanged
				? FString(TEXT("   [already this value, so nothing would be written]"))
				: FString();

			Out += FString::Printf(TEXT("\n  %s . %s: %s  ->  %s%s"),
				*Change.RowName, *Change.Field, *OldText, *Change.NewText, *Suffix);
		}

		// List each removed row so callers can review the exact destructive scope.
		Out += FString::Printf(TEXT("\nrows the edit would REMOVE: %d"), Plan.Removals.Num());
		if (Plan.Removals.Num() == 0)
		{
			Out += TEXT("\n  (none)");
		}
		for (const FString& Name : Plan.Removals)
		{
			Out += FString::Printf(TEXT("\n  - %s"), *Name);
		}

		Out += FString::Printf(TEXT("\nrows the edit would ADD: %d"), Plan.Additions.Num());
		for (const FString& Name : Plan.Additions)
		{
			Out += FString::Printf(TEXT("\n  + %s"), *Name);
		}

		// The operations apply in the given order, so a field list alone cannot show the result for a row
		// that is set, removed and set again. This section is the result.
		using FTurboMCPDataTableRows::ERowFinal;
		Out += FString::Printf(TEXT("\nfinal state of each named row, after every operation in order: %d"), Plan.Finals.Num());
		for (const FTurboMCPDataTableRows::FRowFinal& Final : Plan.Finals)
		{
			switch (Final.State)
			{
			case ERowFinal::Removed:
				Out += FString::Printf(TEXT("\n  %s: removed"), *Final.RowName);
				break;
			case ERowFinal::Absent:
				Out += FString::Printf(TEXT("\n  %s: absent; the request adds and removes it, so the table keeps no such row"), *Final.RowName);
				break;
			case ERowFinal::Added:
				Out += FString::Printf(TEXT("\n  %s: added = %s"), *Final.RowName, *Final.Text);
				break;
			case ERowFinal::Replaced:
				Out += FString::Printf(TEXT("\n  %s: replaced; a removal comes first, so a field that no later set names has its struct default = %s"),
					*Final.RowName, *Final.Text);
				break;
			case ERowFinal::Changed:
				Out += FString::Printf(TEXT("\n  %s: changed = %s"), *Final.RowName, *Final.Text);
				break;
			case ERowFinal::Unchanged:
				Out += FString::Printf(TEXT("\n  %s: unchanged = %s"), *Final.RowName, *Final.Text);
				break;
			}
		}

		for (const FString& Note : Plan.Notes) Out += TEXT("\nnote: ") + Note;

		// REFUSALS LAST, SO A PREVIEW WITH ANY IS UNMISTAKABLE, and spelled `error:` so both the preview and the
		// edit surface the same wording - the spec requires that a Preview and its Edit twin REFUSE THE SAME INPUT.
		for (const FString& Refusal : Plan.Refusals)
		{
			Out += FString::Printf(TEXT("\nerror: %s"), *Refusal);
		}

		return Out;
	}

	/** Shared by both entry points, so the preview and the edit cannot disagree about validity. */
	FString Run(const FString& Asset, const TArray<FString>& Lines, bool bWrite, FString& OutReport)
	{
		// Validate request syntax before loading the target.
		if (Asset.IsEmpty())
		{
			return TEXT("error: no DataTable given; pass a unique name or full asset path, for example /Game/Data/DT_Items.");
		}

		TArray<FTurboMCPDataTableRows::FRowOp> Ops;
		FString Error = FTurboMCPDataTableRows::Parse(Lines, Ops);
		if (!Error.IsEmpty())
		{
			return Error;
		}

		UDataTable* Table = LoadTable(Asset, Error);
		if (Table == nullptr)
		{
			return Error;
		}

		FTurboMCPDataTableRows::FPlan Plan;
		Error = FTurboMCPDataTableRows::Plan(Table, Ops, Plan);
		if (!Error.IsEmpty())
		{
			return Error;
		}

		// THE SAME REFUSALS GATE BOTH PATHS, WHICH IS THE SPEC'S RULE FOR EVERY `P/E` PAIR: *"put every check in
		// Plan, not in Apply, so the Preview and its Edit twin refuse the SAME input."*
		if (!Plan.bAcceptable())
		{
			return TurboMCPRefuse(TurboMCPRefusal::FromRefusalText(FString::Join(Plan.Refusals, TEXT("\n"))), TEXT("error: Row edit refused; nothing was written.\n") + PreviewText(Table, Plan));
		}

		if (!bWrite)
		{
			return TEXT("preview: Proposed row changes; nothing was written.\n") + PreviewText(Table, Plan) + TEXT("\nNo compile or save was requested.");
		}

		Error = FTurboMCPDataTableRows::Apply(Table, Plan, OutReport);
		if (!Error.IsEmpty())
		{
			// `Apply` always reads the written rows back, INCLUDING after a partial write. Do not hide that
			// measurement behind the refusal: it names every requested field that is missing or differs.
			return OutReport.IsEmpty() ? Error : TurboMCPFail(ETurboMCPRefusal::VerifyFailed, FString::Printf(TEXT("%s\n\n%s"), *Error, *OutReport),
				Error.StartsWith(TEXT("unchanged:")) ? ETurboMCPResultRollback::Complete : ETurboMCPResultRollback::Failed);
		}

		if (OutReport.StartsWith(TEXT("unchanged:")))
		{
			for (const FString& Note : Plan.Notes) OutReport += TEXT("\nnote: ") + Note;
			return OutReport;
		}

		FString Summary = PreviewText(Table, Plan);
        Summary.ReplaceInline(TEXT("items the edit would change"), TEXT("requested field changes"));
        Summary.ReplaceInline(TEXT("rows the edit would REMOVE"), TEXT("requested row removals"));
        Summary.ReplaceInline(TEXT("rows the edit would ADD"), TEXT("requested row additions"));
        Summary.ReplaceInline(TEXT("already this value, so nothing would be written"), TEXT("already matched before execution"));
        return FString::Printf(TEXT("%s\n\nrequest summary:\n%s\nNo compile or save was requested; changes are in memory."), *OutReport, *Summary);
	}
}

FString UTurboMCPPreviewToolset::PreviewTurboMCPDataTableRows(
	const FString& Asset,
	const TArray<FString>& Rows)
{
	FString Report;
	return Run(Asset, Rows, /*bWrite=*/false, Report);
}

FString UTurboMCPEditToolset::EditTurboMCPDataTableRows(
	const FString& Asset,
	const TArray<FString>& Rows)
{
	FString Report;
	return Run(Asset, Rows, /*bWrite=*/true, Report);
}
