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
		{ TEXT("compile_required"),               ETurboMCPRefusal::UnsafeScope },
		{ TEXT("editor_busy"),                    ETurboMCPRefusal::UnsafeScope },
		{ TEXT("editor_not_idle"),                ETurboMCPRefusal::UnsafeScope },
		{ TEXT("registry_busy"),                  ETurboMCPRefusal::UnsafeScope },
		{ TEXT("source_connections_remaining"),   ETurboMCPRefusal::VerifyFailed },
		{ TEXT("connection_refused"),             ETurboMCPRefusal::EngineError },
		{ TEXT("inventory_registry_failed"),      ETurboMCPRefusal::EngineError },
		{ TEXT("widget_replace_unsafe"),          ETurboMCPRefusal::UnsafeScope },
		{ TEXT("widget_class_incompatible"),      ETurboMCPRefusal::UnsupportedKind },
	};

	/** A rule on the start or the end of a result code. */
	struct FAffixRule
	{
		const TCHAR* Text;
		ETurboMCPRefusal Refusal;
	};

	constexpr FAffixRule PrefixRules[] = {
		{ TEXT("invalid_"), ETurboMCPRefusal::InvalidArgument },
		{ TEXT("stale_"),   ETurboMCPRefusal::StaleState },
	};

	constexpr FAffixRule SuffixRules[] = {
		{ TEXT("_missing"),    ETurboMCPRefusal::NotFound },
		{ TEXT("_unresolved"), ETurboMCPRefusal::NotFound },
		{ TEXT("_not_found"),  ETurboMCPRefusal::NotFound },
		{ TEXT("_ambiguous"),  ETurboMCPRefusal::AmbiguousId },
		{ TEXT("_mismatch"),   ETurboMCPRefusal::VerifyFailed },
		{ TEXT("_unverified"), ETurboMCPRefusal::VerifyFailed },
		{ TEXT("_incomplete"), ETurboMCPRefusal::VerifyFailed },
	};

	struct FTextRule
	{
		ETurboMCPRefusal Refusal;
		const TCHAR* Phrase;
	};

	/**
	 * Phrase rows for a refusal without a result line. The first phrase found decides, so a specific phrase
	 * comes before a general one: "idle editor" before "requires". A phrase is lowercase ASCII.
	 * Tools/friction-report.py holds the same rows in the same order.
	 */
	constexpr FTextRule TextRules[] = {
		{ ETurboMCPRefusal::UnknownTool, TEXT("no tool named") },
		{ ETurboMCPRefusal::UnknownTool, TEXT("no available tool named") },
		{ ETurboMCPRefusal::UnknownTool, TEXT("unknown tool") },
		{ ETurboMCPRefusal::UnknownTool, TEXT("no policy entry") },
		{ ETurboMCPRefusal::UnknownField, TEXT("unknown field") },
		{ ETurboMCPRefusal::UnknownField, TEXT("unknown query field") },
		{ ETurboMCPRefusal::UnknownField, TEXT("unknown or case-duplicate field") },
		{ ETurboMCPRefusal::UnknownField, TEXT("unknown or output-only parameter") },
		{ ETurboMCPRefusal::UnknownField, TEXT("option:") },
		{ ETurboMCPRefusal::AmbiguousId, TEXT("matches more than one") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("while connected") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("rejected the literal") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("are supported") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("default read-only") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("not literal defaults") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("is orphaned") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("compiling") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("undo unavailable") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("undo is unavailable") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("transaction unavailable") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("acquire an owned") },
		{ ETurboMCPRefusal::ForeignTransaction, TEXT("editor transaction is active") },
		{ ETurboMCPRefusal::PlaySession, TEXT("during a play session") },
		{ ETurboMCPRefusal::PlaySession, TEXT("session is running or queued") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("idle editor") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("blocked for this editor session") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("undo capture of the host") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("discovery is still running") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("still scanning") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("game thread") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("not initialized") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("prevent deletion") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("references remain") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("did not finish") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("unsaved changes") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("tool-held input") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("active tool input") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("wait for") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("close the asset editor") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("compile the") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("compile successfully") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("compile and") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("live world object") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("is referenced by") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("is used by") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("references this function") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("overrides this function") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("dependent map") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("manual dependency review") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("cannot classify") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("cannot safely") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("inconsistent") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("would remove") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("would cross") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("would overlap") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("would create") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("would redirect") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("would change") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("would move") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("would split") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("would leave") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("would partially") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("must retain") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("is disabled") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("rendering editor") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("not available yet") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("is not ready") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("is inactive") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("an editor is required") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("requires exactly one live") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("requires exactly one local player") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("no mapped input device") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("belongs to another pie") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("outside the pie viewport") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("focus is required") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("visible geometry") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("already has player input") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("cannot work here") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("nothing to render") },
		{ ETurboMCPRefusal::ReadOnlyFile, TEXT("file is read-only") },
		{ ETurboMCPRefusal::ReadOnlyFile, TEXT("is read-only. check out") },
		{ ETurboMCPRefusal::CheckoutRequired, TEXT("check out the asset") },
		{ ETurboMCPRefusal::CheckoutRequired, TEXT("source-control state") },
		{ ETurboMCPRefusal::StaleState, TEXT("stale") },
		{ ETurboMCPRefusal::StaleState, TEXT("preview again") },
		{ ETurboMCPRefusal::StaleState, TEXT("after planning") },
		{ ETurboMCPRefusal::StaleState, TEXT("changed since") },
		{ ETurboMCPRefusal::StaleState, TEXT("changed during") },
		{ ETurboMCPRefusal::StaleState, TEXT("restart at") },
		{ ETurboMCPRefusal::StaleState, TEXT("restart with") },
		{ ETurboMCPRefusal::StaleState, TEXT("no longer") },
		{ ETurboMCPRefusal::StaleState, TEXT("expired") },
		{ ETurboMCPRefusal::StaleState, TEXT("latest transaction") },
		{ ETurboMCPRefusal::StaleState, TEXT("latest undo entry") },
		{ ETurboMCPRefusal::StaleState, TEXT("disappeared") },
		{ ETurboMCPRefusal::StaleState, TEXT("became occupied") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("unrelated") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("verification failed") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("failed verification") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("did not confirm") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("not verified") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("rollback") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("checks failed") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("not all applied") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("read-back") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("readback") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("differ from the request") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("changed live state") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("changed the requested name") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("inspect target") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("inspect the target") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("did not change") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("cannot recheck") },
		{ ETurboMCPRefusal::EngineError, TEXT("unreal refused") },
		{ ETurboMCPRefusal::EngineError, TEXT("unreal did not") },
		{ ETurboMCPRefusal::EngineError, TEXT("could not reserve") },
		{ ETurboMCPRefusal::EngineError, TEXT("did not contain") },
		{ ETurboMCPRefusal::EngineError, TEXT("not in an on-screen") },
		{ ETurboMCPRefusal::AmbiguousId, TEXT("ambiguous") },
		{ ETurboMCPRefusal::AmbiguousId, TEXT("and so cannot be resolved") },
		{ ETurboMCPRefusal::AmbiguousId, TEXT("matches multiple") },
		{ ETurboMCPRefusal::AmbiguousId, TEXT("more than one runtime") },
		{ ETurboMCPRefusal::AmbiguousId, TEXT("in more than one") },
		{ ETurboMCPRefusal::AmbiguousId, TEXT("resolve uniquely") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("must contain only") },
		{ ETurboMCPRefusal::NotFound, TEXT("not found") },
		{ ETurboMCPRefusal::NotFound, TEXT("does not resolve") },
		{ ETurboMCPRefusal::NotFound, TEXT("did not resolve") },
		{ ETurboMCPRefusal::NotFound, TEXT("could not be found") },
		{ ETurboMCPRefusal::NotFound, TEXT("could not be loaded") },
		{ ETurboMCPRefusal::NotFound, TEXT("could not load") },
		{ ETurboMCPRefusal::NotFound, TEXT("cannot load") },
		{ ETurboMCPRefusal::NotFound, TEXT("did not load") },
		{ ETurboMCPRefusal::NotFound, TEXT("is missing") },
		{ ETurboMCPRefusal::NotFound, TEXT("missing or") },
		{ ETurboMCPRefusal::NotFound, TEXT("has no authored graph") },
		{ ETurboMCPRefusal::NotFound, TEXT("has no widget named") },
		{ ETurboMCPRefusal::NotFound, TEXT("has no indexed asset") },
		{ ETurboMCPRefusal::NotFound, TEXT("has no node to") },
		{ ETurboMCPRefusal::NotFound, TEXT("no graph named") },
		{ ETurboMCPRefusal::NotFound, TEXT("no graph matches") },
		{ ETurboMCPRefusal::NotFound, TEXT("no graph in") },
		{ ETurboMCPRefusal::NotFound, TEXT("no node in") },
		{ ETurboMCPRefusal::NotFound, TEXT("no node with") },
		{ ETurboMCPRefusal::NotFound, TEXT("no asset named") },
		{ ETurboMCPRefusal::NotFound, TEXT("no asset is named") },
		{ ETurboMCPRefusal::NotFound, TEXT("no toolset named") },
		{ ETurboMCPRefusal::NotFound, TEXT("no check is named") },
		{ ETurboMCPRefusal::NotFound, TEXT("matches function") },
		{ ETurboMCPRefusal::NotFound, TEXT("no runtime button matches") },
		{ ETurboMCPRefusal::NotFound, TEXT("implemented interface matches") },
		{ ETurboMCPRefusal::NotFound, TEXT("not owned by") },
		{ ETurboMCPRefusal::NotFound, TEXT("not declared by") },
		{ ETurboMCPRefusal::NotFound, TEXT("are not in") },
		{ ETurboMCPRefusal::NotFound, TEXT("asked for box") },
		{ ETurboMCPRefusal::NotFound, TEXT("unknown excluded") },
		{ ETurboMCPRefusal::NotFound, TEXT("no saved package") },
		{ ETurboMCPRefusal::NotFound, TEXT("no undo transaction") },
		{ ETurboMCPRefusal::NotFound, TEXT("no data table") },
		{ ETurboMCPRefusal::NotFound, TEXT("no blueprint to") },
		{ ETurboMCPRefusal::NotFound, TEXT("no editor opened") },
		{ ETurboMCPRefusal::NotFound, TEXT("not in the asset registry") },
		{ ETurboMCPRefusal::NotFound, TEXT("has no pin named") },
		{ ETurboMCPRefusal::NotFound, TEXT("unknown output") },
		{ ETurboMCPRefusal::NotFound, TEXT("does not identify") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("not supported") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("unsupported") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("not implemented") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("does not support") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("supported only") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("supports blueprint") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("supports saved") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("supports materials") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("currently supports") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("not a blueprint") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("is not a widget blueprint") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("not a material") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("is not a texture") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("not a datatable") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("not a user-defined struct") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("and only") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("a variable can be") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("these readers take") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("can only") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("cannot be made const") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("calls a non-const") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("cannot contain") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("not removable here") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("is read-only here") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("cannot be renamed") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("has no editable") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("has no row struct") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("has no widget tree") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("has no material") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("has no schema") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("has no package") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("has no usable package") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("has no parent slot") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("has no free child slot") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("has no function graphs") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("has no graphs") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("has no flow nodes") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("cannot accept a child") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("contains authored logic") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("class differs") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("signatures differ") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("has designer bindings") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("has explicit navigation") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("references a widget outside") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("different type or default") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("must derive from") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("must be a widget blueprint") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("must be widget blueprints") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("must be a concrete") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("must be a blueprint") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("is not a registered") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("exactly one entry") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("no entry node") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("choose a blueprint-owned") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("use an executable blueprint") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("select a successfully") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("select an owned") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("does not perform") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("support this tool") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("has no stable") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("only saved assets") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("their own asset types") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("incompatible") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("cannot be constructed") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("cycle") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("cyclic") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("repair it") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("repair them") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("not eligible") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("is not an editor kind") },
		{ ETurboMCPRefusal::Budget, TEXT("budget") },
		{ ETurboMCPRefusal::Budget, TEXT("output limit") },
		{ ETurboMCPRefusal::Budget, TEXT("split the list") },
		{ ETurboMCPRefusal::Budget, TEXT("-seed limit") },
		{ ETurboMCPRefusal::Budget, TEXT("zoom range") },
		{ ETurboMCPRefusal::Budget, TEXT("minimum canvas zoom") },
		{ ETurboMCPRefusal::Budget, TEXT("minimum zoom") },
		{ ETurboMCPRefusal::Budget, TEXT("edge limit") },
		{ ETurboMCPRefusal::Budget, TEXT("direct candidate packages") },
		{ ETurboMCPRefusal::Budget, TEXT("packages refer directly") },
		{ ETurboMCPRefusal::Budget, TEXT("do not fit") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("must be") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("must contain") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("must name") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("must equal") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("must have") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("must not") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("must omit") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("must resolve") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("must exist") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("must exactly") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("must identify") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("must list") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("must form") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("must keep") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("may contain only") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("accepts only") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("accepts action") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("invalid") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("malformed") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("required") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("requires") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("require ") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("needs") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("is not a ") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("is not an ") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("is not something") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("is neither") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("cannot be a ") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("cannot be an ") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("cannot be combined") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("cannot be moved") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("conflict") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("collides") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("collision") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("already") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("also belongs") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("duplicate") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("repeat") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("more than once") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("twice") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("exceed") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("is too long") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("is limited to") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("oversized") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("overflow") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("outside") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("nonnegative") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("given") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("unterminated") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("unbalanced") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("never closed") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("is not closed") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("expected") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("no `=`") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("has no ':'") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("has no type") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("has no name") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("has a value and no field") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("names no row") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("but names none") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("fields are") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("belongs to target") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("specify ") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("supply ") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("provide ") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("leave asset empty") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("use toolname") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("pass an explicit") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("was named") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("was provided") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("nothing to do") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("is empty") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("empty entry") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("blank entry") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("contains an empty") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("may descend") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("may traverse") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("at most") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("not valid json") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("pass execution=allow") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("not finite") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("is not parameter") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("is bound to the editor") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("does not start with") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("does not say") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("not both") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("accept exact") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("use one exact") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("no operations") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("cannot connect") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("wrong json type") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("has no asset name") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("does not belong") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("no mounted") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("has to ") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("without `=`") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("has no value") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("has no class") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("has no path") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("no outputs selected") },
		{ ETurboMCPRefusal::EngineError, TEXT("could not ") },
		{ ETurboMCPRefusal::EngineError, TEXT("write failed") },
		{ ETurboMCPRefusal::EngineError, TEXT("failed after") },
		{ ETurboMCPRefusal::EngineError, TEXT("copy failed") },
		{ ETurboMCPRefusal::EngineError, TEXT("growth failed") },
		{ ETurboMCPRefusal::EngineError, TEXT("promotion failed") },
		{ ETurboMCPRefusal::EngineError, TEXT("mapping failed") },
		{ ETurboMCPRefusal::EngineError, TEXT("migration failed") },
		{ ETurboMCPRefusal::EngineError, TEXT("migration lost") },
		{ ETurboMCPRefusal::EngineError, TEXT("unavailable") },
		{ ETurboMCPRefusal::EngineError, TEXT("is not available") },
		{ ETurboMCPRefusal::EngineError, TEXT("no active top-level") },
		{ ETurboMCPRefusal::EngineError, TEXT("editor refused") },
		{ ETurboMCPRefusal::EngineError, TEXT("creator refused") },
		{ ETurboMCPRefusal::EngineError, TEXT("creator returned nothing") },
		{ ETurboMCPRefusal::EngineError, TEXT("schema refused") },
		{ ETurboMCPRefusal::EngineError, TEXT("graph refused") },
		{ ETurboMCPRefusal::EngineError, TEXT("did not open") },
		{ ETurboMCPRefusal::EngineError, TEXT("gave no") },
		{ ETurboMCPRefusal::EngineError, TEXT("no usable geometry") },
		{ ETurboMCPRefusal::EngineError, TEXT("no measurable") },
		{ ETurboMCPRefusal::EngineError, TEXT("no measured bounds") },
		{ ETurboMCPRefusal::EngineError, TEXT("scan is incomplete") },
		{ ETurboMCPRefusal::EngineError, TEXT("has no native") },
		{ ETurboMCPRefusal::EngineError, TEXT("did not accept") },
		{ ETurboMCPRefusal::EngineError, TEXT("did not allocate") },
		{ ETurboMCPRefusal::EngineError, TEXT("did not retain") },
		{ ETurboMCPRefusal::EngineError, TEXT("panel reports no") },
		{ ETurboMCPRefusal::EngineError, TEXT("not rendering") },
		{ ETurboMCPRefusal::EngineError, TEXT("cannot render") },
		{ ETurboMCPRefusal::EngineError, TEXT("did not answer") },
		{ ETurboMCPRefusal::EngineError, TEXT("would not parse") },
		{ ETurboMCPRefusal::EngineError, TEXT("reported no pins") },
		{ ETurboMCPRefusal::EngineError, TEXT("flat colour") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("cannot be compiled") },
		{ ETurboMCPRefusal::EngineError, TEXT("mounted filename") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("no confirmed") },
		// Reasons of plans. A plan keeps its refusals as text, so its answer reads the code here.
		{ ETurboMCPRefusal::InvalidArgument, TEXT("names no node, and patch") },
		{ ETurboMCPRefusal::AmbiguousId, TEXT("will not guess") },
		{ ETurboMCPRefusal::AmbiguousId, TEXT("differ only in letter case") },
		{ ETurboMCPRefusal::StaleState, TEXT("any more") },
		{ ETurboMCPRefusal::StaleState, TEXT("at apply time") },
		{ ETurboMCPRefusal::StaleState, TEXT("between the plan and the apply") },
		{ ETurboMCPRefusal::NotFound, TEXT("names no node") },
		{ ETurboMCPRefusal::NotFound, TEXT("does not exist") },
		{ ETurboMCPRefusal::NotFound, TEXT("has no unique") },
		{ ETurboMCPRefusal::NotFound, TEXT("own keys look like") },
		{ ETurboMCPRefusal::NotFound, TEXT("is absent at") },
		{ ETurboMCPRefusal::NotFound, TEXT("matched nothing") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("refused rather than mutated") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("cannot accept a literal") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("no complete edit export") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("cannot be copied") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("latent") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("no compatible") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("not a uk2node") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("is not usable here") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("not a call node") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("cannot create ") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("reader-only") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("no preceding node form") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("remove the comment to create") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("writes no pin value") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("describes no existing node") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("before the first form") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("both a literal and a link") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("replaces the link") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("schema refuses") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("does not match the selected graph") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("without an explicit deletion") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("omitted input") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("to the same graph") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("use a function identifier") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("an unselected node") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("no external input or output") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("merges two source pins") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("refuses default") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("not writable") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("escape") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("not a wire") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("empty node or pin") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("no words to match") },
		{ ETurboMCPRefusal::EngineError, TEXT("did not make the link") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("protected from deletion") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("blocked by") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("does not fit") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("coordinate range") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("in 64 bits") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("placement refused") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("owned child objects after") },
		{ ETurboMCPRefusal::InvalidArgument, TEXT("use numeric property text") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("select an existing data asset") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("out of scope for this tool") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("need manual inspection") },
		{ ETurboMCPRefusal::UnsupportedKind, TEXT("structural blueprint changes") },
		{ ETurboMCPRefusal::NotFound, TEXT("has no owned child") },
		{ ETurboMCPRefusal::NotFound, TEXT("has no comment box") },
		{ ETurboMCPRefusal::NotFound, TEXT("owner is unresolved") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("cannot be inspected yet") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("no representable position") },
		{ ETurboMCPRefusal::EngineError, TEXT("default cannot be read") },
		{ ETurboMCPRefusal::EngineError, TEXT("did not produce an execution") },
		{ ETurboMCPRefusal::EngineError, TEXT("cannot parse") },
		{ ETurboMCPRefusal::StaleState, TEXT("changed before") },
		{ ETurboMCPRefusal::UnsafeScope, TEXT("offset is too large") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("no path from") },
		{ ETurboMCPRefusal::VerifyFailed, TEXT("preflight refused") },
	};

	/** The length of the first line that the text rules read. A phrase after it does not count. */
	constexpr int32 MaxRefusalTextChars = 512;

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

	/** A word of at most 16 letters at `Cursor`. `Cursor` moves past the word. */
	FStringView ReadWord(FStringView Text, int32& Cursor)
	{
		const int32 Start = Cursor;
		while (Cursor < Text.Len() && Cursor - Start < 16 && FChar::IsAlpha(Text[Cursor]))
		{
			++Cursor;
		}
		return Text.Mid(Start, Cursor - Start);
	}

	/** Moves `Cursor` past one line break, raw or escaped inside the envelope. False when there is none. */
	bool SkipLineBreak(FStringView Text, int32& Cursor)
	{
		const FStringView Rest = Text.Mid(Cursor);
		for (const FStringView Break : { TEXTVIEW("\r\n"), TEXTVIEW("\n"), TEXTVIEW("\\r\\n"), TEXTVIEW("\\n") })
		{
			if (Rest.StartsWith(Break, ESearchCase::CaseSensitive))
			{
				Cursor += Break.Len();
				return true;
			}
		}
		return false;
	}

	/**
	 * Removes each quoted value and each content path from lowercase `Text`, so a name cannot match a
	 * phrase. An apostrophe inside a word does not start or end a quote.
	 */
	void SkipNames(TCHAR* Text)
	{
		auto IsWord = [](TCHAR Character)
		{
			return (Character >= TEXT('a') && Character <= TEXT('z'))
				|| (Character >= TEXT('0') && Character <= TEXT('9')) || Character == TEXT('_');
		};
		TCHAR* Write = Text;
		TCHAR Previous = TEXT(' ');
		for (const TCHAR* Read = Text; *Read != TEXT('\0'); ++Read)
		{
			const TCHAR Character = *Read;
			const TCHAR* End = nullptr;
			if (Character == TEXT('/') && Previous == TEXT(' '))
			{
				for (End = Read; End[1] != TEXT('\0') && End[1] != TEXT(' '); ++End) {}
			}
			else if (Character == TEXT('"') || (Character == TEXT('\'') && !IsWord(Previous)))
			{
				do
				{
					End = FCString::Strchr((End != nullptr ? End : Read) + 1, Character);
				}
				while (End != nullptr && Character == TEXT('\'') && IsWord(End[1]));
			}
			Previous = Character;
			if (End != nullptr)
			{
				// The marker keeps a phrase from matching across the removed name.
				*Write++ = TEXT('\'');
				Read = End;
			}
			else
			{
				*Write++ = Character;
			}
		}
		*Write = TEXT('\0');
	}

	/**
	 * The position of the first character of the tool text in an answer, raw or in the engine envelope.
	 * INDEX_NONE for JSON text that is not the envelope. `bOutEnveloped` tells that the text is JSON-escaped.
	 */
	int32 FindToolText(FStringView Text, bool& bOutEnveloped)
	{
		bOutEnveloped = false;
		int32 Cursor = 0;
		auto SkipSpace = [&Text, &Cursor]()
		{
			while (Cursor < Text.Len() && FChar::IsWhitespace(Text[Cursor]))
			{
				++Cursor;
			}
		};
		auto At = [&Text, &Cursor](TCHAR Character)
		{
			return Cursor < Text.Len() && Text[Cursor] == Character;
		};

		SkipSpace();
		if (!At(TEXT('{')))
		{
			return Cursor;
		}
		// The engine envelope puts the tool text in "returnValue". The search window is short
		// because the key is the first member, condensed or printed with indentation.
		const FStringView EnvelopeKey = TEXTVIEW("\"returnValue\"");
		const int32 KeyAt = Text.Mid(Cursor, 64).Find(EnvelopeKey);
		if (KeyAt == INDEX_NONE)
		{
			return INDEX_NONE;
		}
		Cursor += KeyAt + EnvelopeKey.Len();
		SkipSpace();
		if (!At(TEXT(':')))
		{
			return INDEX_NONE;
		}
		++Cursor;
		SkipSpace();
		if (!At(TEXT('"')))
		{
			return INDEX_NONE;
		}
		bOutEnveloped = true;
		return Cursor + 1;
	}

	/** True when a line of the tool text starts at `Position`. */
	bool IsLineStart(FStringView Text, int32 ToolTextStart, int32 Position, bool bEnveloped)
	{
		if (Position <= ToolTextStart)
		{
			return Position == ToolTextStart;
		}
		if (!bEnveloped)
		{
			return Text[Position - 1] == TEXT('\n');
		}
		if (Text[Position - 1] != TEXT('n'))
		{
			return false;
		}
		// An even number of backslashes is escaped content, for example a line that a log excerpt quotes.
		int32 Backslashes = 0;
		for (int32 Index = Position - 2; Index >= ToolTextStart && Text[Index] == TEXT('\\'); --Index)
		{
			++Backslashes;
		}
		return Backslashes % 2 == 1;
	}

	/** True when only blank lines follow the line at `Position` in the tool text. */
	bool IsLastLine(FStringView Text, int32 Position, bool bEnveloped)
	{
		bool bLineEnded = false;
		for (int32 Index = Position; Index < Text.Len(); ++Index)
		{
			TCHAR Character = Text[Index];
			if (bEnveloped && Character == TEXT('"'))
			{
				return true;
			}
			if (bEnveloped && Character == TEXT('\\') && ++Index < Text.Len())
			{
				Character = Text[Index] == TEXT('n') || Text[Index] == TEXT('r') ? TEXT('\n')
					: Text[Index] == TEXT('t') ? TEXT('\t') : Text[Index];
			}
			if (Character == TEXT('\n') || Character == TEXT('\r'))
			{
				bLineEnded = true;
			}
			else if (bLineEnded && !FChar::IsWhitespace(Character))
			{
				return false;
			}
		}
		return true;
	}

	/**
	 * Finds the refusal token at the start of an answer without a result line, and the text after it.
	 * Counts `unchanged` only before `refused`, because a bare `unchanged:` also marks a no-op.
	 */
	bool FindLegacyRefusal(FStringView Text, int32 ToolTextStart, FStringView& OutBody)
	{
		if (ToolTextStart == INDEX_NONE)
		{
			return false;
		}
		int32 Cursor = ToolTextStart;
		auto At = [&Text, &Cursor](TCHAR Character)
		{
			return Cursor < Text.Len() && Text[Cursor] == Character;
		};

		const FStringView Token = ReadWord(Text, Cursor);
		if (Token.Equals(TEXT("unchanged"), ESearchCase::CaseSensitive))
		{
			if (At(TEXT(':')))
			{
				++Cursor;
				while (At(TEXT(' ')))
				{
					++Cursor;
				}
				if (!ReadWord(Text, Cursor).Equals(TEXT("refused"), ESearchCase::CaseSensitive)
					|| (Cursor < Text.Len() && !FCString::Strchr(TEXT(";:,. "), Text[Cursor])))
				{
					return false;
				}
				OutBody = Text.Mid(Cursor < Text.Len() ? Cursor + 1 : Cursor);
				return true;
			}
			if (!SkipLineBreak(Text, Cursor) || !ReadWord(Text, Cursor).Equals(TEXT("refused"), ESearchCase::CaseSensitive))
			{
				return false;
			}
		}
		else if (!Token.Equals(TEXT("error"), ESearchCase::IgnoreCase)
			&& !Token.Equals(TEXT("refused"), ESearchCase::IgnoreCase)
			&& !Token.Equals(TEXT("failed"), ESearchCase::IgnoreCase))
		{
			return false;
		}
		if (!At(TEXT(':')))
		{
			return false;
		}
		OutBody = Text.Mid(Cursor + 1);
		return true;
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
		for (const FAffixRule& Rule : SuffixRules)
		{
			if (ResultCode.EndsWith(Rule.Text, ESearchCase::CaseSensitive))
			{
				return Rule.Refusal;
			}
		}
		for (const FAffixRule& Rule : PrefixRules)
		{
			if (ResultCode.StartsWith(Rule.Text, ESearchCase::CaseSensitive))
			{
				return Rule.Refusal;
			}
		}
		return ETurboMCPRefusal::Other;
	}

	ETurboMCPRefusal FromRefusalText(FStringView Text)
	{
		// A lowercase copy on the stack lets each phrase use a plain substring search without an allocation.
		TCHAR Lower[MaxRefusalTextChars + 1];
		int32 Length = 0;
		for (; Length < Text.Len() && Length < MaxRefusalTextChars; ++Length)
		{
			const TCHAR Character = Text[Length];
			if (Character == TEXT('\n') || Character == TEXT('\r')
				|| (Character == TEXT('\\') && Length + 1 < Text.Len() && (Text[Length + 1] == TEXT('n') || Text[Length + 1] == TEXT('r'))))
			{
				break;
			}
			Lower[Length] = FChar::ToLower(Character);
		}
		Lower[Length] = TEXT('\0');
		SkipNames(Lower);
		for (const FTextRule& Rule : TextRules)
		{
			if (FCString::Strstr(Lower, Rule.Phrase) != nullptr)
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
		const FStringView Text(Answer);
		bool bEnveloped = false;
		const int32 ToolTextStart = FindToolText(Text, bEnveloped);

		// Only the last line is authoritative (ARC02). A body can quote the result line of another call.
		const int32 Marker = Answer.Find(TEXT("; tmcp-result-v1:"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		if (Marker != INDEX_NONE && ToolTextStart != INDEX_NONE
			&& IsLineStart(Text, ToolTextStart, Marker, bEnveloped) && IsLastLine(Text, Marker, bEnveloped))
		{
			const FStringView Line = Text.Mid(Marker);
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

		FStringView Body;
		return FindLegacyRefusal(Text, ToolTextStart, Body) ? FromRefusalText(Body) : ETurboMCPRefusal::None;
	}
}
