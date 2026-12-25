// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPLogCapture.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Async/Async.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Logging/LogMacros.h"
#include "Logging/StructuredLog.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Tools/TurboMCPToolsets.h"
#include "UObject/Package.h"

DEFINE_LOG_CATEGORY_STATIC(LogTurboMCPLogCaptureFixture, Log, All);

namespace
{
	/**
	 * Keeps the fixture category out of the test result instead of declaring its lines expected.
	 * The automation message filter lowers an expected line to Verbose before GLog sees it, so the
	 * capture under test would never get the warning or error level that it must count.
	 */
	class FTurboMCPLogCaptureTestBase : public FAutomationTestBase
	{
	public:
		FTurboMCPLogCaptureTestBase(const FString& InName, const bool bInComplexTask)
			: FAutomationTestBase(InName, bInComplexTask)
		{
		}

		virtual TArray<FString> GetSuppressedLogCategories() override
		{
			TArray<FString> Categories = FAutomationTestBase::GetSuppressedLogCategories();
			Categories.AddUnique(TEXT("LogTurboMCPLogCaptureFixture"));
			// The compiler message fixture must use the category of the Blueprint compiler.
			Categories.AddUnique(TEXT("LogBlueprint"));
			return Categories;
		}
	};
}

// Issue #59: the capture must count the lines of its own call, read right after the call logged them.
// No flush is done here, so the test also fails when the device is buffered on the log thread.
IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST(FTurboMCPLogCaptureTest, FTurboMCPLogCaptureTestBase, "TurboMCP.Diagnostics.LogCapture",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPLogCaptureTest::RunTest(const FString&)
{
	FTurboMCPLogCapture Capture;
	TestTrue(TEXT("the capture is unbuffered, so lines arrive on the thread that logged them"),
		Capture.CanBeUsedOnMultipleThreads());

	UE_LOG(LogTurboMCPLogCaptureFixture, Warning, TEXT("log-capture-warning-marker"));
	TestEqual(TEXT("a game thread warning is counted without a flush"), Capture.WarningCount(), 1);
	TestTrue(TEXT("the warning text is kept for the summary"),
		Capture.SummariseSince(0).Contains(TEXT("log-capture-warning-marker")));

	const int32 ErrorMark = Capture.ErrorMark();
	UE_LOG(LogTurboMCPLogCaptureFixture, Error, TEXT("log-capture-error-marker"));
	TestEqual(TEXT("a game thread error is counted without a flush"), Capture.ErrorCountSince(ErrorMark), 1);
	TestTrue(TEXT("the error text is kept for the summary"),
		Capture.SummariseErrorsSince(ErrorMark).Contains(TEXT("log-capture-error-marker")));

	// Structured logging goes through SerializeRecord, which this device overrides.
	const int32 RecordMark = Capture.Mark();
	UE_LOGFMT(LogTurboMCPLogCaptureFixture, Warning, "log-capture-record-marker {Value}", 7);
	TestEqual(TEXT("a structured warning is counted"), Capture.WarningCountSince(RecordMark), 1);
	TestTrue(TEXT("a structured warning keeps its formatted text"),
		Capture.SummariseSince(RecordMark).Contains(TEXT("log-capture-record-marker 7")));

	// A line from another thread belongs to other work and is not counted.
	const int32 WorkerMark = Capture.Mark();
	Async(EAsyncExecution::ThreadPool, []()
	{
		UE_LOG(LogTurboMCPLogCaptureFixture, Warning, TEXT("log-capture-worker-marker"));
	}).Wait();
	TestEqual(TEXT("a worker thread warning is not counted"), Capture.WarningCountSince(WorkerMark), 0);

	// CO-11: the engine logs an ensure as a condition line, then the message line, then the stack
	// (`FDebug::LogFormattedMessageWithCallstack`). These lines use the same text shape.
	const int32 EnsureMark = Capture.EnsureMark();
	const int32 EnsureErrorMark = Capture.ErrorMark();
	UE_LOG(LogTurboMCPLogCaptureFixture, Error, TEXT("=== Handled ensure: ==="));
	UE_LOG(LogTurboMCPLogCaptureFixture, Error,
		TEXT("Ensure condition failed: TurboMCPLogCaptureFixtureCondition [File:Fixture.cpp] [Line: 1] "));
	UE_LOG(LogTurboMCPLogCaptureFixture, Error, TEXT("log-capture-ensure-message for BP_Fixture"));
	UE_LOG(LogTurboMCPLogCaptureFixture, Error, TEXT("Stack: log-capture-stack-marker"));
	TestEqual(TEXT("one ensure is counted once"), Capture.EnsureCountSince(EnsureMark), 1);
	TestEqual(TEXT("each ensure line is still an error line"), Capture.ErrorCountSince(EnsureErrorMark), 4);
	const FString FirstEnsure = Capture.FirstEnsureSince(EnsureMark);
	TestTrue(TEXT("the first ensure names its condition"),
		FirstEnsure.Contains(TEXT("TurboMCPLogCaptureFixtureCondition")));
	TestTrue(TEXT("the first ensure carries the message line that names the asset"),
		FirstEnsure.Contains(TEXT("log-capture-ensure-message for BP_Fixture")));

	// With a debugger attached the engine logs the condition and the message as one record.
	const int32 SecondEnsureMark = Capture.EnsureMark();
	UE_LOG(LogTurboMCPLogCaptureFixture, Error,
		TEXT("Ensure condition failed: TurboMCPLogCaptureFixtureCondition [File:Fixture.cpp] [Line: 2]\nlog-capture-ensure-message two\n"));
	TestEqual(TEXT("a one-record ensure is counted"), Capture.EnsureCountSince(SecondEnsureMark), 1);
	TestTrue(TEXT("a one-record ensure keeps its message"),
		Capture.FirstEnsureSince(SecondEnsureMark).Contains(TEXT("log-capture-ensure-message two")));

	// A bare ensure() has no message: the stack heading follows the condition and is not a message.
	const int32 BareEnsureMark = Capture.EnsureMark();
	UE_LOG(LogTurboMCPLogCaptureFixture, Error,
		TEXT("Ensure condition failed: TurboMCPLogCaptureFixtureCondition [File:Fixture.cpp] [Line: 3] "));
	UE_LOG(LogTurboMCPLogCaptureFixture, Error, TEXT("Stack: log-capture-stack-marker"));
	TestFalse(TEXT("a bare ensure does not take the stack heading as its message"),
		Capture.FirstEnsureSince(BareEnsureMark).Contains(TEXT("Stack:")));
	TestEqual(TEXT("the ensure total covers every ensure"), Capture.EnsureCount(), 3);

	AddInfo(Capture.SummariseErrorsSince(0, 10));

	// The log copy of a compiler message is removed once for each message, also when the capture cut the line.
	const int32 CompilerWarningMark = Capture.Mark();
	const int32 CompilerErrorMark = Capture.ErrorMark();
	const FString LongText = TEXT("log-capture-long ") + FString::ChrN(400, TEXT('x'));
	for (const TCHAR* Text : { TEXT("log-capture-same"), TEXT("log-capture-same"), *LongText })
	{
		UE_LOG(LogBlueprint, Warning, TEXT("[AssetLog] /Game/BP_Fixture: [Compiler] %s"), Text);
	}
	UE_LOG(LogBlueprint, Error, TEXT("[AssetLog] /Game/BP_Fixture: [Compiler] log-capture-same"));
	const auto Message = [](EMessageSeverity::Type Severity, const FString& Text)
	{
		return FTokenizedMessage::Create(Severity, FText::FromString(Text));
	};
	Capture.RemoveCompilerMessages(CompilerWarningMark, CompilerErrorMark, {Message(EMessageSeverity::Warning, TEXT("log-capture-same")),
		Message(EMessageSeverity::Warning, LongText), Message(EMessageSeverity::Info, TEXT("log-capture-same"))});
	TestEqual(TEXT("a second equal line of another compile stays"), Capture.WarningCountSince(CompilerWarningMark), 1);
	TestEqual(TEXT("an error line does not match a warning"), Capture.ErrorCountSince(CompilerErrorMark), 1);
	Capture.RemoveCompilerMessages(CompilerWarningMark, CompilerErrorMark, {Message(EMessageSeverity::Error, TEXT("log-capture-same"))});
	TestEqual(TEXT("the error message removes its line"), Capture.ErrorCountSince(CompilerErrorMark), 0);
	return true;
}

// Issue #59 acceptance and CO-11: a synthetic Blueprint whose compile logs a warning and an ensure-shaped
// error. The pre-compile event runs inside the compile window, on the thread that runs the tool call.
IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST(FTurboMCPCompileLogCaptureTest, FTurboMCPLogCaptureTestBase, "TurboMCP.Diagnostics.CompileLogCapture",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCompileLogCaptureTest::RunTest(const FString&)
{
	if (!TestNotNull(TEXT("the editor engine exists"), GEditor))
	{
		return false;
	}

	const FString PackageName = TEXT("/Game/Tests/CompileLogCapture_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
	UPackage* Package = CreatePackage(*PackageName);
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package,
		TEXT("CompileLogCaptureFixture"), BPTYPE_Normal, UBlueprint::StaticClass(),
		UBlueprintGeneratedClass::StaticClass(), TEXT("TurboMCPCompileLogCaptureTest"));
	if (!TestNotNull(TEXT("the Blueprint factory succeeds"), Blueprint))
	{
		return false;
	}
	FAssetRegistryModule::AssetCreated(Blueprint);

	bool bLogFromHook = false;
	const FDelegateHandle Hook = GEditor->OnBlueprintPreCompile().AddLambda(
		[Blueprint, &bLogFromHook](UBlueprint* Compiled)
		{
			if (!bLogFromHook || Compiled != Blueprint)
			{
				return;
			}
			bLogFromHook = false;
			UE_LOG(LogTurboMCPLogCaptureFixture, Warning, TEXT("compile-capture-warning-marker"));
			UE_LOG(LogTurboMCPLogCaptureFixture, Error,
				TEXT("Ensure condition failed: CompileCaptureFixtureCondition [File:Fixture.cpp] [Line: 4] "));
			UE_LOG(LogTurboMCPLogCaptureFixture, Error, TEXT("compile-capture-ensure-message for BP_Queued"));
		});
	ON_SCOPE_EXIT
	{
		GEditor->OnBlueprintPreCompile().Remove(Hook);
		FAssetRegistryModule::AssetDeleted(Blueprint);
		Blueprint->ClearFlags(RF_Public | RF_Standalone);
		Blueprint->MarkAsGarbage();
		Package->SetDirtyFlag(false); // Disposable, unsaved fixture only.
		Package->MarkAsGarbage();
	};

	bLogFromHook = true;
	const FString Result = UTurboMCPEditToolset::EditTurboMCPCompile(Blueprint->GetPathName());
	AddInfo(Result);

	TestFalse(TEXT("the hook ran inside the compile"), bLogFromHook);
	TestFalse(TEXT("a compile that logged a warning is not reported clean"), Result.Contains(TEXT("1 clean,")));
	TestTrue(TEXT("the compile tool reports the one warning of its call"),
		Result.Contains(TEXT("the engine logged 1 warning(s) during this compile")));
	TestTrue(TEXT("the warning text is listed"), Result.Contains(TEXT("compile-capture-warning-marker")));
	TestTrue(TEXT("the compile result states that an ensure fired"),
		Result.Contains(TEXT("engine ensure(s) fired during this compile: 1; first: Ensure condition failed: CompileCaptureFixtureCondition")));
	TestTrue(TEXT("the ensure line carries the message that names the other asset"),
		Result.Contains(TEXT("compile-capture-ensure-message for BP_Queued")));
	TestTrue(TEXT("the call total states the ensure"), Result.Contains(TEXT("engine ensures fired during compile: 1")));
	return true;
}
#endif
