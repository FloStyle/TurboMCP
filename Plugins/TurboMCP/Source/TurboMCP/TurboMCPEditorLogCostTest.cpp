// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "TurboMCPEditorLog.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Algo/Sort.h"
#include "Async/Async.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/AutomationTest.h"
#include "Misc/OutputDeviceRedirector.h"
#include "Misc/ScopeExit.h"
#include "Misc/ScopeLock.h"
#include <atomic>

DEFINE_LOG_CATEGORY_STATIC(LogTurboMCPEditorLogCost, Log, All);

namespace
{
/** The device of TurboMCP 1.0.0: a record by value, a category string for each line, and a text copy under the lock in Read. */
class FEditorLogV1 : public FOutputDevice
{
public:
    virtual bool CanBeUsedOnAnyThread() const override { return true; }
    virtual bool CanBeUsedOnMultipleThreads() const override { return true; }
    virtual void Serialize(const TCHAR* Message, ELogVerbosity::Type Verbosity, const FName& Category) override
    {
        const auto Level = static_cast<ELogVerbosity::Type>(Verbosity & ELogVerbosity::VerbosityMask);
        if (Level == ELogVerbosity::SetColor || Level == ELogVerbosity::NoLogging) return;
        FRecord Entry;
        Entry.Time = FDateTime::UtcNow(); Entry.Category = Category.ToString(); Entry.Verbosity = Level;
        const int32 OriginalLength = FCString::Strlen(Message);
        const int32 Keep = FMath::Min(OriginalLength, 2048);
        Entry.Message = FString(Keep, Message); Entry.Truncated = Keep < OriginalLength;
        FScopeLock Lock(&Mutex);
        Entry.Sequence = ++Sequence;
        if (Records.Num() < MaxRecords) Records.Add(MoveTemp(Entry));
        else { Records[Head] = MoveTemp(Entry); Head = (Head + 1) % MaxRecords; }
    }
    /** The copy and the filter of the 1.0.0 Read. The text of the answer is not built, so the time is a lower bound. */
    int32 Read(const FString& Category, const FString& Contains)
    {
        TArray<FRecord> Snapshot;
        {
            FScopeLock Lock(&Mutex);
            Snapshot.Reserve(Records.Num());
            for (int32 I = 0; I < Records.Num(); ++I) Snapshot.Add(Records[(Head + I) % Records.Num()]);
        }
        int32 Matched = 0;
        for (const FRecord& Record : Snapshot)
            if (Record.Category.Equals(Category, ESearchCase::IgnoreCase) && Record.Message.Contains(Contains, ESearchCase::IgnoreCase)) ++Matched;
        return Matched;
    }
private:
    static constexpr int32 MaxRecords = 2048;
    struct FRecord
    {
        uint64 Sequence = 0;
        FDateTime Time;
        FString Category, Message;
        ELogVerbosity::Type Verbosity = ELogVerbosity::Log;
        bool Truncated = false;
    };
    FCriticalSection Mutex;
    TArray<FRecord> Records;
    uint64 Sequence = 0;
    int32 Head = 0;
};

/** The cost of the call and of the loop alone. */
class FEmptyDevice : public FOutputDevice
{
public:
    virtual bool CanBeUsedOnAnyThread() const override { return true; }
    virtual bool CanBeUsedOnMultipleThreads() const override { return true; }
    virtual void Serialize(const TCHAR*, ELogVerbosity::Type, const FName&) override {}
};

double Median(TArray<double>& Values)
{
    Algo::Sort(Values);
    return Values[Values.Num() / 2];
}

/** The median wall time of one line on one thread, in ns, while Threads threads each write Lines lines. */
double NsPerLine(int32 Threads, int32 Lines, TFunctionRef<void()> WriteLine)
{
    constexpr int32 Runs = 7;
    TArray<double> Results;
    for (int32 Run = 0; Run < Runs; ++Run)
    {
        std::atomic<int32> Ready{0};
        std::atomic<bool> bGo{false};
        TArray<TFuture<void>> Futures;
        for (int32 Thread = 0; Thread < Threads; ++Thread)
        {
            Futures.Add(Async(EAsyncExecution::Thread, [&]()
            {
                ++Ready;
                while (!bGo) FPlatformProcess::Yield();
                for (int32 Line = 0; Line < Lines; ++Line) WriteLine();
            }));
        }
        while (Ready < Threads) FPlatformProcess::Yield();
        const double Start = FPlatformTime::Seconds();
        bGo = true;
        for (TFuture<void>& Future : Futures) Future.Wait();
        Results.Add((FPlatformTime::Seconds() - Start) * 1.0e9 / Lines);
    }
    return Median(Results);
}

/** The median and the maximum time of one read, in ms, while Threads threads write without a pause. */
FString ReadCost(int32 Threads, TFunctionRef<void()> WriteLine, TFunctionRef<void()> Read)
{
    std::atomic<bool> bStop{false};
    TArray<TFuture<void>> Futures;
    for (int32 Thread = 0; Thread < Threads; ++Thread)
        Futures.Add(Async(EAsyncExecution::Thread, [&]() { while (!bStop) WriteLine(); }));
    TArray<double> Times;
    for (int32 Index = 0; Index < 100; ++Index)
    {
        const double Start = FPlatformTime::Seconds();
        Read();
        Times.Add((FPlatformTime::Seconds() - Start) * 1000.0);
    }
    bStop = true;
    for (TFuture<void>& Future : Futures) Future.Wait();
    const double Middle = Median(Times);
    return FString::Printf(TEXT("median %.3f ms, maximum %.3f ms"), Middle, Times.Last());
}
}

// A measurement, not a pass or fail limit: the numbers depend on the machine. The perf filter and its own
// suite keep it out of the normal runs. docs/audit/editor-log-cost.md holds the recorded numbers.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPEditorLogCostTest, "TurboMCP.Performance.EditorLogDevice",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::PerfFilter)
bool FTurboMCPEditorLogCostTest::RunTest(const FString&)
{
    const FString Line = TEXT("editor-log-cost ") + FString::ChrN(104, TCHAR('x'));
    const FName Category(TEXT("LogTurboMCPEditorLogCost"));
    FEmptyDevice Empty;
    FEditorLogV1 V1;
    FTurboMCPEditorLog Current;
    AddInfo(FString::Printf(TEXT("cost: cores %d logical, message %d characters"), FPlatformMisc::NumberOfCoresIncludingHyperthreads(), Line.Len()));
    // The first full ring allocates. The measurements start after it.
    for (int32 I = 0; I < 4096; ++I)
    {
        V1.Serialize(*Line, ELogVerbosity::Log, Category);
        Current.Serialize(*Line, ELogVerbosity::Log, Category);
    }
    for (const int32 Threads : {1, 4, 8})
    {
        auto Direct = [&](FOutputDevice& Device) { return NsPerLine(Threads, 20000, [&]() { Device.Serialize(*Line, ELogVerbosity::Log, Category); }); };
        const double EmptyNs = Direct(Empty), V1Ns = Direct(V1), CurrentNs = Direct(Current);
        AddInfo(FString::Printf(TEXT("cost: device alone, %d thread(s): empty %.0f ns, 1.0.0 %.0f ns, current %.0f ns per line and thread"),
            Threads, EmptyNs, V1Ns, CurrentNs));
    }
    // UE_LOG through GLog. The device of the plugin stops for the measurement, so the first number has no TurboMCP device.
    // A new start opens a new log session: the retained history of the session is lost.
    FTurboMCPEditorLog::Get().Stop();
    ON_SCOPE_EXIT { FTurboMCPEditorLog::Get().Start(); };
    for (const int32 Threads : {1, 4, 8})
    {
        auto Logged = [&](FOutputDevice* Device)
        {
            if (Device) GLog->AddOutputDevice(Device);
            const double Result = NsPerLine(Threads, 1000, [&]() { UE_LOG(LogTurboMCPEditorLogCost, Log, TEXT("%s"), *Line); });
            if (Device) GLog->RemoveOutputDevice(Device);
            GLog->Flush();
            return Result;
        };
        const double NoneNs = Logged(nullptr), V1Ns = Logged(&V1), CurrentNs = Logged(&Current);
        AddInfo(FString::Printf(TEXT("cost: UE_LOG, %d thread(s): no device %.0f ns, 1.0.0 %.0f ns, current %.0f ns per line and thread"),
            Threads, NoneNs, V1Ns, CurrentNs));
    }
    int32 Matched = 0;
    AddInfo(TEXT("cost: read of a full ring while 4 threads write, 1.0.0: ") + ReadCost(4,
        [&]() { V1.Serialize(*Line, ELogVerbosity::Log, Category); }, [&]() { Matched += V1.Read(Category.ToString(), TEXT("editor-log-cost")); }));
    FString Page;
    AddInfo(TEXT("cost: read of a full ring while 4 threads write, current: ") + ReadCost(4,
        [&]() { Current.Serialize(*Line, ELogVerbosity::Log, Category); }, [&]() { Page = Current.Read(Category.ToString(), TEXT("editor-log-cost"), TEXT(""), TEXT(""), 10); }));
    TestEqual(TEXT("Each 1.0.0 read finds the full ring"), Matched, 100 * 2048);
    TestTrue(TEXT("The current read finds the full ring"), Page.Contains(TEXT("matched retained=2048")));
    return !HasAnyErrors();
}
#endif
