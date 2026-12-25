// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// The editor side of the usage telemetry: the call log observer, the window ticker, the engine
// session binding and the FStudioTelemetry sink. The counting rules are in TurboMCPTelemetryCore.cpp.
// docs/design/v2-telemetry-and-friction.md section 3 defines the lifetime.

#include "TurboMCPTelemetry.h"

#include "Containers/Ticker.h"
#include "CoreGlobals.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/CommandLine.h"
#include "Misc/EngineVersion.h"
#include "Misc/Parse.h"
#include "Misc/ScopeLock.h"
#include "Misc/ScopeRWLock.h"
#include "PluginDescriptor.h"
#include "StudioTelemetry.h"
#include "UObject/Class.h"
#include "UObject/UnrealType.h"

#include "Logging.h"
#include "Tools/TurboMCPToolsets.h"
#include "TurboMCPTelemetrySettings.h"

namespace
{
	/** The only code that knows the engine telemetry types. */
	class FStudioTelemetrySink final : public ITurboMCPTelemetrySink
	{
	public:
		virtual bool IsReady() const override
		{
			return FStudioTelemetry::Get().IsSessionRunning();
		}

		virtual void Record(const FTurboMCPTelemetryEvent& InEvent) override
		{
			TArray<FAnalyticsEventAttribute> Attributes;
			Attributes.Reserve(InEvent.Attributes.Num());
			for (const FTurboMCPTelemetryAttribute& Attribute : InEvent.Attributes)
			{
				switch (Attribute.Kind)
				{
				case FTurboMCPTelemetryAttribute::EKind::String:
					Attributes.Emplace(Attribute.Name, Attribute.Text);
					break;
				case FTurboMCPTelemetryAttribute::EKind::Integer:
					Attributes.Emplace(Attribute.Name, Attribute.Integer);
					break;
				case FTurboMCPTelemetryAttribute::EKind::Number:
					Attributes.Emplace(Attribute.Name, Attribute.Number);
					break;
				case FTurboMCPTelemetryAttribute::EKind::Boolean:
					Attributes.Emplace(Attribute.Name, Attribute.bBoolean);
					break;
				}
			}
			// RecordEvent locks the engine telemetry and does nothing without a session.
			FStudioTelemetry::Get().RecordEvent(InEvent.Name, Attributes);
		}
	};

	FRWLock GEmitterLock;
	TSharedPtr<FTurboMCPTelemetryEmitter> GEmitter;
	FTSTicker::FDelegateHandle GTickerHandle;
	FDelegateHandle GEndSessionHandle;

	FCriticalSection GModuleCacheMutex;
	TMap<FString, bool> GModuleCache;

	TSharedPtr<FTurboMCPTelemetryEmitter> GetEmitter()
	{
		FReadScopeLock Lock(GEmitterLock);
		return GEmitter;
	}

	void ObserveRecord(const FTurboMCPCallLog::FEntry& InEntry)
	{
		if (const TSharedPtr<FTurboMCPTelemetryEmitter> Emitter = GetEmitter())
		{
			Emitter->Observe(InEntry, FPlatformTime::Seconds());
		}
	}

	void HandleEngineSessionEnd()
	{
		// The engine ends its session from OnEnginePreExit, before module shutdown. This is the last
		// moment at which the providers still accept the final window.
		if (const TSharedPtr<FTurboMCPTelemetryEmitter> Emitter = GetEmitter())
		{
			Emitter->End(FPlatformTime::Seconds());
		}
	}

	/** Section 5.5. The plugin manager is asked on the game thread only; elsewhere a miss hashes the name. */
	bool IsEngineModule(const FString& InModule)
	{
		{
			FScopeLock Lock(&GModuleCacheMutex);
			if (const bool* Cached = GModuleCache.Find(InModule))
			{
				return *Cached;
			}
		}
		if (!IsInGameThread() || InModule.IsEmpty())
		{
			return false;
		}
		const TSharedPtr<IPlugin> Owner = IPluginManager::Get().GetModuleOwnerPlugin(FName(*InModule));
		const bool bEngine = Owner.IsValid() && Owner->GetLoadedFrom() == EPluginLoadedFrom::Engine;
		FScopeLock Lock(&GModuleCacheMutex);
		GModuleCache.Add(InModule, bEngine);
		return bEngine;
	}

	FString DetectContext()
	{
		// The same two sources that FStudioTelemetry::StartSession reads for its Horde attributes.
		FString JobId;
		if (!FParse::Value(FCommandLine::Get(), TEXT("HordeJobId="), JobId))
		{
			JobId = FPlatformMisc::GetEnvironmentVariable(TEXT("UE_HORDE_JOBID"));
		}
		if (!JobId.IsEmpty())
		{
			return TEXT("HordeAgent");
		}
		return IsRunningCommandlet() ? TEXT("Commandlet") : TEXT("Editor");
	}

	FString AllowedOrUnknown(const FString& InValue)
	{
		return TurboMCPTelemetry::IsAllowedValue(InValue) ? InValue : FString(TEXT("unknown"));
	}
}

FTurboMCPTelemetryEmitter::FTurboMCPTelemetryEmitter(TSharedRef<ITurboMCPTelemetrySink> InSink, FOptions InOptions, double InNowSeconds)
	: Sink(MoveTemp(InSink))
	, Options(MoveTemp(InOptions))
	, Aggregator(Options.Limits)
	, SessionStartSeconds(InNowSeconds)
	, WindowStartSeconds(InNowSeconds)
{
}

bool FTurboMCPTelemetryEmitter::ToCall(const FTurboMCPCallLog::FEntry& InEntry, double InNowSeconds, FTurboMCPTelemetryCall& OutCall)
{
	if (!InEntry.Phase.Equals(TEXT("end"), ESearchCase::CaseSensitive))
	{
		return false;
	}

	if (InEntry.Source.Equals(TEXT("plugin"), ESearchCase::CaseSensitive))
	{
		OutCall.Origin = ETurboMCPTelemetryOrigin::TurboMCP;
		OutCall.bResolved = true;
	}
	else if (InEntry.Source.Equals(TEXT("engine"), ESearchCase::CaseSensitive))
	{
		// The plugin record of the same call already counts a TurboMCP toolset, and the record of the
		// tool that ran counts a dispatch. A counted dispatcher would also shorten the friction bounds.
		if (InEntry.IsDispatcher() || TurboMCPTelemetry::BareName(InEntry.Toolset).StartsWith(TEXT("TurboMCP"), ESearchCase::CaseSensitive))
		{
			return false;
		}
		OutCall.Origin = ETurboMCPTelemetryOrigin::Engine;
		OutCall.bResolved = !InEntry.Toolset.StartsWith(TEXT("(engine tool ending "), ESearchCase::CaseSensitive)
			&& !InEntry.Tool.StartsWith(TEXT("(engine tool ending "), ESearchCase::CaseSensitive);
	}
	else
	{
		return false;
	}

	OutCall.Toolset = InEntry.Toolset;
	OutCall.Tool = InEntry.Tool;
	OutCall.Refusal = InEntry.Refusal != ETurboMCPRefusal::None ? InEntry.Refusal
		: InEntry.bError ? ETurboMCPRefusal::EngineError : ETurboMCPRefusal::None;
	OutCall.DurationMs = InEntry.DurationMs;
	OutCall.ResultChars = InEntry.ResultChars;
	OutCall.ArgumentsHash = InEntry.ArgumentsHash;
	OutCall.TimeSeconds = InNowSeconds;
	return true;
}

void FTurboMCPTelemetryEmitter::Observe(const FTurboMCPCallLog::FEntry& InEntry, double InNowSeconds)
{
	FTurboMCPTelemetryCall Call;
	if (!ToCall(InEntry, InNowSeconds, Call))
	{
		return;
	}
	{
		FScopeLock Lock(&Mutex);
		if (Stats.bEnded)
		{
			return;
		}
		Aggregator.Add(Call);
	}
	if (Options.Session.bPerCallEvents)
	{
		FTurboMCPTelemetryEvent Event;
		TurboMCPTelemetry::BuildCallEvent(Call, Options.Naming, Options.Session.ProjectTag, Options.Limits.OversizeChars, Event);
		Send(Event);
	}
}

void FTurboMCPTelemetryEmitter::Flush(double InNowSeconds)
{
	FTurboMCPTelemetryWindow Window;
	double WindowSeconds = 0.0;
	int32 Index = 0;
	{
		FScopeLock Lock(&Mutex);
		if (Stats.bEnded)
		{
			return;
		}
		Aggregator.TakeWindow(Window);
		WindowSeconds = InNowSeconds - WindowStartSeconds;
		WindowStartSeconds = InNowSeconds;
		if (!Window.IsEmpty())
		{
			Index = ++WindowIndex;
		}
	}

	if (!Sink->IsReady())
	{
		if (!Window.IsEmpty())
		{
			FScopeLock Lock(&Mutex);
			++Stats.DroppedWindows;
		}
		return;
	}

	bool bSendStart = false;
	{
		FScopeLock Lock(&Mutex);
		bSendStart = !Stats.bStartSent;
		Stats.bStartSent = true;
	}
	if (bSendStart)
	{
		FTurboMCPTelemetryEvent Start;
		TurboMCPTelemetry::BuildSessionStart(Options.Session, Start);
		Send(Start);
	}

	if (Window.IsEmpty())
	{
		return;
	}
	TArray<FTurboMCPTelemetryEvent> Events;
	TurboMCPTelemetry::BuildWindowEvents(Window, Index, WindowSeconds, Options.Naming, Options.Session.ProjectTag, Events);
	for (const FTurboMCPTelemetryEvent& Event : Events)
	{
		Send(Event);
	}
	FScopeLock Lock(&Mutex);
	++Stats.Windows;
}

void FTurboMCPTelemetryEmitter::End(double InNowSeconds)
{
	{
		FScopeLock Lock(&Mutex);
		if (Stats.bEnded)
		{
			return;
		}
	}
	Flush(InNowSeconds);

	FStats Snapshot;
	{
		FScopeLock Lock(&Mutex);
		if (Stats.bEnded)
		{
			return;
		}
		Stats.bEnded = true;
		Snapshot = Stats;
	}
	if (Snapshot.bStartSent && Sink->IsReady())
	{
		FTurboMCPTelemetryEvent EndEvent;
		TurboMCPTelemetry::BuildSessionEnd(Options.Session, InNowSeconds - SessionStartSeconds,
			Snapshot.Windows, Snapshot.DroppedWindows, Snapshot.RejectedEvents, EndEvent);
		Send(EndEvent);
	}
}

FTurboMCPTelemetryEmitter::FStats FTurboMCPTelemetryEmitter::GetStats() const
{
	FScopeLock Lock(&Mutex);
	return Stats;
}

void FTurboMCPTelemetryEmitter::Send(const FTurboMCPTelemetryEvent& InEvent)
{
	FString Error;
	if (!TurboMCPTelemetry::Validate(InEvent, Error))
	{
		bool bFirst = false;
		{
			FScopeLock Lock(&Mutex);
			bFirst = Stats.RejectedEvents == 0;
			++Stats.RejectedEvents;
		}
		if (bFirst)
		{
			UE_LOG(LogTurboMCP, Warning,
				TEXT("TurboMCP telemetry dropped the event %s: %s. TurboMCP.Session.End counts later drops."),
				*InEvent.Name, *Error);
		}
		return;
	}
	Sink->Record(InEvent);
}

ETurboMCPTelemetryGate FTurboMCPTelemetryEmitter::EvaluateGate(bool bSettingEnabled, const FString& InKillSwitchValue)
{
	const FString Value = InKillSwitchValue.TrimStartAndEnd();
	if (Value == TEXT("0") || Value.Equals(TEXT("false"), ESearchCase::IgnoreCase)
		|| Value.Equals(TEXT("off"), ESearchCase::IgnoreCase) || Value.Equals(TEXT("no"), ESearchCase::IgnoreCase))
	{
		return ETurboMCPTelemetryGate::OffByKillSwitch;
	}
	return bSettingEnabled ? ETurboMCPTelemetryGate::On : ETurboMCPTelemetryGate::OffBySetting;
}

void FTurboMCPTelemetryEmitter::StartForEditor()
{
	if (GetEmitter().IsValid())
	{
		return;
	}

	const UTurboMCPTelemetrySettings* Settings = GetDefault<UTurboMCPTelemetrySettings>();
	const ETurboMCPTelemetryGate Gate = EvaluateGate(Settings != nullptr && Settings->bEnabled,
		FPlatformMisc::GetEnvironmentVariable(TEXT("TURBOMCP_TELEMETRY")));
	if (Gate == ETurboMCPTelemetryGate::OffByKillSwitch)
	{
		UE_LOG(LogTurboMCP, Log, TEXT("TurboMCP telemetry is off: the environment variable TURBOMCP_TELEMETRY turns it off for this user."));
		return;
	}
	if (Gate == ETurboMCPTelemetryGate::OffBySetting)
	{
		UE_LOG(LogTurboMCP, Log, TEXT("TurboMCP telemetry is off: Project Settings > Plugins > TurboMCP Telemetry does not enable it."));
		return;
	}

	FOptions EditorOptions;
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("TurboMCP"));
	EditorOptions.Session.PluginVersion = AllowedOrUnknown(Plugin.IsValid() ? Plugin->GetDescriptor().VersionName : FString());
	EditorOptions.Session.EngineVersion = AllowedOrUnknown(FEngineVersion::Current().ToString(EVersionComponent::Patch));
	EditorOptions.Session.Context = DetectContext();
	EditorOptions.Session.FlushIntervalSeconds = FMath::Clamp(Settings->FlushIntervalSeconds, 60, 3600);
	EditorOptions.Session.bPerCallEvents = Settings->bEmitPerCallEvents;
	if (TurboMCPTelemetry::IsValidProjectTag(Settings->ProjectTag))
	{
		EditorOptions.Session.ProjectTag = Settings->ProjectTag;
	}
	else if (!Settings->ProjectTag.IsEmpty())
	{
		UE_LOG(LogTurboMCP, Warning, TEXT("TurboMCP telemetry does not send ProjectTag: use 1 to 32 letters, digits, '_', '.' or '-'."));
	}

	const TArray<TSubclassOf<UToolsetDefinition>>& Classes = TurboMCPToolsets::GetToolsetClasses();
	EditorOptions.Session.ToolsetCount = Classes.Num();
	for (const TSubclassOf<UToolsetDefinition>& Class : Classes)
	{
		EditorOptions.Naming.KnownTurboMCPToolsets.Add(TurboMCPTelemetry::BareName(TurboMCPToolsets::GetToolsetName(Class.Get())));
		for (TFieldIterator<UFunction> Function(Class.Get()); Function; ++Function)
		{
			if (Function->HasMetaData(TEXT("AICallable")))
			{
				EditorOptions.Naming.KnownTurboMCPTools.Add(Function->GetName());
			}
		}
	}
	EditorOptions.Naming.IsEngineModule = &IsEngineModule;

	const double Now = FPlatformTime::Seconds();
	const int32 Interval = EditorOptions.Session.FlushIntervalSeconds;
	const TSharedRef<FTurboMCPTelemetryEmitter> Emitter =
		MakeShared<FTurboMCPTelemetryEmitter>(MakeShared<FStudioTelemetrySink>(), MoveTemp(EditorOptions), Now);
	{
		FWriteScopeLock Lock(GEmitterLock);
		GEmitter = Emitter;
	}
	FTurboMCPCallLog::SetObserver(&ObserveRecord);
	GTickerHandle = FTSTicker::GetCoreTicker().AddTicker(TEXT("TurboMCPTelemetry"), static_cast<float>(Interval),
		[](float)
		{
			if (const TSharedPtr<FTurboMCPTelemetryEmitter> Current = GetEmitter())
			{
				Current->Flush(FPlatformTime::Seconds());
			}
			return true;
		});
	GEndSessionHandle = FStudioTelemetry::Get().GetOnEndSession().AddStatic(&HandleEngineSessionEnd);

	// Sends the start event now when the engine session already runs.
	Emitter->Flush(Now);
	UE_LOG(LogTurboMCP, Log,
		TEXT("TurboMCP telemetry is on: windows of %d s go to the engine Studio Telemetry providers. Engine session: %s."),
		Interval, FStudioTelemetry::Get().IsSessionRunning() ? TEXT("running") : TEXT("not running, windows are dropped until it starts"));
}

void FTurboMCPTelemetryEmitter::StopForEditor()
{
	TSharedPtr<FTurboMCPTelemetryEmitter> Emitter;
	{
		FWriteScopeLock Lock(GEmitterLock);
		Emitter = MoveTemp(GEmitter);
		GEmitter.Reset();
	}
	if (!Emitter.IsValid())
	{
		return;
	}

	FTurboMCPCallLog::SetObserver(nullptr);
	if (GTickerHandle.IsValid())
	{
		FTSTicker::RemoveTicker(GTickerHandle);
		GTickerHandle.Reset();
	}
	if (GEndSessionHandle.IsValid())
	{
		FStudioTelemetry::Get().GetOnEndSession().Remove(GEndSessionHandle);
		GEndSessionHandle.Reset();
	}
	Emitter->End(FPlatformTime::Seconds());
}
