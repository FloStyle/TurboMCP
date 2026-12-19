// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// Offline cases for the refusal codes (docs/design/v2-telemetry-and-friction.md section 4). They
// need no asset and no editor state. Tools/test-result-contract.py checks the Python side of the
// same token list.

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Misc/AutomationTest.h"

#include "TurboMCPCallLog.h"
#include "TurboMCPRefusal.h"
#include "TurboMCPResult.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTurboMCPRefusalCodesTest,
	"TurboMCP.Refusal.Codes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPRefusalCodesTest::RunTest(const FString& Parameters)
{
	// Every token parses back to its own code, and no two codes share a token.
	TSet<FString> Seen;
	for (uint8 Value = 0; Value < static_cast<uint8>(ETurboMCPRefusal::Count); ++Value)
	{
		const ETurboMCPRefusal Code = static_cast<ETurboMCPRefusal>(Value);
		const FString Token = TurboMCPRefusal::ToToken(Code);
		ETurboMCPRefusal Parsed = ETurboMCPRefusal::Count;
		TestTrue(FString::Printf(TEXT("token %s parses"), *Token), TurboMCPRefusal::FromToken(Token, Parsed));
		TestTrue(FString::Printf(TEXT("token %s round trips"), *Token), Parsed == Code);
		TestFalse(FString::Printf(TEXT("token %s is unique"), *Token), Seen.Contains(Token));
		Seen.Add(Token);
	}
	ETurboMCPRefusal Unchanged = ETurboMCPRefusal::Budget;
	TestFalse(TEXT("an unknown token does not parse"), TurboMCPRefusal::FromToken(TEXT("pie_was_on"), Unchanged));
	TestTrue(TEXT("a failed parse leaves the output alone"), Unchanged == ETurboMCPRefusal::Budget);
	TestFalse(TEXT("tokens are case-sensitive"), TurboMCPRefusal::FromToken(TEXT("Policy"), Unchanged));

	// Section 4.3: the table, the exact tokens, the suffix rules and the fallback.
	struct FCase { const TCHAR* ResultCode; ETurboMCPRefusal Expected; };
	const FCase Cases[] = {
		{ TEXT("invalid_request"),          ETurboMCPRefusal::InvalidArgument },
		{ TEXT("pie_active"),               ETurboMCPRefusal::PlaySession },
		{ TEXT("foreign_transaction"),      ETurboMCPRefusal::ForeignTransaction },
		{ TEXT("unsafe_edit_context"),      ETurboMCPRefusal::UnsafeScope },
		{ TEXT("compile_baseline_required"),ETurboMCPRefusal::UnsafeScope },
		{ TEXT("stale_readers"),            ETurboMCPRefusal::StaleState },
		{ TEXT("asset_unresolved"),         ETurboMCPRefusal::NotFound },
		{ TEXT("graph_missing"),            ETurboMCPRefusal::NotFound },
		{ TEXT("pin_not_found"),            ETurboMCPRefusal::NotFound },
		{ TEXT("node_ambiguous"),           ETurboMCPRefusal::AmbiguousId },
		{ TEXT("readback_mismatch"),        ETurboMCPRefusal::VerifyFailed },
		{ TEXT("rollback_unverified"),      ETurboMCPRefusal::VerifyFailed },
		{ TEXT("inventory_incomplete"),     ETurboMCPRefusal::VerifyFailed },
		{ TEXT("rollback_failed"),          ETurboMCPRefusal::VerifyFailed },
		{ TEXT("transaction_not_open"),     ETurboMCPRefusal::EngineError },
		{ TEXT("checkout_required"),        ETurboMCPRefusal::CheckoutRequired },
		{ TEXT("budget"),                   ETurboMCPRefusal::Budget },
		{ TEXT("plan_refused"),             ETurboMCPRefusal::Other },
		{ TEXT("none"),                     ETurboMCPRefusal::Other },
		{ TEXT(""),                         ETurboMCPRefusal::Other },
	};
	for (const FCase& Case : Cases)
	{
		TestTrue(FString::Printf(TEXT("result code '%s' classifies"), Case.ResultCode),
			TurboMCPRefusal::FromResultCode(Case.ResultCode) == Case.Expected);
	}

	TestTrue(TEXT("no code succeeds"), TurboMCPRefusal::OutcomeOf(ETurboMCPRefusal::None) == ETurboMCPCallOutcome::Succeeded);
	TestTrue(TEXT("policy blocks"), TurboMCPRefusal::OutcomeOf(ETurboMCPRefusal::Policy) == ETurboMCPCallOutcome::Blocked);
	TestTrue(TEXT("play session blocks"), TurboMCPRefusal::OutcomeOf(ETurboMCPRefusal::PlaySession) == ETurboMCPCallOutcome::Blocked);
	TestTrue(TEXT("foreign transaction blocks"), TurboMCPRefusal::OutcomeOf(ETurboMCPRefusal::ForeignTransaction) == ETurboMCPCallOutcome::Blocked);
	TestTrue(TEXT("unsafe scope blocks"), TurboMCPRefusal::OutcomeOf(ETurboMCPRefusal::UnsafeScope) == ETurboMCPCallOutcome::Blocked);
	TestTrue(TEXT("not found fails"), TurboMCPRefusal::OutcomeOf(ETurboMCPRefusal::NotFound) == ETurboMCPCallOutcome::Failed);
	TestTrue(TEXT("other fails"), TurboMCPRefusal::OutcomeOf(ETurboMCPRefusal::Other) == ETurboMCPCallOutcome::Failed);

	// Section 4.4: the answer as the recorder receives it.
	auto Answer = [](const TCHAR* Text, bool bErrorCarrier = false)
	{
		return TurboMCPRefusal::FromToolAnswer(FString(Text), bErrorCarrier);
	};
	TestTrue(TEXT("a raw refused line uses its code"), Answer(
		TEXT("body\n; tmcp-result-v1: {\"schema\": 1, \"outcome\": \"refused\", \"code\": \"pie_active\", \"changed\": false}"))
		== ETurboMCPRefusal::PlaySession);
	TestTrue(TEXT("an explicit refusal key wins over the code"), Answer(
		TEXT("; tmcp-result-v1: {\"schema\": 1, \"outcome\": \"refused\", \"code\": \"plan_refused\", \"operationId\": \"x\", \"refusal\": \"budget\"}"))
		== ETurboMCPRefusal::Budget);
	TestTrue(TEXT("a successful line is authoritative over an alarming first token"), Answer(
		TEXT("error: quoted prose\n; tmcp-result-v1: {\"schema\": 1, \"outcome\": \"changed\", \"code\": \"ok\"}"))
		== ETurboMCPRefusal::None);
	TestTrue(TEXT("the last line wins over a quoted older line"), Answer(
		TEXT("; tmcp-result-v1: {\"outcome\": \"refused\", \"code\": \"pie_active\"}\n; tmcp-result-v1: {\"outcome\": \"read\", \"code\": \"ok\"}"))
		== ETurboMCPRefusal::None);
	TestTrue(TEXT("an escaped line in the condensed envelope is read"), Answer(
		TEXT("{\"returnValue\":\"error: x\\n; tmcp-result-v1: {\\\"schema\\\": 1, \\\"outcome\\\": \\\"failed\\\", \\\"code\\\": \\\"readback_mismatch\\\"}\"}"))
		== ETurboMCPRefusal::VerifyFailed);
	TestTrue(TEXT("a legacy first token in the printed envelope is other"), Answer(
		TEXT("{\r\n\t\"returnValue\": \"refused: 2 thing(s) this pass will not do\"\r\n}"))
		== ETurboMCPRefusal::Other);
	TestTrue(TEXT("a legacy error token is other"), Answer(TEXT("error: the asset does not resolve")) == ETurboMCPRefusal::Other);
	TestTrue(TEXT("a legacy failed token is other"), Answer(TEXT("  failed: write")) == ETurboMCPRefusal::Other);
	TestTrue(TEXT("unchanged is not a refusal by itself"),
		Answer(TEXT("unchanged: Property already has the requested value.")) == ETurboMCPRefusal::None);
	TestTrue(TEXT("a token inside the body is ignored"), Answer(TEXT("ok\nerror: later line")) == ETurboMCPRefusal::None);
	TestTrue(TEXT("an engine error carrier without a line is an engine error"),
		Answer(TEXT("Function \"X\": could not convert return value to JSON."), true) == ETurboMCPRefusal::EngineError);
	TestTrue(TEXT("an empty answer has no code"), Answer(TEXT("")) == ETurboMCPRefusal::None);

	// The argument hash that the Python reader recomputes: first 8 bytes of SHA-1 of the UTF-8 text.
	TestTrue(TEXT("hash of an empty text"), FTurboMCPCallLog::HashArguments(FString()) == 0xda39a3ee5e6b4b0dull);
	TestTrue(TEXT("hash of 'abc'"), FTurboMCPCallLog::HashArguments(TEXT("abc")) == 0xa9993e364706816aull);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTurboMCPResultRefusalKeyTest,
	"TurboMCP.Result.RefusalKey",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPResultRefusalKeyTest::RunTest(const FString& Parameters)
{
	FTurboMCPResult Result;
	Result.OperationId = TEXT("test-op");
	Result.Outcome = ETurboMCPResultOutcome::Refused;
	Result.Code = TEXT("stale_readers");
	TestTrue(TEXT("a refused line derives its refusal from the code"),
		Result.RenderLine().EndsWith(TEXT("\"operationId\": \"test-op\", \"refusal\": \"stale_state\"}")));

	Result.Refusal = ETurboMCPRefusal::CheckoutRequired;
	TestTrue(TEXT("an explicit refusal wins"), Result.RenderLine().Contains(TEXT("\"refusal\": \"checkout_required\"")));

	Result.Outcome = ETurboMCPResultOutcome::Failed;
	Result.Refusal = ETurboMCPRefusal::None;
	Result.Code = TEXT("something_new");
	TestTrue(TEXT("a failed line with an unknown code says other"), Result.RenderLine().Contains(TEXT("\"refusal\": \"other\"")));

	Result.Outcome = ETurboMCPResultOutcome::Read;
	Result.Code = TEXT("ok");
	TestFalse(TEXT("a read line has no refusal key"), Result.RenderLine().Contains(TEXT("\"refusal\"")));

	Result.Outcome = ETurboMCPResultOutcome::Partial;
	TestFalse(TEXT("a partial line has no refusal key"), Result.RenderLine().Contains(TEXT("\"refusal\"")));

	// The writer and the reader agree: the rendered line classifies to the same code.
	Result.Outcome = ETurboMCPResultOutcome::Refused;
	Result.Code = TEXT("pie_active");
	TestTrue(TEXT("the recorder reads back the written code"),
		TurboMCPRefusal::FromToolAnswer(Result.AppendTo(TEXT("body")), false) == ETurboMCPRefusal::PlaySession);
	return true;
}

#endif
