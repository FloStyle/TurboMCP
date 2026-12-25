// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "TurboMCPAnalyticsProvider.h"

#include "AnalyticsET.h"
#include "Logging.h"
#include "ModelContextProtocolAnalytics.h"
#include "IModelContextProtocolTool.h"
#include "IModelContextProtocolModule.h"
#include "AnalyticsEventAttribute.h"
#include "HAL/CriticalSection.h"
#include "HAL/PlatformTime.h"
#include "Misc/DateTime.h"
#include "Misc/Guid.h"
#include "Serialization/JsonSerializer.h"
#include "ToolsetRegistry/Toolset.h"
#include "ToolsetRegistry/ToolsetRegistry.h"

#include "TurboMCPCallLog.h"

FCriticalSection FTurboMCPAnalyticsProvider::RegistryMutex;
std::atomic<bool> FTurboMCPAnalyticsProvider::bNamesStale{ true };

TMap<FString, FString>& FTurboMCPAnalyticsProvider::Registry()
{
	static TMap<FString, FString> Map;
	return Map;
}

FString FTurboMCPAnalyticsProvider::HashToolIdentifier(const FString& InIdentifier)
{
	// THE ENGINE'S OWN, CALLED RATHER THAN REPRODUCED.
	//
	// `UE::ModelContextProtocol::Analytics::HashToolIdentifier` is exported `UE_API` from
	// `ModelContextProtocolAnalytics.h`, so there was never a reason to reimplement it. The first
	// version did — UTF-8 bytes through `FBlake3::HashBuffer`, then `LexToString` — and that was a
	// liability rather than a virtue: a reimplementation is only correct while it matches, and
	// NOTHING WOULD HAVE SAID SO when it stopped matching.
	//
	// The same function generated the hashes in the log, so calling it makes the lookup exact by
	// construction rather than by agreement.
	return UE::ModelContextProtocol::Analytics::HashToolIdentifier(InIdentifier);
}

void FTurboMCPAnalyticsProvider::RegisterKnownName(const FString& InName)
{
	// AN EMPTY NAME IS A REAL KEY, not a mistake to skip. `ParseToolsetName` returns the empty
	// string for a tool with no dot in its name, and the engine's own mapping commandlet registers
	// that empty entry so rows for top-level tools decode. RETURNING EARLY ON AN EMPTY NAME WOULD
	// LEAVE EVERY TOP-LEVEL TOOL UNRESOLVED.
	FScopeLock Lock(&RegistryMutex);
	Registry().Add(HashToolIdentifier(InName), InName);
}

void FTurboMCPAnalyticsProvider::RegisterServedToolsetsAndTools()
{
	// Cleared first, so a registry change during this function is not lost.
	bNamesStale = false;

	// The empty prefix is the toolset of a top-level tool. The module gives no list of the meta-tools
	// of the tool search mode, so the engine's own hash commandlet also adds them by name.
	TSet<FString> Names = {
		FString(), TEXT("list_toolsets"), TEXT("describe_toolsets"), TEXT("describe_tools"), TEXT("call_tool") };

	if (IModelContextProtocolModule* Module = IModelContextProtocolModule::Get())
	{
		for (const TSharedRef<IModelContextProtocolTool>& Tool : Module->GetTools())
		{
			const FString Name = Tool->GetName();
			Names.Add(UE::ModelContextProtocol::Analytics::ParseToolsetName(Name));
			Names.Add(Name);
		}
	}

	// In tool search mode, `call_tool` runs a toolset tool that the module does not list. The event of
	// that tool has the hash of its full registry name, so the registry is the source of these names.
	if (const UE::ToolsetRegistry::FToolsetRegistry* Toolsets = UE::ToolsetRegistry::FToolsetRegistry::Get())
	{
		Toolsets->ForEachToolset([&Names](const FString& Name, const UE::ToolsetRegistry::FToolset& Toolset)
		{
			Names.Add(Name);
			Names.Append(Toolset.ListToolNames());
		});
	}

	for (const FString& Name : Names)
	{
		RegisterKnownName(Name);
	}

	UE_LOG(LogTurboMCP, Log,
		TEXT("TurboMCP call log: registered %d tool and toolset name(s) for hash resolution"), Names.Num());
}

bool FTurboMCPAnalyticsProvider::ResolveName(const FString& InHash, FString& OutName)
{
	const auto Find = [&InHash, &OutName]()
	{
		FScopeLock Lock(&RegistryMutex);
		const FString* Found = Registry().Find(InHash);
		if (Found != nullptr)
		{
			OutName = *Found;
		}
		return Found != nullptr;
	};
	if (Find())
	{
		return true;
	}
	// The name list costs one schema of each toolset, and the registry sends one event for each toolset
	// at startup. So the list is made again only when a name is missing after a change.
	if (!bNamesStale || !IsInGameThread())
	{
		return false;
	}
	RegisterServedToolsetsAndTools();
	return Find();
}

FString FTurboMCPAnalyticsProvider::AttributeValue(
	const TArray<FAnalyticsEventAttribute>& Attributes, const FString& InName)
{
	for (const FAnalyticsEventAttribute& Attribute : Attributes)
	{
		if (Attribute.GetName().Equals(InName, ESearchCase::IgnoreCase))
		{
			return Attribute.GetValue();
		}
	}
	return FString();
}

namespace
{
	/** The provider installed by this module, so it is not installed twice. */
	TSharedPtr<FTurboMCPAnalyticsProvider, ESPMode::ThreadSafe> GInstalled;

	/** The provider this one wrapped, kept so Uninstall can put it back. */
	TSharedPtr<IAnalyticsProviderET, ESPMode::ThreadSafe> GWrapped;

	/** The subscription that marks the known names as out of date. */
	FDelegateHandle GRegistryChangedHandle;
}

void FTurboMCPAnalyticsProvider::Install()
{
	IModelContextProtocolModule* Module = IModelContextProtocolModule::Get();
	if (Module == nullptr)
	{
		return;
	}

	if (GInstalled.IsValid())
	{
		// Already installed. Installing again would wrap THIS provider and every event would be
		// logged twice, which is worse than not logging at all.
		return;
	}

	// THE PROVIDER ALREADY THERE IS KEPT, NOT DISCARDED. `07_ENGINE_NOTES.md` section 2.4: never
	// replace an existing hook without passing events on to it.
	GWrapped = Module->GetAnalyticsProvider();

	TSharedPtr<FTurboMCPAnalyticsProvider, ESPMode::ThreadSafe> Provider =
		MakeShared<FTurboMCPAnalyticsProvider, ESPMode::ThreadSafe>();
	Provider->Wrapped = GWrapped;
	GInstalled = Provider;

	bNamesStale = true;
	if (UE::ToolsetRegistry::FToolsetRegistry* Toolsets = UE::ToolsetRegistry::FToolsetRegistry::Get())
	{
		GRegistryChangedHandle = Toolsets->OnToolsetRegistered().AddStatic(&FTurboMCPAnalyticsProvider::MarkNamesStale);
	}

	Module->SetAnalyticsProvider(Provider);
}

void FTurboMCPAnalyticsProvider::Uninstall()
{
	if (GRegistryChangedHandle.IsValid())
	{
		if (UE::ToolsetRegistry::FToolsetRegistry* Toolsets = UE::ToolsetRegistry::FToolsetRegistry::Get())
		{
			Toolsets->OnToolsetRegistered().Remove(GRegistryChangedHandle);
		}
		GRegistryChangedHandle.Reset();
	}

	IModelContextProtocolModule* Module = IModelContextProtocolModule::Get();
	if (Module == nullptr || !GInstalled.IsValid())
	{
		return;
	}

	// Only restored when THIS provider is still the one installed: something else may have
	// replaced it, and clobbering that would lose the other hook.
	if (Module->GetAnalyticsProvider() == GInstalled)
	{
		Module->SetAnalyticsProvider(GWrapped);
	}

	GInstalled.Reset();
	GWrapped.Reset();
}

bool FTurboMCPAnalyticsProvider::IsInstalled()
{
	return GInstalled.IsValid();
}

void FTurboMCPAnalyticsProvider::RecordEvent(FString&& EventName,
	const TArray<FAnalyticsEventAttribute>& Attributes)
{
	RecordEvent(MoveTemp(EventName), Attributes, EAnalyticsRecordEventMode::Cached);
}

void FTurboMCPAnalyticsProvider::RecordEvent(FString&& EventName,
	const TArray<FAnalyticsEventAttribute>& Attributes, EAnalyticsRecordEventMode Mode)
{
	// LOGGED FIRST, so an exception or a slow forward cannot lose the record.
	if (EventName.EndsWith(TEXT("ToolCall")))
	{
		const FString SessionId = AttributeValue(Attributes, TEXT("SessionId"));
		const FString ToolsetHash = AttributeValue(Attributes, TEXT("ToolsetNameHash"));
		const FString ToolHash = AttributeValue(Attributes, TEXT("ToolNameHash"));
		const FString Duration = AttributeValue(Attributes, TEXT("Duration"));
		const FString Status = AttributeValue(Attributes, TEXT("ResultStatus"));

		// RESOLVED AGAINST THE REGISTRY, so the log says a real name rather than a 64-character
		// hash. An unresolved hash is written AS the hash with a marker, never invented and never
		// dropped: an opaque identifier is still evidence a call happened.
		//
		// RESOLVED AND EMPTY ARE DIFFERENT ANSWERS, and conflating them was a real bug. A top-level
		// tool has an EMPTY toolset prefix — the empty string is a legitimate key in the registry,
		// which is why the engine's own mapping commandlet registers it — so `call_tool` resolved
		// to the empty string and the `IsEmpty()` test below then reported it as UNRESOLVED:
		//
		//     (engine tool ending af1349b9f5f9)  .  call_tool
		//
		// a line saying it could not name a toolset it had just named. So RESOLUTION is tracked by
		// whether the key was FOUND, not by whether the value is empty.
		FString ToolsetName;
		FString ToolName;
		const bool bToolsetResolved = ResolveName(ToolsetHash, ToolsetName);
		const bool bToolResolved = ResolveName(ToolHash, ToolName);

		if (!bToolsetResolved)
		{
			ToolsetName = FString::Printf(TEXT("(engine tool ending %s)"), *ToolsetHash.Left(12));
		}
		else if (ToolsetName.IsEmpty())
		{
			// THE EMPTY PREFIX IS A REAL ANSWER AND IT IS WRITTEN AS ONE. A top-level tool — the
			// tool-search meta-tools and anything else registered without a toolset — hashes
			// against the empty prefix. Written as `(top-level)` so a reader sees a name rather
			// than an empty column, and so it cannot be mistaken for a failed lookup.
			ToolsetName = TEXT("(top-level)");
		}
		if (!bToolResolved)
		{
			ToolName = FString::Printf(TEXT("(engine tool ending %s)"), *ToolHash.Left(12));
		}

		FTurboMCPCallLog::FEntry Entry;
		Entry.Timestamp = FDateTime::UtcNow().ToIso8601();
		// The engine's event arrives AFTER the call, carrying the duration, so there is no
		// separate start record on this side. The field says which record it is so a reader is not
		// left wondering why engine calls have one line and plugin calls have two.
		Entry.Phase = TEXT("end");
		Entry.Source = TEXT("engine");
		Entry.SessionId = SessionId;
		Entry.Toolset = ToolsetName;
		Entry.Tool = ToolName;
		Entry.DurationMs = FCString::Atod(*Duration) * 1000.0;
		Entry.bError = Status.Equals(TEXT("Error"), ESearchCase::IgnoreCase);
		// The engine's event carries no result text at all, so the log says so rather than
		// implying the result was empty.
		Entry.Result = TEXT("(the engine's event carries no result text)");

		FTurboMCPCallLog::Get().Write(Entry);
	}

	// PASSED ON, ALWAYS, so installing this provider cannot lose an event the previous one wanted.
	if (Wrapped.IsValid())
	{
		Wrapped->RecordEvent(MoveTemp(EventName), Attributes, Mode);
	}
}

// ---------------------------------------------------------------------------------------------
// The pass-through surface. Every one of these forwards to the wrapped provider when there is one,
// and answers something harmless when there is not. This provider SENDS NOTHING over the network:
// it exists to observe and to forward, so a method with nothing to forward has nothing to do.
// ---------------------------------------------------------------------------------------------

void FTurboMCPAnalyticsProvider::SetAppID(FString&& AppID)
{
	if (Wrapped.IsValid()) { Wrapped->SetAppID(MoveTemp(AppID)); }
}

bool FTurboMCPAnalyticsProvider::StartSession(
	const TArray<FAnalyticsEventAttribute>& Attributes)
{
	if (Wrapped.IsValid()) { return Wrapped->StartSession(Attributes); }
	return true;
}

void FTurboMCPAnalyticsProvider::EndSession()
{
	if (Wrapped.IsValid()) { Wrapped->EndSession(); }
}

FString FTurboMCPAnalyticsProvider::GetSessionID() const
{
	return Wrapped.IsValid() ? Wrapped->GetSessionID() : FString();
}

bool FTurboMCPAnalyticsProvider::SetSessionID(const FString& InSessionID)
{
	if (Wrapped.IsValid()) { return Wrapped->SetSessionID(InSessionID); }
	return true;
}

void FTurboMCPAnalyticsProvider::FlushEvents()
{
	// Forwarded, so a caller that flushes through this provider still flushes the real one. This
	// provider holds nothing to flush: it writes to a file and returns.
	if (Wrapped.IsValid()) { Wrapped->FlushEvents(); }
}

void FTurboMCPAnalyticsProvider::SetUserID(const FString& InUserID)
{
	if (Wrapped.IsValid()) { Wrapped->SetUserID(InUserID); }
}

FString FTurboMCPAnalyticsProvider::GetUserID() const
{
	return Wrapped.IsValid() ? Wrapped->GetUserID() : FString();
}

void FTurboMCPAnalyticsProvider::SetDefaultEventAttributes(
	TArray<FAnalyticsEventAttribute>&& Attributes)
{
	if (Wrapped.IsValid()) { Wrapped->SetDefaultEventAttributes(MoveTemp(Attributes)); }
}

TArray<FAnalyticsEventAttribute> FTurboMCPAnalyticsProvider::GetDefaultEventAttributesSafe() const
{
	return Wrapped.IsValid() ? Wrapped->GetDefaultEventAttributesSafe()
		: TArray<FAnalyticsEventAttribute>();
}

int32 FTurboMCPAnalyticsProvider::GetDefaultEventAttributeCount() const
{
	return Wrapped.IsValid() ? Wrapped->GetDefaultEventAttributeCount() : 0;
}

FAnalyticsEventAttribute FTurboMCPAnalyticsProvider::GetDefaultEventAttribute(
	int AttributeIndex) const
{
	// A named placeholder rather than a crash: this provider has no default attributes of its own,
	// and answering one is only needed so a caller that asks does not fall over.
	return Wrapped.IsValid()
		? Wrapped->GetDefaultEventAttribute(AttributeIndex)
		: FAnalyticsEventAttribute(TEXT("TurboMCP.None"), 0);
}

void FTurboMCPAnalyticsProvider::AddOrUpdateDefaultValue(FAnalyticsEventAttribute&& Attribute)
{
	if (Wrapped.IsValid()) { Wrapped->AddOrUpdateDefaultValue(MoveTemp(Attribute)); }
}

void FTurboMCPAnalyticsProvider::SetAppVersion(FString&& AppVersion)
{
	if (Wrapped.IsValid()) { Wrapped->SetAppVersion(MoveTemp(AppVersion)); }
}

bool FTurboMCPAnalyticsProvider::StartSession(
	FString InSessionID, const TArray<FAnalyticsEventAttribute>& Attributes)
{
	if (Wrapped.IsValid()) { return Wrapped->StartSession(MoveTemp(InSessionID), Attributes); }
	return true;
}

bool FTurboMCPAnalyticsProvider::ShouldRecordEvent(const FString& EventName) const
{
	if (Wrapped.IsValid()) { return Wrapped->ShouldRecordEvent(EventName); }
	return true;
}

void FTurboMCPAnalyticsProvider::SetUrlDomain(
	const FString& Domain, const TArray<FString>& AltDomains)
{
	if (Wrapped.IsValid()) { Wrapped->SetUrlDomain(Domain, AltDomains); }
}

void FTurboMCPAnalyticsProvider::SetUrlPath(const FString& Path)
{
	if (Wrapped.IsValid()) { Wrapped->SetUrlPath(Path); }
}

void FTurboMCPAnalyticsProvider::SetHeader(
	const FString& HeaderName, const FString& HeaderValue)
{
	if (Wrapped.IsValid()) { Wrapped->SetHeader(HeaderName, HeaderValue); }
}

void FTurboMCPAnalyticsProvider::SetEventCallback(const OnEventRecorded& Callback)
{
	if (Wrapped.IsValid()) { Wrapped->SetEventCallback(Callback); }
}

void FTurboMCPAnalyticsProvider::BlockUntilFlushed(float InTimeoutSec)
{
	if (Wrapped.IsValid()) { Wrapped->BlockUntilFlushed(InTimeoutSec); }
}

const FAnalyticsET::Config& FTurboMCPAnalyticsProvider::GetConfig() const
{
	if (Wrapped.IsValid()) { return Wrapped->GetConfig(); }
	return OwnConfig;
}

void FTurboMCPAnalyticsProvider::SetShouldRecordEventFunc(
	const ShouldRecordEventFunction& ShouldRecordEventFunc)
{
	if (Wrapped.IsValid()) { Wrapped->SetShouldRecordEventFunc(ShouldRecordEventFunc); }
}

FOnPreAnalyticsEventProcessed& FTurboMCPAnalyticsProvider::OnPreAnalyticsEventProcessed()
{
	// The wrapped provider's own delegate when there is one, so a caller that registers on this
	// object still hears the engine's filtering. When there is none, a local one is answered so the
	// reference is valid rather than a crash.
	if (Wrapped.IsValid()) { return Wrapped->OnPreAnalyticsEventProcessed(); }
	static FOnPreAnalyticsEventProcessed Local;
	return Local;
}

FOnAnalyticsEventQueued& FTurboMCPAnalyticsProvider::OnAnalyticsEventQueued()
{
	if (Wrapped.IsValid()) { return Wrapped->OnAnalyticsEventQueued(); }
	static FOnAnalyticsEventQueued Local;
	return Local;
}