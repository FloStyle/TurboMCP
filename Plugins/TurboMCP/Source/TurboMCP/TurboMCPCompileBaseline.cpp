// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPCompileBaseline.h"

#include "Containers/LruCache.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraphToken.h"
#include "Hash/CityHash.h"
#include "Logging/TokenizedMessage.h"
#include "TurboMCPResult.h"

namespace TurboMCPCompileBaseline
{
	namespace
	{
		struct FBaseline
		{
			FGuid AssetGuid;
			TArray<FString> Diagnostics;
		};

		TLruCache<FString, FBaseline> GBaselines(MaxAssets);

		const UEdGraphNode* NodeOf(const IMessageToken& Token)
		{
			return Token.GetType() == EMessageToken::EdGraph
				? Cast<UEdGraphNode>(static_cast<const FEdGraphToken&>(Token).GetGraphObject()) : nullptr;
		}

		/** Empty for a note. A hash, because a compiler text has no length limit and the store must have one. */
		FString Identify(const FTokenizedMessage& Message)
		{
			const EMessageSeverity::Type Severity = Message.GetSeverity();
			if (Severity == EMessageSeverity::Info)
			{
				return FString();
			}
			FString Identity = Severity == EMessageSeverity::Error ? TEXT("error|") : TEXT("warning|");
			Identity += Message.ToText().ToString().TrimStartAndEnd();
			// Two nodes can have the same title, so the text alone does not name the node.
			for (const TSharedRef<IMessageToken>& Token : Message.GetMessageTokens())
			{
				if (const UEdGraphNode* Node = NodeOf(*Token))
				{
					Identity += TEXT("|") + Node->NodeGuid.ToString();
				}
			}
			return FString::Printf(TEXT("%016llx"),
				CityHash64(reinterpret_cast<const char*>(*Identity), Identity.Len() * sizeof(TCHAR)));
		}
	}

	const UEdGraphNode* FindNode(const FTokenizedMessage& Message)
	{
		for (const TSharedRef<IMessageToken>& Token : Message.GetMessageTokens())
		{
			if (const UEdGraphNode* Node = NodeOf(*Token))
			{
				return Node;
			}
		}
		return nullptr;
	}

	FComparison CompareAndRefresh(const FString& AssetPath, const FGuid& AssetGuid,
		const TArray<TSharedRef<FTokenizedMessage>>& Messages)
	{
		check(IsInGameThread());

		FComparison Result;
		Result.bIsNew.SetNumZeroed(Messages.Num());

		TArray<FString> Identities;
		Identities.Reserve(Messages.Num());
		FBaseline Current;
		Current.AssetGuid = AssetGuid;
		bool bHasError = false;
		for (const TSharedRef<FTokenizedMessage>& Message : Messages)
		{
			const FString& Identity = Identities.Add_GetRef(Identify(*Message));
			if (!Identity.IsEmpty())
			{
				Current.Diagnostics.Add(Identity);
				bHasError |= Message->GetSeverity() == EMessageSeverity::Error;
			}
		}

		const FBaseline* Earlier = GBaselines.FindAndTouch(AssetPath);
		if (Earlier != nullptr && Earlier->AssetGuid == AssetGuid)
		{
			Result.bHasBaseline = true;
			TArray<FString> New = FTurboMCPResult::NewDiagnosticsSince(Earlier->Diagnostics, Current.Diagnostics);
			TArray<FString> NotReported = FTurboMCPResult::NewDiagnosticsSince(Current.Diagnostics, Earlier->Diagnostics);
			Result.New = New.Num();
			Result.Existing = Current.Diagnostics.Num() - New.Num();
			Result.NotReported = NotReported.Num();
			for (int32 Index = 0; Index < Identities.Num() && !New.IsEmpty(); ++Index)
			{
				Result.bIsNew[Index] = New.RemoveSingleSwap(Identities[Index]) > 0;
			}
			// An error can stop the compiler before it reports the other diagnostics. Without this, they
			// would all count as new after the error is fixed.
			if (bHasError)
			{
				Current.Diagnostics.Append(MoveTemp(NotReported));
			}
		}

		if (Current.Diagnostics.Num() > MaxDiagnosticsPerAsset)
		{
			GBaselines.Remove(AssetPath);
		}
		else
		{
			GBaselines.Add(AssetPath, Current);
		}
		return Result;
	}
}
