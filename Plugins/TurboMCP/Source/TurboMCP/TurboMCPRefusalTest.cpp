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
#include "TurboMCPGraphAppend.h"
#include "TurboMCPGraphPatch.h"
#include "TurboMCPGraphReplace.h"
#include "TurboMCPGraphStructure.h"
#include "TurboMCPGraphSwapCall.h"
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
		{ TEXT("editor_busy"),              ETurboMCPRefusal::UnsafeScope },
		{ TEXT("source_connections_remaining"), ETurboMCPRefusal::VerifyFailed },
		{ TEXT("invalid_value"),            ETurboMCPRefusal::InvalidArgument },
		{ TEXT("stale_inventory_cursor"),   ETurboMCPRefusal::StaleState },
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
	TestTrue(TEXT("a legacy error token classifies its text"), Answer(TEXT("error: the asset does not resolve")) == ETurboMCPRefusal::NotFound);
	TestTrue(TEXT("a legacy error token without a known phrase is other"), Answer(TEXT("error: query refused")) == ETurboMCPRefusal::Other);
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTurboMCPRefusalTextTest,
	"TurboMCP.Refusal.Text",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPRefusalTextTest::RunTest(const FString& Parameters)
{
	// Each answer is a fixed refusal text of a tool. None gives other. A new refusal text needs a row in TextRules.
	struct FCase { const TCHAR* Answer; ETurboMCPRefusal Expected; };
	const FCase Cases[] = {
		{ TEXT("error: no tool named 'ReadTurboMCPNope'"), ETurboMCPRefusal::UnknownTool },
		{ TEXT("unchanged\nrefused: operation 2 has unknown or case-duplicate field 'pin'"), ETurboMCPRefusal::UnknownField },
		{ TEXT("error: save refused while an editor transaction is active. Finish the batch and verify its outcome, then save separately."), ETurboMCPRefusal::ForeignTransaction },
		{ TEXT("error: Requires an idle editor outside PIE and active transactions. Nothing removed."), ETurboMCPRefusal::UnsafeScope },
		{ TEXT("error: Asset Registry discovery is still running. Retry when discovery finishes."), ETurboMCPRefusal::UnsafeScope },
		{ TEXT("error: Compile the defining Blueprint successfully before renaming its function."), ETurboMCPRefusal::UnsafeScope },
		{ TEXT("unchanged\nrefused: The package file is read-only, so the delete cannot remove it. Check out the asset first."), ETurboMCPRefusal::ReadOnlyFile },
		{ TEXT("unchanged\nrefused: Source-control state does not permit a checked deletion. Resolve it before previewing again."), ETurboMCPRefusal::CheckoutRequired },
		{ TEXT("error: Confirmation is missing or stale. Preview again and copy its confirm token; nothing removed."), ETurboMCPRefusal::StaleState },
		{ TEXT("error: graph read changed since the previous page; restart with Offset=0 and empty Revision"), ETurboMCPRefusal::StaleState },
		{ TEXT("error: Rename verification failed; declarations and graph baseline restored. Nothing saved."), ETurboMCPRefusal::VerifyFailed },
		{ TEXT("failed: 2 stored value(s) differ from the request after the editor notification. Text"), ETurboMCPRefusal::VerifyFailed },
		{ TEXT("error: Unreal did not duplicate the asset. "), ETurboMCPRefusal::EngineError },
		{ TEXT("error: 'BP_Item' fits 3 assets and so cannot be resolved. [/Game/A.BP_Item] Pass one full path from the list above instead."), ETurboMCPRefusal::AmbiguousId },
		{ TEXT("error: node key is ambiguous in this graph. Use more GUID digits or a full node ID from ReadTurboMCPNodeFind."), ETurboMCPRefusal::AmbiguousId },
		{ TEXT("error: BP_X has no graph named 'Foo'. Its graphs are: EventGraph"), ETurboMCPRefusal::NotFound },
		{ TEXT("error: Widget not found. Use ReadTurboMCPWidgetTree for its exact designer object name."), ETurboMCPRefusal::NotFound },
		{ TEXT("error: M_Base is not a Material Instance Constant."), ETurboMCPRefusal::UnsupportedKind },
		{ TEXT("error: DT_Items is a Blueprint, and only DataTables can be described by this tool."), ETurboMCPRefusal::UnsupportedKind },
		{ TEXT("error: 12 assets given, and one call handles at most 10. Split the list."), ETurboMCPRefusal::Budget },
		{ TEXT("error: a reference record exceeds the response budget. Try compact mode or omit root chains."), ETurboMCPRefusal::Budget },
		{ TEXT("error: no asset given. Pass a Blueprint path."), ETurboMCPRefusal::InvalidArgument },
		{ TEXT("error: Offset must be nonnegative and Limit must be between 1 and 80"), ETurboMCPRefusal::InvalidArgument },
		{ TEXT("error: 'huge' is not a detail level. Accepted: summary, full."), ETurboMCPRefusal::InvalidArgument },
		{ TEXT("error: NewName conflicts with an existing widget, Blueprint member or reserved name. Choose an unused identifier."), ETurboMCPRefusal::InvalidArgument },
		{ TEXT("error: capture render target unavailable"), ETurboMCPRefusal::EngineError },
		{ TEXT("unchanged: refused; the node marks this pin's default read-only; use a supported connection"), ETurboMCPRefusal::UnsupportedKind },
		{ TEXT("{\"returnValue\": \"unchanged\\nrefused: GraphName is required; use an explicit graph name\"}"), ETurboMCPRefusal::InvalidArgument },
		{ TEXT("{\"returnValue\":\"error: no asset named 'X'.\\nsecond line: the asset is ambiguous\"}"), ETurboMCPRefusal::NotFound },
		{ TEXT("REFUSED: Queries require empty Confirmation."), ETurboMCPRefusal::InvalidArgument },
		{ TEXT("FAILED: the reader K this plan would retarget no longer exists, so the edit was submitted for undo."), ETurboMCPRefusal::StaleState },
		{ TEXT("error: a play in editor session is running or queued, and saving during play is refused (D-34)."), ETurboMCPRefusal::PlaySession },
		{ TEXT("error: unchanged: graph copy could not acquire an owned undo record"), ETurboMCPRefusal::UnsafeScope },
		// A name must not decide the code.
		{ TEXT("error: no asset named 'BP_Stale'."), ETurboMCPRefusal::NotFound },
		{ TEXT("error: no asset named 'Bob's idle editor'."), ETurboMCPRefusal::NotFound },
		{ TEXT("error: no asset named \"Undo Is Unavailable\"."), ETurboMCPRefusal::NotFound },
		{ TEXT("{\"returnValue\":\"error: no asset named \\\"BP_Stale\\\".\"}"), ETurboMCPRefusal::NotFound },
		{ TEXT("error: /Game/Stale/BP_Timeout.BP_Timeout is not a Blueprint."), ETurboMCPRefusal::UnsupportedKind },
		{ TEXT("error: the node's pin 'compiling' was not found"), ETurboMCPRefusal::NotFound },
		{ TEXT("error: an unclosed 'quote is stale"), ETurboMCPRefusal::StaleState },
	};
	for (const FCase& Case : Cases)
	{
		const ETurboMCPRefusal Code = TurboMCPRefusal::FromToolAnswer(FString(Case.Answer), false);
		TestTrue(FString::Printf(TEXT("'%s' gives %s, not %s"), Case.Answer, TurboMCPRefusal::ToToken(Case.Expected),
			TurboMCPRefusal::ToToken(Code)), Code == Case.Expected);
	}

	// The rule reads the first line only, and a bare `unchanged:` is never a refusal.
	TestTrue(TEXT("a phrase on the second line does not count"),
		TurboMCPRefusal::FromRefusalText(TEXT(" no idea\nthe asset is ambiguous")) == ETurboMCPRefusal::Other);
	TestTrue(TEXT("the match ignores case"),
		TurboMCPRefusal::FromRefusalText(TEXT(" WIDGET NOT FOUND")) == ETurboMCPRefusal::NotFound);
	TestTrue(TEXT("a phrase after 512 characters does not count"),
		TurboMCPRefusal::FromRefusalText(FString::ChrN(520, TEXT('x')) + TEXT(" not found")) == ETurboMCPRefusal::Other);
	TestTrue(TEXT("a no-op unchanged answer has no code"),
		TurboMCPRefusal::FromToolAnswer(TEXT("unchanged: Property already has the requested value."), false) == ETurboMCPRefusal::None);
	TestTrue(TEXT("unchanged then another word has no code"),
		TurboMCPRefusal::FromToolAnswer(TEXT("unchanged\nread: 3 nodes"), false) == ETurboMCPRefusal::None);
	TestTrue(TEXT("unchanged: refusedx is not the refused token"),
		TurboMCPRefusal::FromToolAnswer(TEXT("unchanged: refusedx"), false) == ETurboMCPRefusal::None);
	TestTrue(TEXT("unchanged: refusedX is not the refused token"),
		TurboMCPRefusal::FromToolAnswer(TEXT("unchanged: refusedX"), false) == ETurboMCPRefusal::None);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTurboMCPRefusalAnswerTest,
	"TurboMCP.Refusal.Answers",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTurboMCPRefusalAnswerTest::RunTest(const FString& Parameters)
{
	const FString Body = TEXT("unchanged: box K does not fit.");
	const FString Refused = TurboMCPRefuse(ETurboMCPRefusal::NotFound, Body);
	TestTrue(TEXT("a refused answer keeps its text first"), Refused.StartsWith(Body + TEXT("\n; tmcp-result-v1: ")));
	TestTrue(TEXT("a refused answer states that nothing changed"),
		Refused.Contains(TEXT("\"outcome\": \"refused\", \"code\": \"not_found\", \"changed\": false")));
	TestTrue(TEXT("the recorder reads the refused code"),
		TurboMCPRefusal::FromToolAnswer(Refused, false) == ETurboMCPRefusal::NotFound);
	// A result line that a body quotes is not the result of the call.
	auto Envelope = [](const FString& Text)
	{
		return TEXT("{\"returnValue\":\"") + Text.ReplaceCharWithEscapedChar() + TEXT("\"}");
	};
	const FString ReadLine = TEXT("; tmcp-result-v1: {\"schema\": 1, \"outcome\": \"read\", \"code\": \"ok\"}");
	const struct { const TCHAR* What; FString Answer; ETurboMCPRefusal Expected; } Quoted[] = {
		{ TEXT("a quoted line before more text"), TEXT("read: the log\n") + Refused + TEXT("\n3 records"), ETurboMCPRefusal::None },
		{ TEXT("a quoted line in the middle of the last line"), TEXT("read: the log\n  result: ") + Refused.Replace(TEXT("\n"), TEXT("\\n")), ETurboMCPRefusal::None },
		{ TEXT("a quoted line before the real line"), TEXT("read: the log\n") + Refused + TEXT("\n") + ReadLine, ETurboMCPRefusal::None },
		{ TEXT("an error after a quoted success line"), TEXT("error: no asset named 'X'.\n") + ReadLine + TEXT("\nmore"), ETurboMCPRefusal::NotFound },
		{ TEXT("a line with blank lines after it"), Refused + TEXT("\n\n"), ETurboMCPRefusal::NotFound } };
	for (const auto& Case : Quoted)
	{
		TestTrue(Case.What, TurboMCPRefusal::FromToolAnswer(Case.Answer, false) == Case.Expected);
		TestTrue(FString(Case.What) + TEXT(" in the envelope"),
			TurboMCPRefusal::FromToolAnswer(Envelope(Case.Answer), false) == Case.Expected);
	}
	TestTrue(TEXT("the envelope keeps the code of the last line"),
		TurboMCPRefusal::FromToolAnswer(Envelope(Refused), false) == ETurboMCPRefusal::NotFound);
	TestTrue(TEXT("a result line alone is a result"),
		TurboMCPRefusal::FromToolAnswer(Envelope(ReadLine), false) == ETurboMCPRefusal::None);
	TestTrue(TEXT("an error prefix keeps the code"),
		TurboMCPRefusal::FromToolAnswer(TEXT("error: ") + Refused, false) == ETurboMCPRefusal::NotFound);
	const FString Partial = TurboMCPPartial(ETurboMCPRefusal::Budget, TEXT("partial: half of it."), /*bChanged=*/true);
	TestTrue(TEXT("a partial answer gives its code and is not complete"),
		Partial.StartsWith(TEXT("partial: half of it.\n; tmcp-result-v1: "))
		&& Partial.Contains(TEXT("\"outcome\": \"partial\", \"code\": \"budget\", \"changed\": true"))
		&& Partial.Contains(TEXT("\"complete\": false")));
	TestTrue(TEXT("the recorder counts no refusal for a partial answer"),
		TurboMCPRefusal::FromToolAnswer(Partial, false) == ETurboMCPRefusal::None);
	const FString Restored = TurboMCPFail(ETurboMCPRefusal::VerifyFailed, Body, ETurboMCPResultRollback::Complete);
	TestTrue(TEXT("a verified rollback changed nothing"),
		Restored.Contains(TEXT("\"outcome\": \"failed\"")) && Restored.Contains(TEXT("\"changed\": false"))
		&& Restored.Contains(TEXT("\"rollback\": \"complete\"")));
	const FString Unknown = TurboMCPFail(ETurboMCPRefusal::VerifyFailed, Body, ETurboMCPResultRollback::Failed);
	TestTrue(TEXT("a failed rollback leaves the change unknown"),
		Unknown.Contains(TEXT("\"changed\": null")) && Unknown.Contains(TEXT("\"rollback\": \"failed\"")));
	TestTrue(TEXT("the recorder reads the failed code"),
		TurboMCPRefusal::FromToolAnswer(Unknown, false) == ETurboMCPRefusal::VerifyFailed);

	// A refused plan of each graph tool gives the code of its first reason, whatever its first line is.
	const FString Reason = TEXT("line 2: the link's source pin 'BP_Stale' does not exist");
	auto CheckPlan = [this](const TCHAR* What, const FString& Answer, ETurboMCPRefusal Expected)
	{
		const ETurboMCPRefusal Code = TurboMCPRefusal::FromToolAnswer(Answer, false);
		TestTrue(FString::Printf(TEXT("%s gives %s, not %s"), What, TurboMCPRefusal::ToToken(Expected),
			TurboMCPRefusal::ToToken(Code)), Code == Expected);
	};
	FTurboMCPGraphAppend::FPlan Append;
	Append.Refusals = { Reason, TEXT("line 3: the asset is ambiguous") };
	CheckPlan(TEXT("GraphAppend"), FTurboMCPGraphAppend::RenderPreview(Append), ETurboMCPRefusal::NotFound);
	FTurboMCPGraphPatch::FPlan Patch;
	Patch.Append = Append;
	CheckPlan(TEXT("GraphPatch"), FTurboMCPGraphPatch::RenderPreview(Patch), ETurboMCPRefusal::NotFound);
	FTurboMCPGraphReplace::FPlan Replace;
	FString ReplaceError;
	TestTrue(TEXT("a text without a header gives a refused replacement plan"),
		FTurboMCPGraphReplace::Plan(FString(), FString(), TEXT("legacy"), Replace, ReplaceError));
	CheckPlan(TEXT("GraphReplace"), FTurboMCPGraphReplace::RenderPreview(Replace), ETurboMCPRefusal::InvalidArgument);
	FTurboMCPGraphSwapCall::FPlan Swap;
	Swap.Refusals = { Reason };
	CheckPlan(TEXT("GraphSwapCall"), FTurboMCPGraphSwapCall::RenderPreview(Swap), ETurboMCPRefusal::NotFound);
	FTurboMCPGraphStructure::FPlan Structure;
	CheckPlan(TEXT("an accepted GraphCopy preview"), FTurboMCPGraphStructure::RenderPreview(Structure), ETurboMCPRefusal::None);
	Structure.Missing.AddDefaulted();
	CheckPlan(TEXT("GraphCopy with a missing member"), FTurboMCPGraphStructure::RenderPreview(Structure), ETurboMCPRefusal::NotFound);
	Structure.Refusals = { TEXT("source and destination resolve to the same graph; choose a different destination graph") };
	CheckPlan(TEXT("GraphCopy"), FTurboMCPGraphStructure::RenderPreview(Structure), ETurboMCPRefusal::InvalidArgument);
	return true;
}

#endif
