// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "CoreMinimal.h"

class FJsonObject;
class FJsonValue;
class IAssetRegistry;
struct FAssetData;

// Searches the saved Find-in-Blueprints tag of a Blueprint that is not loaded. A match is a candidate, not a hit.
// The engine decoder can load a string table asset, and a damaged tag can stop the editor in it.
// This reader parses the bytes itself, loads nothing and answers a gap for each form that it does not know.
namespace TurboMCPSavedSearchIndex
{
	/** The NodeFind arguments that apply to a saved tag. The caller keeps the referenced strings alive. */
	struct FQuery
	{
		const TArray<FString>& Terms;
		const FString& GraphName;
		const FString& NodeClass;
		bool bAnyTerm = false;
		bool bIncludeLiterals = false;
	};

	/** One matched node, with cut display texts. */
	struct FNode
	{
		FString Graph;
		FString Guid;
		FString Title;
		FString NodeClass;
		TArray<const TCHAR*, TInlineAllocator<6>> MatchedFields;
	};

	/** The answer for one tag: a gap reason, or the matched nodes. */
	struct FResult
	{
		/** Why the reader refused the tag. Empty after a complete read. */
		FString Gap;
		int32 TagVersion = 0;
		int32 MatchedNodes = 0;
		/** The first matched nodes. MatchedNodes counts all of them. */
		TArray<FNode> Nodes;
	};

	/** Search one raw tag value of any content. The time and the memory are linear in the tag length. */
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
