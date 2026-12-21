// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPRefusal.h"

namespace
{
	struct FCodeRule
	{
		const TCHAR* ResultCode;
		ETurboMCPRefusal Refusal;
	};

	// docs/design/v2-telemetry-and-friction.md section 4.3. A new ARC02 result code gets a row here
	// when no suffix rule classifies it.
	constexpr FCodeRule ResultCodeRules[] = {
		{ TEXT("invalid_request"),                ETurboMCPRefusal::InvalidArgument },
		{ TEXT("graph_name_required"),            ETurboMCPRefusal::InvalidArgument },
		{ TEXT("pie_active"),                     ETurboMCPRefusal::PlaySession },
		{ TEXT("simulating"),                     ETurboMCPRefusal::PlaySession },
		{ TEXT("unsafe_edit_context"),            ETurboMCPRefusal::UnsafeScope },
		{ TEXT("undo_unavailable"),               ETurboMCPRefusal::UnsafeScope },
		{ TEXT("source_protected"),               ETurboMCPRefusal::UnsafeScope },
		{ TEXT("compile_baseline_required"),      ETurboMCPRefusal::UnsafeScope },
		{ TEXT("compile_in_progress"),            ETurboMCPRefusal::UnsafeScope },
		{ TEXT("busy"),                           ETurboMCPRefusal::UnsafeScope },
		{ TEXT("shutting_down"),                  ETurboMCPRefusal::UnsafeScope },
		{ TEXT("stale_readers"),                  ETurboMCPRefusal::StaleState },
		{ TEXT("target_not_created"),             ETurboMCPRefusal::VerifyFailed },
		{ TEXT("rollback_failed"),                ETurboMCPRefusal::VerifyFailed },
		{ TEXT("constructor_changed_live_state"), ETurboMCPRefusal::VerifyFailed },
		{ TEXT("transaction_already_open"),       ETurboMCPRefusal::EngineError },
		{ TEXT("transaction_not_open"),           ETurboMCPRefusal::EngineError },
	};

	struct FSuffixRule
	{
		const TCHAR* Suffix;
		ETurboMCPRefusal Refusal;
	};

	constexpr FSuffixRule SuffixRules[] = {
		{ TEXT("_missing"),    ETurboMCPRefusal::NotFound },
		{ TEXT("_unresolved"), ETurboMCPRefusal::NotFound },
		{ TEXT("_not_found"),  ETurboMCPRefusal::NotFound },
		{ TEXT("_ambiguous"),  ETurboMCPRefusal::AmbiguousId },
		{ TEXT("_mismatch"),   ETurboMCPRefusal::VerifyFailed },
		{ TEXT("_unverified"), ETurboMCPRefusal::VerifyFailed },
		{ TEXT("_incomplete"), ETurboMCPRefusal::VerifyFailed },
	};

	bool IsTokenChar(TCHAR Character)
	{
		return (Character >= TEXT('a') && Character <= TEXT('z'))
			|| (Character >= TEXT('0') && Character <= TEXT('9'))
			|| Character == TEXT('_');
	}

	/**
	 * The value of one string key of the result line. The scan accepts the raw line and the line inside
	 * the JSON envelope, where each quote is escaped. Both forms put a quote right before the key name.
	 */
	FStringView ReadKey(FStringView Line, FStringView Key)
	{
		for (int32 Index = 0; Index + Key.Len() + 1 < Line.Len(); ++Index)
		{
			if (Line[Index] != TEXT('"') || !Line.Mid(Index + 1, Key.Len()).Equals(Key, ESearchCase::CaseSensitive))
			{
				continue;
			}
			int32 Cursor = Index + 1 + Key.Len();
			if (Line[Cursor] != TEXT('"') && Line[Cursor] != TEXT('\\'))
			{
				continue;
			}
			while (Cursor < Line.Len() && (Line[Cursor] == TEXT('"') || Line[Cursor] == TEXT('\\')
				|| Line[Cursor] == TEXT(':') || Line[Cursor] == TEXT(' ') || Line[Cursor] == TEXT('\t')))
			{
				++Cursor;
			}
			const int32 Start = Cursor;
			while (Cursor < Line.Len() && IsTokenChar(Line[Cursor]))
			{
				++Cursor;
			}
			return Line.Mid(Start, Cursor - Start);
		}
		return FStringView();
	}

	/** The first token of the answer body, before its colon, or an empty view. */
	FStringView FirstToken(const FString& Answer)
	{
		const FStringView Text(Answer);
		int32 Cursor = 0;
		auto SkipSpace = [&Text, &Cursor]()
		{
			while (Cursor < Text.Len() && FChar::IsWhitespace(Text[Cursor]))
			{
				++Cursor;
			}
		};

		SkipSpace();
		if (Cursor < Text.Len() && Text[Cursor] == TEXT('{'))
		{
			// The engine envelope puts the tool text in "returnValue". The search window is short
			// because the key is the first member, condensed or printed with indentation.
			const FStringView EnvelopeKey = TEXTVIEW("\"returnValue\"");
			const int32 KeyAt = Text.Mid(Cursor, 64).Find(EnvelopeKey);
			if (KeyAt == INDEX_NONE)
			{
				return FStringView();
			}
			Cursor += KeyAt + EnvelopeKey.Len();
			SkipSpace();
			if (Cursor >= Text.Len() || Text[Cursor] != TEXT(':'))
			{
				return FStringView();
			}
			++Cursor;
			SkipSpace();
			if (Cursor >= Text.Len() || Text[Cursor] != TEXT('"'))
			{
				return FStringView();
			}
			++Cursor;
		}

		const int32 Start = Cursor;
		while (Cursor < Text.Len() && Cursor - Start < 16 && Text[Cursor] >= TEXT('a') && Text[Cursor] <= TEXT('z'))
		{
			++Cursor;
		}
		if (Cursor == Start || Cursor >= Text.Len() || Text[Cursor] != TEXT(':'))
		{
			return FStringView();
		}
		return Text.Mid(Start, Cursor - Start);
	}
}

namespace TurboMCPRefusal
{
	const TCHAR* ToToken(ETurboMCPRefusal Code)
	{
		switch (Code)
		{
		case ETurboMCPRefusal::None:               return TEXT("none");
		case ETurboMCPRefusal::Policy:             return TEXT("policy");
		case ETurboMCPRefusal::PlaySession:        return TEXT("play_session");
		case ETurboMCPRefusal::ForeignTransaction: return TEXT("foreign_transaction");
		case ETurboMCPRefusal::UnsafeScope:        return TEXT("unsafe_scope");
		case ETurboMCPRefusal::UnknownTool:        return TEXT("unknown_tool");
		case ETurboMCPRefusal::UnknownField:       return TEXT("unknown_field");
		case ETurboMCPRefusal::InvalidArgument:    return TEXT("invalid_argument");
		case ETurboMCPRefusal::NotFound:           return TEXT("not_found");
		case ETurboMCPRefusal::AmbiguousId:        return TEXT("ambiguous_id");
		case ETurboMCPRefusal::StaleState:         return TEXT("stale_state");
		case ETurboMCPRefusal::ReadOnlyFile:       return TEXT("read_only_file");
		case ETurboMCPRefusal::CheckoutRequired:   return TEXT("checkout_required");
		case ETurboMCPRefusal::Budget:             return TEXT("budget");
		case ETurboMCPRefusal::UnsupportedKind:    return TEXT("unsupported_kind");
		case ETurboMCPRefusal::VerifyFailed:       return TEXT("verify_failed");
		case ETurboMCPRefusal::EngineError:        return TEXT("engine_error");
		case ETurboMCPRefusal::Other:              return TEXT("other");
		case ETurboMCPRefusal::Count:              break;
		}
		return TEXT("other");
	}

	bool FromToken(FStringView Token, ETurboMCPRefusal& OutCode)
	{
		for (uint8 Value = 0; Value < static_cast<uint8>(ETurboMCPRefusal::Count); ++Value)
		{
			const ETurboMCPRefusal Code = static_cast<ETurboMCPRefusal>(Value);
			if (Token.Equals(ToToken(Code), ESearchCase::CaseSensitive))
			{
				OutCode = Code;
				return true;
			}
		}
		return false;
	}

	ETurboMCPRefusal FromResultCode(FStringView ResultCode)
	{
		ETurboMCPRefusal Exact = ETurboMCPRefusal::None;
		if (FromToken(ResultCode, Exact) && Exact != ETurboMCPRefusal::None)
		{
			return Exact;
		}
		for (const FCodeRule& Rule : ResultCodeRules)
		{
			if (ResultCode.Equals(Rule.ResultCode, ESearchCase::CaseSensitive))
			{
				return Rule.Refusal;
			}
		}
		for (const FSuffixRule& Rule : SuffixRules)
		{
			if (ResultCode.EndsWith(Rule.Suffix, ESearchCase::CaseSensitive))
			{
				return Rule.Refusal;
			}
		}
		return ETurboMCPRefusal::Other;
	}

	ETurboMCPCallOutcome OutcomeOf(ETurboMCPRefusal Code)
	{
		switch (Code)
		{
		case ETurboMCPRefusal::None:
			return ETurboMCPCallOutcome::Succeeded;
		case ETurboMCPRefusal::Policy:
		case ETurboMCPRefusal::PlaySession:
		case ETurboMCPRefusal::ForeignTransaction:
		case ETurboMCPRefusal::UnsafeScope:
			return ETurboMCPCallOutcome::Blocked;
		default:
			return ETurboMCPCallOutcome::Failed;
		}
	}

	ETurboMCPRefusal FromToolAnswer(const FString& Answer, bool bErrorCarrier)
	{
		// Search from the end: the authoritative line is the last one (ARC02), and a body may quote
		// an older line.
		const int32 Marker = Answer.Find(TEXT("; tmcp-result-v1:"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		if (Marker != INDEX_NONE)
		{
			const FStringView Line = FStringView(Answer).Mid(Marker);
			const FStringView Outcome = ReadKey(Line, TEXTVIEW("outcome"));
			if (Outcome.Equals(TEXT("refused"), ESearchCase::CaseSensitive)
				|| Outcome.Equals(TEXT("failed"), ESearchCase::CaseSensitive))
			{
				ETurboMCPRefusal Code = ETurboMCPRefusal::None;
				if (FromToken(ReadKey(Line, TEXTVIEW("refusal")), Code) && Code != ETurboMCPRefusal::None)
				{
					return Code;
				}
				return FromResultCode(ReadKey(Line, TEXTVIEW("code")));
			}
			if (!Outcome.IsEmpty())
			{
				return ETurboMCPRefusal::None;
			}
		}

		if (bErrorCarrier)
		{
			return ETurboMCPRefusal::EngineError;
		}

		const FStringView Token = FirstToken(Answer);
		if (Token.Equals(TEXT("error"), ESearchCase::CaseSensitive)
			|| Token.Equals(TEXT("refused"), ESearchCase::CaseSensitive)
			|| Token.Equals(TEXT("failed"), ESearchCase::CaseSensitive))
		{
			return ETurboMCPRefusal::Other;
		}
		return ETurboMCPRefusal::None;
	}
}
