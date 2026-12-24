// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "CoreMinimal.h"

class FJsonObject;
class FJsonValue;
class IAssetRegistry;
struct FAssetData;

/**
 * Search of the Find-in-Blueprints tag that the Asset Registry holds for a Blueprint that no tool loaded.
 *
 * The tag is untrusted: a project can hold damaged, old or foreign packages. The engine decoder can load a
 * string table asset, allocates sizes that the tag states and stops the editor on bad data. This reader
 * parses the bytes itself, loads nothing and answers a gap for everything that it does not know.
 *
 * A match here is a candidate, never a hit. The tag can be older than the package, and it holds display
 * text, not the object names and class paths that the loaded search reads.
 */
namespace TurboMCPSavedSearchIndex
{
	/** The caller keeps the referenced strings alive for the life of the query. */
	struct FQuery
	{
		const TArray<FString>& Terms;
		const FString& GraphName;
		const FString& NodeClass;
		bool bAnyTerm = false;
		bool bIncludeLiterals = false;
	};

	struct FNode
	{
		FString Graph;
		FString Guid;
		FString Title;
		FString NodeClass;
		TArray<const TCHAR*, TInlineAllocator<6>> MatchedFields;
	};

	struct FResult
	{
		/** Why the tag was refused. Empty when the reader read the whole tag. */
		FString Gap;
		int32 TagVersion = 0;
		int32 MatchedNodes = 0;
		/** The first matched nodes. MatchedNodes counts all of them. */
		TArray<FNode> Nodes;
	};

	/** Search one raw tag value. The time and the memory are linear in the tag length, which has a limit. */
	void SearchTag(FStringView Tag, const FQuery& Query, FResult& OutResult);

	/** The candidate and gap rows of one NodeFind page. */
	class FPage
	{
	public:
		FPage(const FQuery& InQuery, bool bInJson, bool bInCountOnly)
			: Query(InQuery), bJson(bInJson), bCountOnly(bInCountOnly) {}

		/** False when the next asset must wait for the next page. An unused page always has room. */
		bool HasRoom(int32 UsedCharacters, int32 PageCharacters) const;

		/** Search the saved tag of one skipped asset. Returns the characters that its row takes. */
		int32 Add(const IAssetRegistry& Registry, const FAssetData& Asset);

		void AppendJson(FJsonObject& Object) const;
		void AppendText(FString& Text) const;

	private:
		FQuery Query;
		bool bJson = false;
		bool bCountOnly = false;
		int64 TagCharactersRead = 0;
		int32 AssetsRead = 0;
		int32 CandidateRows = 0;
		FString TextRows;
		TArray<TSharedPtr<FJsonValue>> JsonCandidates;
		TArray<TSharedPtr<FJsonValue>> JsonGaps;
	};
}
