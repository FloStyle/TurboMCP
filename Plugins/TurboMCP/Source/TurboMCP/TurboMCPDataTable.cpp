// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPBlueprintRead.h"

#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetIdentifier.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Containers/UnrealString.h"
#include "Misc/SecureHash.h"
#include "Misc/PackageName.h"
#include "UObject/UObjectIterator.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "Engine/Blueprint.h"
#include "Engine/DataTable.h"
#include "K2Node_GetDataTableRow.h"
#include "UObject/Class.h"
#include "UObject/Object.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UnrealType.h"

#include "TurboMCPAssetResolver.h"
#include "TurboMCPDataTableRows.h"
#include "TurboMCPResult.h"

/**
 * R-DATATABLE: describe a data table.
 *
 * `03_TOOLS.md` asks for the row struct with its fields and types, the row count,
 * paged row names and values, and the graphs in loaded Blueprints that read the table.
 * Columns selects all values, named fields, or names only.
 *
 * The readers are found in two steps rather than one:
 *
 * 1. the asset registry's referencers give every asset that depends on the table,
 *    which is complete and does not need the asset loaded;
 * 2. those that are loaded Blueprints are then searched for
 *    `UK2Node_GetDataTableRow`, which is what turns an asset into the exact graphs.
 *
 * Only the second step can name a graph, and only the first is complete, so both
 * run and the result says which was used. A referencer that is not a loaded
 * Blueprint is still reported, because "something uses this" is a fact even when
 * the graph cannot be named.
 */
namespace
{
	/** How many row names are printed before the list caps. */
	constexpr int32 MaxRowNames = 60;

	/** How many struct fields are printed before the list caps. */
	constexpr int32 MaxFields = 80;

	/** How many reader graphs are printed before the list caps. */
	constexpr int32 MaxReaders = 40;

	/** How many characters one result may hold. */
	constexpr int32 MaxResultChars = 24000;

	/** A reader of the table, once found. */
	struct FReader
	{
		FString AssetPath;
		FString ClassName;

		/** Empty when the graph could not be named, which is reported. */
		FString GraphName;

		/** True when the asset is loaded, so its graphs could be searched. */
		bool bWasSearched = false;
		bool bRegistryDependency = true;
	};

	// A literal reference proves identity, not the behavior of a custom function.
	// Linked input defaults are inactive and must not be counted as reads.
	FString FindLiteralEvidence(UBlueprint* Blueprint, const UDataTable* Table)
	{
		TArray<UEdGraph*> Graphs;
		FTurboMCPBlueprintRead::CollectGraphs(Blueprint, Graphs);
		TArray<FString> Evidence;
		int32 Matches = 0;
		for (const UEdGraph* Graph : Graphs)
		{
			if (!Graph) continue;
			for (const UEdGraphNode* Node : Graph->Nodes)
			{
				if (!Node) continue;
				for (const UEdGraphPin* Pin : Node->Pins)
				{
					if (!Pin || Pin->Direction != EGPD_Input || !Pin->LinkedTo.IsEmpty() || Pin->bOrphanedPin) continue;
					const FString Literal = FPackageName::ExportTextPathToObjectPath(Pin->DefaultValue);
					if (Pin->DefaultObject ? Pin->DefaultObject != Table : (Literal != Table->GetPathName() && Literal != Table->GetOutermost()->GetName())) continue;
					++Matches;
					if (Evidence.Num() >= 40) continue;
					const UK2Node_GetDataTableRow* RowNode = Cast<UK2Node_GetDataTableRow>(Node);
					const bool bRowRead = RowNode && RowNode->GetDataTablePin() == Pin;
					Evidence.Add(FString::Printf(TEXT("%s | node=%s | pin=%s | %s"), *Graph->GetName(), *Node->GetPathName(),
						*Pin->PinName.ToString(), bRowRead ? TEXT("row-read site (GetDataTableRow)") : TEXT("literal reference; read behavior not inferred")));
				}
			}
		}
		Evidence.Sort();
		if (Matches > Evidence.Num()) Evidence.Add(FString::Printf(TEXT("%d additional literal reference(s) omitted"), Matches - Evidence.Num()));
		return FString::Join(Evidence, TEXT("\n      "));
	}

	/** One field of the row struct. */
	struct FRowField
	{
		FString Name;
		FString Type;
	};

	/** True for a package this tool should not list. */
	bool IsNoise(const FString& InPackageName)
	{
		return InPackageName.StartsWith(TEXT("/Script/"))
			|| InPackageName.StartsWith(TEXT("/Engine/"))
			|| InPackageName.StartsWith(TEXT("/Temp/"))
			|| InPackageName.StartsWith(TEXT("/Transient"));
	}
}

FString UTurboMCPReadToolset::ReadTurboMCPDataTable(
	const FString& Asset,
	const FString& Include,
	const FString& Columns,
	const FString& TextMode, const int32 Offset, const int32 Limit,
	const FString& RowFilter, const FString& Revision)
{
	if (Offset < 0 || Limit < 1 || Limit > MaxRowNames)
		return TEXT("error: Offset must be nonnegative and Limit must be between 1 and 60.");
	if (Offset > 0 && Revision.IsEmpty())
		return TEXT("error: continuation requires the Revision returned by the first page.");
	const FString TextStyle = TextMode.TrimStartAndEnd().ToLower();
	if (TextStyle != TEXT("lossless") && TextStyle != TEXT("display"))
		return TEXT("error: TextMode must be lossless or display.");
	if (Asset.IsEmpty())
	{
		return TEXT("error: no asset given. Pass a DataTable in any path form, for ")
			TEXT("example DT_Items.");
	}

	// The include filter is validated before anything loads, so a typo costs
	// nothing and the error names every accepted value.
	const FString Wanted = Include.TrimStartAndEnd().ToLower();
	int32 Mode = 0;   // 0 = all, 1 = readers only, 2 = schema only, 3 = rows only
	if (Wanted.IsEmpty() || Wanted == TEXT("all"))
	{
		Mode = 0;
	}
	else if (Wanted == TEXT("readers"))
	{
		Mode = 1;
	}
	else if (Wanted == TEXT("schema"))
	{
		Mode = 2;
	}
	else if (Wanted == TEXT("rows"))
	{
		Mode = 3;
	}
	else
	{
		return FString::Printf(
			TEXT("error: '%s' is not an include filter. Accepted: all, readers, ")
			TEXT("schema, rows. Leave it empty for all."), *Include);
	}

	if (Mode == 1 && (Offset != 0 || !RowFilter.IsEmpty() || !Revision.IsEmpty()))
		return TEXT("error: row paging and filtering require Include=all, schema or rows.");

	FTurboMCPAssetResolver::FResolved Resolved;
	const FString ResolveError = FTurboMCPAssetResolver::Resolve(Asset, Resolved);
	if (!ResolveError.IsEmpty())
	{
		return ResolveError;
	}

	UObject* Loaded = LoadObject<UObject>(nullptr, *Resolved.ObjectPath);
	UDataTable* Table = Cast<UDataTable>(Loaded);
	if (Table == nullptr)
	{
		return FString::Printf(
			TEXT("error: %s is a %s, and only DataTables can be described by this ")
			TEXT("tool."),
			*Resolved.ObjectPath,
			Loaded != nullptr ? *Loaded->GetClass()->GetName() : TEXT("missing object"));
	}

	TArray<FProperty*> SelectedColumns;
	TArray<FString> ColumnNames;
	const FString ColumnSelection = Columns.TrimStartAndEnd();
	const bool bNamesOnly = ColumnSelection.Equals(TEXT("none"), ESearchCase::IgnoreCase);
	const bool bAllColumns = ColumnSelection.IsEmpty() || ColumnSelection == TEXT("*");
	if (!bNamesOnly && !bAllColumns) Columns.ParseIntoArray(ColumnNames, TEXT(","), true);
	if (bAllColumns && Mode != 1 && Table->GetRowStruct())
		for (TFieldIterator<FProperty> It(Table->GetRowStruct()); It; ++It) SelectedColumns.Add(*It);
	if (!bNamesOnly && !ColumnSelection.IsEmpty() && (Mode == 1 || !Table->GetRowStruct()))
		return TEXT("error: columns require a row struct and include=all, schema or rows");
	for (FString Column : ColumnNames)
	{
		Column.TrimStartAndEndInline();
		FProperty* Found = nullptr;
		for (TFieldIterator<FProperty> It(Table->GetRowStruct()); It; ++It)
		{
			if (It->GetName().Equals(Column, ESearchCase::IgnoreCase)) { Found = *It; break; }
		}
		if (!Found)
		{
			TArray<FProperty*> Matches;
			for (TFieldIterator<FProperty> It(Table->GetRowStruct()); It; ++It)
				if (It->GetAuthoredName().Equals(Column, ESearchCase::IgnoreCase)
					|| It->GetDisplayNameText().ToString().Equals(Column, ESearchCase::IgnoreCase)) Matches.Add(*It);
			if (Matches.Num() > 1)
			{
				TArray<FString> Candidates;
				for (const FProperty* Match : Matches) Candidates.Add(Match->GetName());
				return FString::Printf(TEXT("error: ambiguous column '%s'; use an exact field name: %s"), *Column, *FString::Join(Candidates, TEXT(", ")));
			}
			if (Matches.Num() == 1) Found = Matches[0];
		}
		if (!Found) return FString::Printf(TEXT("error: unknown column '%s'; use a schema field name or an unambiguous authored/display name"), *Column);
		SelectedColumns.AddUnique(Found);
	}
	FString Out = FString::Printf(TEXT("read: data table %s"), *Resolved.ObjectPath);
	if (TextStyle == TEXT("display")) Out += TEXT("\ntext mode: display; localized text is inspection-only, not a lossless write-back literal.");
	const FString ParentTables = FTurboMCPDataTableRows::DescribeParentTables(Table);
	if (!ParentTables.IsEmpty())
		Out += TEXT("\ncomposite table: it has no rows of its own; edit a row in the parent table that supplies it") + ParentTables;

	if (Mode != 1)
	{
		// The row struct, with its fields and types. `GetRowStruct` can be null on a
		// table whose struct was deleted, so that is reported rather than left as an
		// empty section.
		const UScriptStruct* RowStruct = Table->GetRowStruct();
		if (RowStruct == nullptr)
		{
			Out += TEXT("\nrow struct: none. The table has no row struct, which happens ");
			Out += TEXT("when the struct it was built from was deleted. Its rows cannot ");
			Out += TEXT("be interpreted until one is set.");
		}
		else
		{
			Out += FString::Printf(TEXT("\nrow struct: %s"),
				*RowStruct->GetPathName());
		}

		// A rows-only read is for a check of one or two rows; the field list can be longer than those rows.
		if (RowStruct != nullptr && Mode != 3)
		{
			TArray<FRowField> Fields;
			for (TFieldIterator<FProperty> It(RowStruct); It; ++It)
			{
				const FProperty* Property = *It;
				FRowField Field;
				Field.Name = Property->GetName();
				Field.Type = Property->GetCPPType();
				Fields.Add(MoveTemp(Field));
			}

			Out += FString::Printf(TEXT("\nfields: %d"), Fields.Num());
			if (Fields.Num() == 0)
			{
				// A struct with no fields is a real answer, not a missing one.
				Out += TEXT("\n  (the row struct declares no fields)");
			}
			int32 ShownFields = 0;
			for (const FRowField& Field : Fields)
			{
				if (ShownFields >= MaxFields)
				{
					Out += FString::Printf(TEXT("\n  (%d more field(s) not shown)"),
						Fields.Num() - ShownFields);
					break;
				}
				++ShownFields;
				Out += FString::Printf(TEXT("\n  %s : %s"), *Field.Name, *Field.Type);
			}
		}

		// Row names, capped. The count is read from the map so it is exact even when
		// the list is cut.
		const TMap<FName, uint8*>& RowMap = Table->GetRowMap();
		Out += FString::Printf(TEXT("\nrows: %d"), RowMap.Num());

		if (RowMap.Num() == 0)
		{
			Out += TEXT("\n  (the table has no rows)");
		}

		TArray<FName> RowNames;
		RowNames.Reserve(RowMap.Num());
		for (const TPair<FName, uint8*>& Pair : RowMap)
		{
			RowNames.Add(Pair.Key);
		}
		// Sorted so two reads of an unchanged table give the same text.
		RowNames.Sort([](const FName& A, const FName& B)
		{
			return A.ToString() < B.ToString();
		});

		// Hash sorted row contents as well as the query. This detects unsaved edits,
		// including changes to rows outside the requested page, without writing assets.
		FMD5 RevisionHash;
		auto HashPart = [&RevisionHash](const FString& Part)
		{
			const FTCHARToUTF8 Encoded(*Part);
			const FString Length = FString::Printf(TEXT("%d:"), Encoded.Length());
			const FTCHARToUTF8 Prefix(*Length);
			RevisionHash.Update(reinterpret_cast<const uint8*>(Prefix.Get()), Prefix.Length());
			RevisionHash.Update(reinterpret_cast<const uint8*>(Encoded.Get()), Encoded.Length());
		};
		HashPart(Resolved.ObjectPath);
		HashPart(Wanted);
		HashPart(ColumnSelection);
		HashPart(TextStyle);
		HashPart(RowFilter);
		if (RowStruct) HashPart(RowStruct->GetPathName());
		for (const FName& RowName : RowNames)
		{
			FString RowLiteral;
			const uint8* const* Storage = RowMap.Find(RowName);
			if (RowStruct && Storage && *Storage)
				RowStruct->ExportText(RowLiteral, *Storage, nullptr, Table, PPF_None, nullptr);
			HashPart(RowName.ToString());
			HashPart(RowLiteral);
		}
		uint8 Digest[16];
		RevisionHash.Final(Digest);
		const FString CurrentRevision = BytesToHex(Digest, 16);
		if (!Revision.IsEmpty() && Revision != CurrentRevision)
			return TEXT("error: stale Revision or changed query. Restart at Offset=0 without Revision.");
		RowNames.RemoveAll([&](const FName& RowName) { return !RowName.ToString().Contains(RowFilter); });
		if (Offset > RowNames.Num()) return TEXT("error: Offset exceeds the matched row count.");
		const int32 PageEnd = Offset + FMath::Min(Limit, RowNames.Num() - Offset);
		int32 ShownRows = 0;
		int32 OmittedValues = 0;
		for (int32 RowIndex = Offset; RowIndex < PageEnd; ++RowIndex)
		{
			const FName Name = RowNames[RowIndex];
			FString RowOutput = FString::Printf(TEXT("\n  %s"), *Name.ToString());
			const uint8* const* Row = RowMap.Find(Name);
			for (const FProperty* Column : SelectedColumns)
			{
				FString Value;
				if (Row && *Row)
					{
					for (int32 Element = 0; Element < Column->ArrayDim; ++Element)
					{
						if (Element) Value += TEXT(", ");
						// ExportText_InContainer can suppress zero/default values and
                            // return false without an error. Readers need the actual
                            // value, including zero and None, so export it directly.
                            const void* ValueAddress = Column->ContainerPtrToValuePtr<void>(*Row, Element);
                            const FTextProperty* TextProperty = CastField<FTextProperty>(Column);
                            if (TextStyle == TEXT("display") && TextProperty)
                                Value += TextProperty->GetPropertyValue(ValueAddress).ToString();
                            else Column->ExportTextItem_Direct(Value, ValueAddress, nullptr, Table, PPF_None);
					}
				}
				else Value = TEXT("<missing row storage>");
				Value.ReplaceInline(TEXT("\r"), TEXT("\\r"));
				Value.ReplaceInline(TEXT("\n"), TEXT("\\n"));
				RowOutput += FString::Printf(TEXT("\n    %s = %s"), *Column->GetName(), *Value);
			}

			// Leave room for continuation metadata and reader coverage. Never cut a value
			// mid-literal or report an oversized row as fully inspected.
			if (RowOutput.Len() > 16000)
			{
				RowOutput = FString::Printf(TEXT("\n  %s [values omitted: row exceeds 16000 characters; select fewer Columns]"), *Name.ToString());
				++OmittedValues;
			}
			if (Out.Len() + RowOutput.Len() > 19000)
			{
				if (ShownRows == 0) return TEXT("error: schema and row exceed the page budget. Select fewer Columns; no rows returned.");
				break;
			}
			Out += RowOutput;
			++ShownRows;
		}
		Out += FString::Printf(TEXT("\npage: total=%d matched=%d shown=%d offset=%d next_offset=%d omitted_value_rows=%d\nrevision: %s"),
			RowMap.Num(), RowNames.Num(), ShownRows, Offset,
			Offset + ShownRows < RowNames.Num() ? Offset + ShownRows : -1, OmittedValues, *CurrentRevision);
		if (!ParentTables.IsEmpty() && ShownRows > 0)
		{
			// One line for each table, because most rows of a page have the same source.
			TMap<const UDataTable*, FString> RowsBySource;
			for (int32 RowIndex = Offset; RowIndex < Offset + ShownRows; ++RowIndex)
			{
				FString& Names = RowsBySource.FindOrAdd(FTurboMCPDataTableRows::FindRowSource(Table, RowNames[RowIndex]));
				if (!Names.IsEmpty()) Names += TEXT(", ");
				Names += RowNames[RowIndex].ToString();
			}
			Out += TEXT("\nsource tables of the shown rows:");
			for (const TPair<const UDataTable*, FString>& Source : RowsBySource)
				Out += FString::Printf(TEXT("\n  %s: %s"), Source.Key != nullptr ? *Source.Key->GetPathName() : TEXT("(no parent table has the row now)"), *Source.Value);
		}

		if (SelectedColumns.IsEmpty())
			Out += TEXT("\n; row names only; pass Columns=* or a comma-separated field list to read values.");
	}

	if (Mode == 0 || Mode == 1)
	{
        // Registry existence does not establish that dependency scanning has finished.
        IAssetRegistry* Registry = IAssetRegistry::Get();
        if (Registry == nullptr)
            return TurboMCPPartial(ETurboMCPRefusal::UnsafeScope, TEXT("partial: DataTable reader lookup unavailable.\n") + Out
                + TEXT("\nreaders: unknown; asset registry unavailable. Retry after editor startup. No reader counts were produced."), /*bChanged=*/false);
        Registry->WaitForCompletion();
        if (Registry->IsGathering())
            return TurboMCPPartial(ETurboMCPRefusal::UnsafeScope, TEXT("partial: DataTable reader lookup incomplete.\n") + Out
                + TEXT("\nreaders: unknown; asset registry is still scanning mounted content. Retry after scanning finishes. No reader counts were produced."), /*bChanged=*/false);
        Out += TEXT("\nreader coverage: saved registry dependencies; graph inspection only for loaded Blueprints. Unsaved or dynamic references may be absent.");

		TArray<FAssetDependency> Referencers;
		Registry->GetReferencers(FAssetIdentifier(FName(*Resolved.PackagePath)), Referencers);

		TArray<FReader> Readers;
		int32 SkippedNoise = 0;

		for (const FAssetDependency& Referencer : Referencers)
		{
			const FString PackageName = Referencer.AssetId.PackageName.ToString();
			if (PackageName.IsEmpty() || IsNoise(PackageName))
			{
				++SkippedNoise;
				continue;
			}

			FReader Reader;
			Reader.AssetPath = PackageName;

			// The registry's own class, so this agrees with every other tool.
			TArray<FAssetData> Found;
			Registry->GetAssetsByPackageName(FName(*PackageName), Found,
				/*bIncludeOnlyOnDiskAssets=*/false);
			if (Found.Num() > 0)
			{
				Reader.AssetPath = Found[0].GetObjectPathString();
				Reader.ClassName = Found[0].AssetClassPath.GetAssetName().ToString();
			}

			// Only a loaded Blueprint can have its graphs searched. An unloaded one is
			// still reported, because "something uses this table" is a fact.
			if (UBlueprint* Blueprint = Cast<UBlueprint>(
					FindObject<UObject>(nullptr, *Reader.AssetPath)))
			{
				Reader.bWasSearched = true;

				Reader.GraphName = FindLiteralEvidence(Blueprint, Table);
			}

			Readers.Add(MoveTemp(Reader));
		}

		// Registry edges may lag unsaved edits. Inspect already-loaded Blueprints
		// without loading candidates or claiming to resolve dynamic parameter flow.
		for (TObjectIterator<UBlueprint> It; It; ++It)
		{
			UBlueprint* Blueprint = *It;
			if (!IsValid(Blueprint) || Blueprint->HasAnyFlags(RF_ClassDefaultObject)) continue;
			if (Readers.ContainsByPredicate([&](const FReader& Existing) { return Existing.AssetPath == Blueprint->GetPathName(); })) continue;
			FString Evidence = FindLiteralEvidence(Blueprint, Table);
			if (Evidence.IsEmpty()) continue;
			FReader Reader;
			Reader.AssetPath = Blueprint->GetPathName();
			Reader.ClassName = Blueprint->GetClass()->GetName();
			Reader.GraphName = MoveTemp(Evidence);
			Reader.bWasSearched = true;
			Reader.bRegistryDependency = false;
			Readers.Add(MoveTemp(Reader));
		}

		// Sorted so two reads give the same text.
		Readers.Sort([](const FReader& A, const FReader& B)
		{
			return A.AssetPath < B.AssetPath;
		});

		Out += FString::Printf(TEXT("\nreaders: %d candidate asset(s): registry dependencies or loaded literal references"),
			Readers.Num());

		if (Readers.Num() == 0)
		{
			// `P1`: a zero says what it means and names the caveat, because the
			// registry only records edges for saved packages.
			Out += TEXT("\n  none. The registry records dependencies when packages are ");
			Out += TEXT("saved; loaded literal references are also inspected. Dynamic references and row-struct parameter flow are not resolved.");
		}

		int32 ShownReaders = 0;
		int32 SearchedCandidates = 0;
		for (const FReader& Candidate : Readers) if (Candidate.bWasSearched) ++SearchedCandidates;
		for (const FReader& Reader : Readers)
		{
			if (ShownReaders >= MaxReaders)
			{
				Out += FString::Printf(TEXT("\n  (%d more reader(s) not shown)"),
					Readers.Num() - ShownReaders);
				break;
			}
			++ShownReaders;

			Out += FString::Printf(TEXT("\n  %s  [%s]"),
				*Reader.AssetPath, *Reader.ClassName);
			Out += Reader.bRegistryDependency ? TEXT("\n      evidence: saved registry dependency (not proof of a read)") : TEXT("\n      evidence: loaded graph literal reference");

			if (!Reader.bWasSearched)
			{
				// Naming why a graph is missing, so a caller can load the asset and
				// ask again rather than reading the silence as "no graph reads it".
				Out += TEXT("\n      graph: not searched; no loaded Blueprint was available");
			}
			else if (Reader.GraphName.IsEmpty())
			{
				Out += TEXT("\n      graph: no active literal input pin names this table. ");
				Out += TEXT("The registry dependency may be indirect or outside graph pins. A shared row struct does not prove use of this table.");
			}
			else
			{
				Out += FString::Printf(TEXT("\n      graph: %s"), *Reader.GraphName);
			}
		}

		if (SkippedNoise > 0)
		{
			Out += FString::Printf(
				TEXT("\n  (%d engine or script referencer(s) were not listed: they are ")
				TEXT("not content)"), SkippedNoise);
		}

		if (Readers.Num() > 0)
		{
			Out += FString::Printf(
				TEXT("\n; %d of %d reader(s) had their graphs searched. A reader that is ")
				TEXT("not loaded cannot be searched, so it is reported without a graph ")
				TEXT("rather than being omitted."),
				SearchedCandidates, Readers.Num());
		}
	}

	if (Out.Len() > MaxResultChars)
	{
		const int32 Dropped = Out.Len() - MaxResultChars;
		Out = Out.Left(MaxResultChars);
		Out += FString::Printf(
			TEXT("\n\n; (%d more character(s) were dropped; use the include filter ")
			TEXT("to read the schema or the readers alone)"), Dropped);
	}

	return Out;
}
