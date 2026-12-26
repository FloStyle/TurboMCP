#include "TurboMCPFocusGuard.h"
// Copyright (c) 2026 FloStyle
// SPDX-License-Identifier: MPL-2.0
#include "Tools/TurboMCPToolsets.h"
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "TurboMCPPlayTestFixture.h"
#include "Editor.h"
#include "ToolsetRegistry/ToolsetRegistrySubsystem.h"
#include "ToolsetRegistry/Toolset.h"
#include "Blueprint/UserWidget.h"
#include "UObject/UObjectIterator.h"
#include "Engine/World.h"
#include "Engine/GameInstance.h"
#include "Engine/LocalPlayer.h"
#include "Settings/LevelEditorPlaySettings.h"
#include "UObject/StrongObjectPtr.h"
#include "GameMapsSettings.h"
#include "GenericPlatform/GenericPlatformInputDeviceMapper.h"
#include "Kismet/GameplayStatics.h"
#include "UObject/UnrealType.h"
#include "TurboMCPPlayInvokeFixture.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "GameFramework/Actor.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "HAL/PlatformTime.h"
#include "HAL/PlatformProcess.h"
#include "Framework/Application/SlateApplication.h"
#include "Widgets/SWindow.h"
#include "Widgets/SViewport.h"
#include "GenericPlatform/GenericWindow.h"
#include "Engine/GameViewportClient.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Text/STextBlock.h"
#include "GameFramework/PlayerController.h"

// The project owns the CommonUI fixture. Reflection avoids a production plugin
// dependency on either the project module or CommonUI.
class FCommonPlayLoop : public IAutomationLatentCommand
{
    FAutomationTestBase* Test;
    TWeakObjectPtr<AActor> Fixture;
    FString Evidence;
    TSharedPtr<SWindow> FocusWindow;
    TSharedPtr<SButton> OutsideButton;
    int32 FocusStep=0;
    int32 AnalogMenuStep=0;
    int32 DeactivationStep=0;
    int32 SequenceStep=0;
    bool SimulatedInactive=false;
    bool RestoreFocusGuard=false;
    int32 Step=0;
    double Next=FPlatformTime::Seconds()+2;
    double Deadline=FPlatformTime::Seconds()+65;
    void Record(const FString& Text)
    {
        Evidence+=Text+TEXT("\n");
        FFileHelper::SaveStringToFile(Evidence,*FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("TurboMCP/Workflow/common-play.txt")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
    }
    FString State()
    {
        struct {FString ReturnValue;} Args;
        if (!Fixture.IsValid()) return TEXT("fixture missing");
        UFunction* Function=Fixture->FindFunction(TEXT("Describe"));
        if (!Function) return TEXT("fixture Describe missing");
        Fixture->ProcessEvent(Function,&Args);Record(Args.ReturnValue);return Args.ReturnValue;
    }
    FString Dispatch(const FString& Name,const FString& Json)
    {
        auto Registry=UToolsetRegistrySubsystem::Get();
        if(Registry.HasError()){Test->AddError(Registry.GetError());return TEXT("error: registry unavailable");}
        auto Toolset=Registry.GetValue()->ToolsetRegistry.Find(TEXT("TurboMCP.TurboMCPEditToolset"));
        if(!Toolset){Test->AddError(TEXT("Registered edit toolset unavailable"));return TEXT("error: edit toolset unavailable");}
        auto Future=Toolset->ExecuteTool(Name,Json);
        if(!Future.IsReady()){Test->AddError(TEXT("Synchronous input dispatch unexpectedly pending"));return TEXT("error: input dispatch pending");}
        auto Result=Future.Get();return Result.HasError()?TEXT("error: ")+Result.GetError():Result.GetValue();
    }
    void Hold(const TCHAR* Key,const TCHAR* Value=TEXT(""),const TCHAR* Duration=TEXT("0.15"))
    {
        FString Out=Dispatch(TEXT("EditTurboMCPPlayInput"),FString::Printf(TEXT("{\"Target\":\"pie:0\",\"Action\":\"hold\",\"Key\":\"%s\",\"Value\":\"%s\",\"Seconds\":\"%s\"}"),Key,Value,Duration));
        Record(Out);Test->TestTrue(TEXT("Input route accepted inside registry response"),Out.Contains(TEXT("play input: routed ")) && !Out.Contains(TEXT("error:")));
    }
public:
    explicit FCommonPlayLoop(FAutomationTestBase* InTest):Test(InTest) {}
    ~FCommonPlayLoop() {if (RestoreFocusGuard) FTurboMCPFocusGuard::Install();if (SimulatedInactive && FSlateApplication::IsInitialized()) FSlateApplication::Get().OnApplicationActivationChanged(true);if (FocusWindow.IsValid()) FocusWindow->RequestDestroyWindow();}
    virtual bool Update() override
    {
        const double Now=FPlatformTime::Seconds();if (Now<Next) return false;
        // A slow capture must not use the wait that the hold at the end of the step needs.
        ON_SCOPE_EXIT {Next=FPlatformTime::Seconds()+1;};
        if (Now>Deadline) {Test->AddError(TEXT("CommonUI workflow timed out."));if (Fixture.IsValid()) Fixture->Destroy();return true;}
        if (Step==1 && RestoreFocusGuard)
        {
            const FString SettledState = UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0"));
            Record(TEXT("Native activation state after normal ticks (guard suspended):\n") + SettledState);
            const auto Viewport = GEditor->PlayWorld->GetGameViewport()->GetGameViewportWidget();
            const auto Window = FSlateApplication::Get().FindWidgetWindow(Viewport.ToSharedRef());
            const bool NativeForeground = Window.IsValid() && Window->GetNativeWindow().IsValid()
                && Window->GetNativeWindow()->IsForegroundWindow();
            Test->TestTrue(TEXT("Activation readback matches actual native foreground result"),
                SettledState.Contains(NativeForeground ? TEXT("PIE owning window foreground: yes") : TEXT("PIE owning window foreground: no")));
            Record(NativeForeground ? TEXT("OS granted native foreground activation.")
                : TEXT("OS did not grant foreground activation in this run; manual fallback is required. This is not a successful activation."));
            FTurboMCPFocusGuard::Install();
            RestoreFocusGuard = false;
        }
        if (Step==0)
        {
            if (!GEditor || !GEditor->PlayWorld) return false;
            UClass* Class=LoadClass<AActor>(nullptr,TEXT("/Script/TurboMCPTest.TurboMCPCommonPlayFixture"));
            if (!Test->TestNotNull(TEXT("Project CommonUI fixture class"),Class)) return true;
            Fixture=GEditor->PlayWorld->SpawnActor<AActor>(Class);
            if (!Test->TestTrue(TEXT("Fixture spawned"),Fixture.IsValid())) return true;
            ULocalPlayer* Local=GEditor->PlayWorld->GetGameInstance()->GetFirstGamePlayer();
            if (!Test->TestNotNull(TEXT("Invocation local player"),Local)) return true;
            auto* Receiver=NewObject<UTurboMCPPlayInvokeFixture>(Local);
            const FString WorldPath=GEditor->PlayWorld->GetPathName(), ObjectPath=Receiver->GetPathName();
            const FString Args=TEXT("{\"Amount\":3,\"Label\":\"field event\"}");
            auto Preview=[&](const FString& Values){return UTurboMCPPreviewToolset::PreviewTurboMCPPlayInvoke(WorldPath,ObjectPath,TEXT("RecordEvent"),Values);};
            Record(UTurboMCPReadToolset::ReadTurboMCPPlayFunction(WorldPath,ObjectPath,TEXT("RecordEvent")));
            for (const FString& Invalid:TArray<FString>{TEXT("{}"),TEXT("{\"Amount\":\"bad\",\"Label\":\"x\"}"),TEXT("{\"Amount\":1.5,\"Label\":\"x\"}"),TEXT("{\"Amount\":2147483648,\"Label\":\"x\"}"),TEXT("{\"Amount\":1,\"Label\":\"x\",\"Extra\":2}")})
                Test->TestTrue(TEXT("Invalid runtime arguments refuse"),Preview(Invalid).StartsWith(TEXT("unchanged\nrefused:")));
            Test->TestEqual(TEXT("Refusals do not invoke"),Receiver->Calls,0);
            Test->TestTrue(TEXT("Wrong world refuses"),UTurboMCPPreviewToolset::PreviewTurboMCPPlayInvoke(TEXT("/NotAWorld"),ObjectPath,TEXT("RecordEvent"),Args).Contains(TEXT("refused:")));
            Test->TestTrue(TEXT("Stale runtime object refuses"),UTurboMCPPreviewToolset::PreviewTurboMCPPlayInvoke(WorldPath,ObjectPath+TEXT("_stale"),TEXT("RecordEvent"),Args).Contains(TEXT("refused:")));
            const FString PreviewText=Preview(Args);Record(PreviewText);
            FString Prefix,Confirmation;
            if (!Test->TestTrue(TEXT("Preview issues confirmation"),PreviewText.Split(TEXT("confirmation: "),&Prefix,&Confirmation))) return true;
            Confirmation=Confirmation.Left(Confirmation.Find(TEXT("\n")));
            Test->TestEqual(TEXT("Preview does not invoke"),Receiver->Calls,0);
            Test->TestTrue(TEXT("Changed arguments invalidate confirmation"),UTurboMCPEditToolset::EditTurboMCPPlayInvoke(WorldPath,ObjectPath,TEXT("RecordEvent"),TEXT("{\"Amount\":4,\"Label\":\"field event\"}"),Confirmation).Contains(TEXT("refused:")));
            Test->TestEqual(TEXT("Changed argument refusal does not invoke"),Receiver->Calls,0);
            auto Payload=MakeShared<FJsonObject>();
            Payload->SetStringField(TEXT("WorldPath"),WorldPath);Payload->SetStringField(TEXT("ObjectPath"),ObjectPath);
            Payload->SetStringField(TEXT("FunctionName"),TEXT("RecordEvent"));Payload->SetStringField(TEXT("Arguments"),Args);Payload->SetStringField(TEXT("Confirmation"),Confirmation);
            FString Json;FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Json));
            const FString Invoked=Dispatch(TEXT("EditTurboMCPPlayInvoke"),Json);Record(Invoked);
            Test->TestTrue(TEXT("Runtime dispatch returns actual result"),Invoked.Contains(TEXT("dispatched:")) && Invoked.Contains(TEXT("ReturnValue: 3")));
            Test->TestEqual(TEXT("Local player event called once"),Receiver->Calls,1);
            Test->TestTrue(TEXT("Consumed confirmation refuses replay"),Dispatch(TEXT("EditTurboMCPPlayInvoke"),Json).Contains(TEXT("refused:")));
            Test->TestEqual(TEXT("Replay caused no call"),Receiver->Calls,1);
            const FString InvokeHelp=UTurboMCPReadToolset::ReadTurboMCPToolHelp(TEXT("TurboMCP.TurboMCPEditToolset"),TEXT("EditTurboMCPPlayInvoke"));Record(InvokeHelp);
            Test->TestTrue(TEXT("Live help describes confirmation and arguments"),InvokeHelp.Contains(TEXT("Confirmation")) && InvokeHelp.Contains(TEXT("Arguments")) && InvokeHelp.Contains(TEXT("120 seconds")));
            // Discover exact identity without changing focus or sending input.
            const FString Targets=UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("list"));
            Record(Targets);
            Test->TestTrue(TEXT("Single-client discovery is explicit"),Targets.Contains(TEXT("total: 1.")));
            FString TargetPrefix,TargetTail,ExactTarget,TargetRest;
            if (Targets.Split(TEXT("\ntarget: "),&TargetPrefix,&TargetTail)
                && TargetTail.Split(TEXT("; world: "),&ExactTarget,&TargetRest))
            {
                const FString ExactState=UTurboMCPReadToolset::ReadTurboMCPPlayInputState(ExactTarget,TEXT(""),0);
                Test->TestFalse(TEXT("Discovered identity resolves"),ExactState.StartsWith(TEXT("error:")));
                Test->TestTrue(TEXT("Discovered identity addresses fixture world"),ExactState.Contains(WorldPath));
                Test->TestTrue(TEXT("Repeated discovery preserves live token"),UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("list")).Contains(ExactTarget));
            }
            else Test->AddError(TEXT("Discovery did not return a target token."));
            Test->TestTrue(TEXT("Unknown target cannot release another client's input"),
                UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:unknown"),TEXT("release"),TEXT(""),TEXT(""),TEXT("")).Contains(TEXT("Unknown or expired")));
            // Request actual window foreground; do not disable the input tool's
            // inactive-application refusal to make the test pass.
            RestoreFocusGuard = FTurboMCPFocusGuard::IsActive();
            if (RestoreFocusGuard)
            {
                Test->TestTrue(TEXT("Unattended guard refuses activation explicitly"),
                    UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("activate"),TEXT(""),TEXT(""),TEXT("")).Contains(TEXT("unattended focus guard")));
                Test->TestTrue(TEXT("Guard refuses combined gameplay activation"),
                    UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("activate_gameplay"),TEXT(""),TEXT(""),TEXT("")).Contains(TEXT("unattended focus guard")));
                FTurboMCPFocusGuard::Remove();
            }
            Test->TestTrue(TEXT("Combined activation refuses extra arguments"),
                UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("activate_gameplay"),TEXT("SpaceBar"),TEXT(""),TEXT("")).StartsWith(TEXT("error:")));
            const FString Combined = UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("activate_gameplay"),TEXT(""),TEXT(""),TEXT(""));
            Record(Combined);
            Test->TestTrue(TEXT("Combined action reports focus and OS limits"), Combined.Contains(TEXT("Gameplay viewport focus now: yes"))
                && Combined.Contains(TEXT("window foreground now:")) && Combined.Contains(TEXT("OS foreground permission is not guaranteed"))
                && Combined.Contains(TEXT("No key was sent")));
            const FString CombinedState = UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0"));
            Test->TestTrue(TEXT("Combined focus independently observed"), CombinedState.Contains(TEXT("focus inside PIE viewport: yes")));
            const FString Activation = UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("activate"),TEXT(""),TEXT(""),TEXT(""));
            Record(Activation);

            Test->TestTrue(TEXT("Activation reports observed state without promising delivery"), Activation.Contains(TEXT("requested activation"))
                && Activation.Contains(TEXT("window foreground now:")) && Activation.Contains(TEXT("No key was sent")) && Activation.Contains(TEXT("owning window is still not foreground"))
                && Activation.Contains(TEXT("select the editor window manually")));
            Test->TestTrue(TEXT("Activation rejects unexpected key"), UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("activate"),TEXT("P"),TEXT(""),TEXT("")).StartsWith(TEXT("error:")));
            // Without a length check, a long key name stops the editor.
            const FString LongKey = FString::ChrN(1100, TEXT('a'));
            Test->TestTrue(TEXT("Hold refuses a long key"), UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("hold"),LongKey,TEXT(""),TEXT("0.1")).Contains(TEXT("too long")));
            Test->TestTrue(TEXT("Sequence refuses a long key"), UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("sequence"),
                TEXT("[{\"at\":0,\"key\":\"") + LongKey + TEXT("\",\"duration\":0.1}]"),TEXT(""),TEXT("")).Contains(TEXT("too long")));
            const FString ActivationState = UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0"));
            Record(ActivationState);
            Test->TestTrue(TEXT("State separates foreground from application activation"), ActivationState.Contains(TEXT("PIE owning window foreground:"))
                && ActivationState.Contains(TEXT("application active:")) && ActivationState.Contains(TEXT("tool-held input: none")));
            const FString InputHelp = UTurboMCPReadToolset::ReadTurboMCPToolHelp(TEXT("TurboMCP.TurboMCPEditToolset"),TEXT("EditTurboMCPPlayInput"));
            Test->TestTrue(TEXT("Help explains activation and separate focus"), InputHelp.Contains(TEXT("activate")) && InputHelp.Contains(TEXT("Slate focus")));
            Test->TestTrue(TEXT("Help describes combined action and menu effects"), InputHelp.Contains(TEXT("activate_gameplay")) && InputHelp.Contains(TEXT("displaces menu focus")));
            Record(TEXT("Registered PlayInput help:\n") + InputHelp);
            // The compact help is shortened since #74 and can cut the Value description.
            // The one-tool schema gives every parameter description in full.
            const FString InputSchema = UTurboMCPReadToolset::ReadTurboMCPToolHelp(TEXT("TurboMCP.TurboMCPEditToolset"),TEXT("schema:EditTurboMCPPlayInput"));
            Test->TestTrue(TEXT("Help gives analog menu example and limits"), InputSchema.Contains(TEXT("Gamepad_LeftY=-1")) && InputSchema.Contains(TEXT("Seconds=0.3")) && InputSchema.Contains(TEXT("exactly one row")) && InputSchema.Contains(TEXT("UI routing")));

            Record(Dispatch(TEXT("EditTurboMCPPlayInput"),TEXT("{\"Target\":\"pie:0\",\"Action\":\"focus\",\"Key\":\"\",\"Value\":\"\",\"Seconds\":\"\"}")));
            const FString Refused=Dispatch(TEXT("EditTurboMCPFunctionAdd"),TEXT("{\"Asset\":\"NotAnAsset\",\"Name\":\"MustNotEditInPIE\",\"Inputs\":\"\",\"Outputs\":\"\"}"));
            Test->TestTrue(TEXT("Asset edits still refused by PIE gate"),Refused.Contains(TEXT("no play session")));
            for (const TCHAR* Tool : {TEXT("EditTurboMCPCompile"), TEXT("EditTurboMCPSave"), TEXT("EditTurboMCPSaveWithoutThumbnail")})
            {
                const FString Result=Dispatch(Tool,TEXT("{\"Assets\":\"NotAnAsset\"}"));
                Record(Result);
                Test->TestTrue(TEXT("PIE refusal precedes asset lookup"),Result.Contains(TEXT("no play session")));
                Test->TestTrue(TEXT("Earlier edits are not reported as rolled back"),Result.Contains(TEXT("does not undo them")));
                Test->TestTrue(TEXT("Refused call is not queued"),Result.Contains(TEXT("not queued")));
                Test->TestTrue(TEXT("PIE refusal gives dirty-asset recovery step"),Result.Contains(TEXT("ReadTurboMCPDirtyList")));
            }
            ++Step;return false;
        }
        if (Step<=10 && (!Fixture.IsValid() || !GEditor || !GEditor->PlayWorld))
        {
            Test->AddError(TEXT("PIE or fixture disappeared before the workflow completed."));
            return true;
        }
        if (Step<=10)
        {
            // Pause before the existing confirm step to prove real directional
            // navigation, independently of the tool's delivery message.
            if (Step==2 && FocusStep<2)
            {
                const FString CurrentFocus=State();
                Test->TestTrue(TEXT("Directional focus reached expected button"),CurrentFocus.Contains(FocusStep==0?TEXT("focused button: Settings"):TEXT("focused button: Resume")));
                if (FocusStep == 0)
                {
                    const TSharedPtr<SWidget> MenuFocus = FSlateApplication::Get().GetUserFocusedWidget(0);
                    Test->TestTrue(TEXT("Menu has a focused widget before input"), MenuFocus.IsValid());
                    Hold(TEXT("LeftShift"));
                    Test->TestTrue(TEXT("Hold preserves menu focus identity"),
                        FSlateApplication::Get().GetUserFocusedWidget(0) == MenuFocus);
                    Record(UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"), TEXT("release"), TEXT(""), TEXT(""), TEXT("")));
                    const FString Transfer = UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"), TEXT("focus"), TEXT(""), TEXT(""), TEXT(""));
                    Record(Transfer);
                    Test->TestTrue(TEXT("Explicit focus reports displaced menu"),
                        Transfer.Contains(TEXT("PIE child/menu focus displaced: yes"))
                        && Transfer.Contains(TEXT("previous focus widget type:"))
                        && Transfer.Contains(TEXT("current focus widget type:"))
                        && Transfer.Contains(TEXT("skip focus and use hold directly"))
                        && Transfer.Contains(TEXT("not a focus-only action"))
                        && !Transfer.Contains(TEXT("PlayWidgetFocus")));
                    // Restore only this fixture's captured focus, then prove normal
                    // menu navigation handles the next input without a focus call.
                    if (MenuFocus.IsValid()) FSlateApplication::Get().SetUserFocus(0, MenuFocus, EFocusCause::SetDirectly);
                }
                Hold(FocusStep==0?TEXT("Gamepad_DPad_Down"):TEXT("Gamepad_DPad_Up"));
                ++FocusStep;return false;
            }
            if (Step==2 && AnalogMenuStep<3)
            {
                const FString MenuState = State();
                if (AnalogMenuStep==0)
                {
                    Test->TestTrue(TEXT("Analog control starts on Settings"), MenuState.Contains(TEXT("focused button: Settings")));
                    Hold(TEXT("Gamepad_LeftY"),TEXT("-1"),TEXT("0.3"));
                }
                else if (AnalogMenuStep==1)
                {
                    Test->TestTrue(TEXT("Analog down moves actual menu focus to Resume"), MenuState.Contains(TEXT("focused button: Resume")));
                    const FString Released = UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0"));
                    Record(Released);
                    Test->TestTrue(TEXT("Analog menu hold released"), Released.Contains(TEXT("tool-held input: none")));
                    Hold(TEXT("Gamepad_DPad_Up"));
                }
                else Test->TestTrue(TEXT("D-pad control restores Settings after analog"), MenuState.Contains(TEXT("focused button: Settings")));
                ++AnalogMenuStep;return false;
            }
            if (Step==10 && FocusStep<6)
            {
                if (FocusStep==2)
                {
                    Record(UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("focus"),TEXT(""),TEXT(""),TEXT("")));
                    Hold(TEXT("Gamepad_RightX"),TEXT("0.5"),TEXT("5"));
                }
                else if (FocusStep==3)
                {
                    FocusWindow=SNew(SWindow).Title(FText::FromString(TEXT("TurboMCP owned focus-loss fixture"))).ClientSize(FVector2D(320,100));
                    FocusWindow->SetContent(SAssignNew(OutsideButton,SButton).Text(FText::FromString(TEXT("Outside PIE"))));
                    FSlateApplication::Get().AddWindow(FocusWindow.ToSharedRef());
                    FSlateApplication::Get().SetUserFocus(0,OutsideButton,EFocusCause::SetDirectly);
                }
                else if (FocusStep==4)
                {
                    const FString Cancelled=UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0"));Record(Cancelled);
                    Test->TestTrue(TEXT("Focus loss cancelled long hold before expiry"),Cancelled.Contains(TEXT("tool-held input: none")) && Cancelled.Contains(TEXT("last release reason: focus left the PIE viewport")));
                    Test->TestEqual(TEXT("Original player axis cleared"),GEditor->PlayWorld->GetFirstPlayerController()->GetInputAnalogKeyState(EKeys::Gamepad_RightX),0.f);
                    Test->TestTrue(TEXT("Input outside PIE refused"),UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("hold"),TEXT("P"),TEXT(""),TEXT("0.15")).StartsWith(TEXT("error:")));
                    FocusWindow->RequestDestroyWindow();FocusWindow.Reset();OutsideButton.Reset();
                }
                else
                {
                    Record(UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("focus"),TEXT(""),TEXT(""),TEXT("")));
                    Hold(TEXT("Gamepad_RightX"),TEXT("0.5"),TEXT("5"));
                    Record(UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("release"),TEXT(""),TEXT(""),TEXT("")));
                    Test->TestTrue(TEXT("Explicit release reported"),UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0")).Contains(TEXT("last release reason: explicit release")));
                }
                ++FocusStep;return false;
            }
            if (Step==10 && DeactivationStep<4)
            {
                // Exercise the native callback, not OS focus switching. Restore
                // activation on every exit so this fixture cannot strand Slate.
                if (DeactivationStep==0) Hold(TEXT("Gamepad_RightX"),TEXT("0.5"),TEXT("5"));
                else if (DeactivationStep==1)
                {
                    Record(TEXT("Simulating application deactivation callback; this is not an OS Alt-Tab test."));
                    SimulatedInactive=true;FSlateApplication::Get().OnApplicationActivationChanged(false);
                }
                else if (DeactivationStep==2)
                {
                    // Keep this callback-level assertion in the same tick as the
                    // simulated deactivation; real OS events can reactivate between ticks.
                    FSlateApplication::Get().OnApplicationActivationChanged(false);
                    const FString Inactive=UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0"));Record(Inactive);
                    Test->TestTrue(TEXT("Deactivation cancelled held input"),Inactive.Contains(TEXT("tool-held input: none")) && Inactive.Contains(TEXT("last release reason: application deactivated")));
                    Test->TestTrue(TEXT("Inactive input refused"),UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("hold"),TEXT("P"),TEXT(""),TEXT("0.15")).Contains(TEXT("application is inactive")));
                    const FString InactiveFocus = UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("focus"),TEXT(""),TEXT(""),TEXT(""));
                    Record(InactiveFocus);
                    Test->TestTrue(TEXT("Slate focus does not claim OS activation"), InactiveFocus.Contains(TEXT("OS foreground activation was not requested"))
                        && InactiveFocus.Contains(TEXT("application active: no")));
                    FSlateApplication::Get().OnApplicationActivationChanged(true);SimulatedInactive=false;
                    Record(UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("focus"),TEXT(""),TEXT(""),TEXT("")));
                }
                else
                {
                    Test->TestEqual(TEXT("No stale analog input after reactivation"),GEditor->PlayWorld->GetFirstPlayerController()->GetInputAnalogKeyState(EKeys::Gamepad_RightX),0.f);
                    Hold(TEXT("Gamepad_RightX"),TEXT("0.25"));
                }
                ++DeactivationStep;return false;
            }
            if (Step==10 && SequenceStep<9)
            {
                auto Sequence=[&](const TCHAR* Events)
                {
                    const FString Result=UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("sequence"),Events,TEXT(""),TEXT(""));
                    Record(Result);return Result;
                };
                APlayerController* Player=GEditor->PlayWorld->GetFirstPlayerController();
                if (SequenceStep==0)
                {
                    Test->TestTrue(TEXT("Malformed schedule refuses"),Sequence(TEXT("[{\"at\":0,\"key\":\"P\",\"duration\":0.2,\"typo\":1}]")).StartsWith(TEXT("error:")));
                    Test->TestTrue(TEXT("Overlapping same key refuses"),Sequence(TEXT("[{\"at\":0,\"key\":\"P\",\"duration\":1},{\"at\":0.1,\"key\":\"P\",\"duration\":0.2}]")).Contains(TEXT("must not overlap")));
                    Test->TestTrue(TEXT("Refused schedules preserve gameplay"),State().Contains(TEXT("screen: Gameplay")));
                    Test->TestTrue(TEXT("Overlapping axis and taps admitted"),Sequence(TEXT("[{\"at\":0,\"key\":\"Gamepad_RightX\",\"value\":0.5,\"duration\":2.5},{\"at\":0.2,\"key\":\"P\",\"duration\":0.2},{\"at\":1.2,\"key\":\"BackSpace\",\"duration\":0.2}]")).Contains(TEXT("admitted 3 events")));
                }
                else if (SequenceStep==1)
                {
                    Test->TestTrue(TEXT("First scheduled tap opened pause while axis held"),State().Contains(TEXT("screen: Pause")));
                    Test->TestTrue(TEXT("Axis ownership overlaps scheduled tap"),UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0")).Contains(TEXT("sequence held: 1; pending: 1")));
                }
                else if (SequenceStep==2)
                {
                    Test->TestTrue(TEXT("Second scheduled tap resumed game"),State().Contains(TEXT("screen: Gameplay")));
                    Test->TestTrue(TEXT("Concurrent ordinary hold refuses"),UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("hold"),TEXT("P"),TEXT(""),TEXT("0.1")).Contains(TEXT("sequence is active")));
                }
                else if (SequenceStep==3)
                {
                    const FString Completed=UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0"));Record(Completed);
                    Test->TestTrue(TEXT("Sequence completes with no retained ownership"),Completed.Contains(TEXT("completed: all scheduled inputs released")) && Completed.Contains(TEXT("sequence held: 0; pending: 0")));
                    Test->TestEqual(TEXT("Sequence axis released"),Player->GetInputAnalogKeyState(EKeys::Gamepad_RightX),0.f);
                    Test->TestFalse(TEXT("Sequence keyboard keys released"),Player->IsInputKeyDown(EKeys::P) || Player->IsInputKeyDown(EKeys::BackSpace));
                    Test->TestTrue(TEXT("Cancellation sequence accepted"),Sequence(TEXT("[{\"at\":0,\"key\":\"Gamepad_RightX\",\"value\":0.5,\"duration\":4},{\"at\":3,\"key\":\"P\",\"duration\":0.2}]")).Contains(TEXT("admitted 2 events")));
                }
                else if (SequenceStep==4)
                {
                    Record(UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("release"),TEXT(""),TEXT(""),TEXT("")));
                    const FString Cancelled=UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0"));Record(Cancelled);
                    Test->TestTrue(TEXT("Explicit cancellation clears owned and pending sequence"),Cancelled.Contains(TEXT("stopped: explicit release")) && Cancelled.Contains(TEXT("sequence held: 0; pending: 0")));
                    Test->TestEqual(TEXT("Cancellation clears original player axis"),Player->GetInputAnalogKeyState(EKeys::Gamepad_RightX),0.f);
                    Test->TestTrue(TEXT("Pending pause tap did not run"),State().Contains(TEXT("screen: Gameplay")));
                }
                else if (SequenceStep==5)
                {
                    Test->TestTrue(TEXT("Focus-loss sequence accepted"),Sequence(TEXT("[{\"at\":0,\"key\":\"Gamepad_RightX\",\"value\":0.5,\"duration\":4},{\"at\":3,\"key\":\"P\",\"duration\":0.2}]")).Contains(TEXT("admitted 2 events")));
                }
                else if (SequenceStep==6)
                {
                    FocusWindow=SNew(SWindow).Title(FText::FromString(TEXT("Sequence focus-loss fixture"))).ClientSize(FVector2D(320,100));
                    FocusWindow->SetContent(SAssignNew(OutsideButton,SButton).Text(FText::FromString(TEXT("Outside PIE"))));
                    FSlateApplication::Get().AddWindow(FocusWindow.ToSharedRef());
                    FSlateApplication::Get().SetUserFocus(0,OutsideButton,EFocusCause::SetDirectly);
                }
                else if (SequenceStep==7)
                {
                    const FString Cancelled=UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0"));Record(Cancelled);
                    Test->TestTrue(TEXT("Focus loss cancels entire sequence"),Cancelled.Contains(TEXT("stopped: world, player or PIE focus unavailable")) && Cancelled.Contains(TEXT("sequence held: 0; pending: 0")));
                    Test->TestEqual(TEXT("Focus loss clears original axis"),Player->GetInputAnalogKeyState(EKeys::Gamepad_RightX),0.f);
                    FocusWindow->RequestDestroyWindow();FocusWindow.Reset();OutsideButton.Reset();
                    Record(UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("focus"),TEXT(""),TEXT(""),TEXT("")));
                    Test->TestTrue(TEXT("Late-event fixture accepted"),Sequence(TEXT("[{\"at\":0,\"key\":\"P\",\"duration\":0.05}]")).Contains(TEXT("admitted 1 events")));
                    // Deliberately block this one editor tick past the entire tap.
                    // The scheduler must refuse replay, not open Pause later.
                    FPlatformProcess::Sleep(0.1f);
                }
                else
                {
                    const FString Late=UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0"));Record(Late);
                    Test->TestTrue(TEXT("Expired tap aborts without replay"),Late.Contains(TEXT("scheduled input expired before dispatch")) && Late.Contains(TEXT("sequence held: 0; pending: 0")));
                    Test->TestTrue(TEXT("Expired pause tap never opens menu"),State().Contains(TEXT("screen: Gameplay")));
                }
                ++SequenceStep;return false;
            }
            const FString Current=State();
            const FString InputState=UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0"));Record(InputState);
            Test->TestTrue(TEXT("Hold automatically released"),InputState.Contains(TEXT("tool-held input: none")));
            const FString Capture=UTurboMCPLookToolset::LookTurboMCPCapture(TEXT(""),TEXT(""),TEXT("viewport"),TEXT("pie"),TEXT(""));Record(Capture);
            Test->TestTrue(TEXT("Workflow image captured"),Capture.Contains(TEXT("image:")));
            switch(Step)
            {
            case 1: Record(UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("focus"),TEXT(""),TEXT(""),TEXT("")));Hold(TEXT("Gamepad_Special_Right"));break;
            case 2: Test->TestTrue(TEXT("Disabled control did not activate"),Current.Contains(TEXT("disabled clicks: 0")));Test->TestTrue(TEXT("D-pad up restored Settings focus"),Current.Contains(TEXT("focused button: Settings")));Test->TestTrue(TEXT("CommonUI diagnostics present"),InputState.Contains(TEXT("CommonUI active widgets: 2")) && InputState.Contains(TEXT("Gamepad")));Test->TestTrue(TEXT("Pause screen active"),Current.Contains(TEXT("screen: Pause")));{
                UClass* ButtonClass=FindObject<UClass>(nullptr,TEXT("/Script/CommonUI.CommonButtonBase"));FString ButtonPath;
                for(TObjectIterator<UUserWidget> It;It;++It)if(ButtonClass && It->IsA(ButtonClass) && It->GetWorld()==GEditor->PlayWorld && (It->HasUserFocus(GEditor->PlayWorld->GetFirstPlayerController()) || It->HasUserFocusedDescendants(GEditor->PlayWorld->GetFirstPlayerController())))ButtonPath=It->GetPathName();
                const FString BeforeRead=State();
                const FString Compact=UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0"),TEXT(""),0);Record(Compact);
                Test->TestTrue(TEXT("Summary-only reports no paths"),Compact.Contains(TEXT("0 shown;")));
                Test->TestTrue(TEXT("Diagnostics precede controls"),Compact.Find(TEXT("CommonUI active widgets:"))<Compact.Find(TEXT("runtime buttons:")));
                const FString Filtered=UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0"),ButtonPath.ToLower(),1);Record(Filtered);
                Test->TestTrue(TEXT("Known button matches case-insensitively"),!ButtonPath.IsEmpty() && Filtered.Contains(ButtonPath) && Filtered.Contains(TEXT("1 shown;")));
                const FString Missing=UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0"),TEXT("__no_such_runtime_button_879345__"),16);
                Test->TestTrue(TEXT("Unmatched filter is explicit"),Missing.Contains(TEXT("0 matching; 0 shown; 0 omitted")));
                for (int32 Limit:{-1,65}) Test->TestTrue(TEXT("Invalid limits refuse"),UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0"),TEXT(""),Limit).StartsWith(TEXT("error:")));
                Test->TestEqual(TEXT("State reads do not change fixture"),State(),BeforeRead);
                const FString Help=UTurboMCPReadToolset::ReadTurboMCPToolHelp(TEXT("TurboMCP.TurboMCPReadToolset"),TEXT("ReadTurboMCPPlayInputState"));
                Test->TestTrue(TEXT("Help explains compact filter"),Help.Contains(TEXT("ButtonFilter")) && Help.Contains(TEXT("0..64")) && Help.Contains(TEXT("default 16")));
                const FString Activate=Dispatch(TEXT("EditTurboMCPMenuActivate"),FString::Printf(TEXT("{\"Target\":\"pie:0\",\"Widget\":\"%s\"}"),*ButtonPath));Record(Activate);Test->TestFalse(TEXT("Named button dispatch accepted"),Activate.StartsWith(TEXT("error:")));
            }break;
            case 3: Test->TestTrue(TEXT("Settings is modal"),Current.Contains(TEXT("modal: yes")));Test->TestTrue(TEXT("CommonButton opens Settings"),Current.Contains(TEXT("screen: Settings")));Test->TestTrue(TEXT("Audio initially selected"),Current.Contains(TEXT("tab: Audio")) && Current.Contains(TEXT("content: Audio settings content")));Hold(TEXT("Gamepad_RightShoulder"));break;
            case 4: Test->TestTrue(TEXT("Next tab selects Video"),Current.Contains(TEXT("tab: Video")) && Current.Contains(TEXT("content: Video settings content")));Hold(TEXT("Gamepad_LeftShoulder"));break;
            case 5: Test->TestTrue(TEXT("Previous tab selects Audio"),Current.Contains(TEXT("tab: Audio")) && Current.Contains(TEXT("content: Audio settings content")));Hold(TEXT("Gamepad_FaceButton_Right"));break;
            case 6: Test->TestTrue(TEXT("Modal Back preserves paused parent and disabled control"),Current.Contains(TEXT("paused: yes")) && Current.Contains(TEXT("disabled clicks: 0")));Test->TestTrue(TEXT("Back restores parent screen"),Current.Contains(TEXT("screen: Pause")));Hold(TEXT("Gamepad_FaceButton_Right"));break;
            case 7: Test->TestTrue(TEXT("Back resumes gameplay"),Current.Contains(TEXT("screen: Gameplay")) && Current.Contains(TEXT("paused: no")));Hold(TEXT("Gamepad_RightX"),TEXT("0.75"));break;
            case 8: Test->TestFalse(TEXT("Camera action evaluated"),Current.Contains(TEXT("look calls: 0")));Test->TestFalse(TEXT("Camera rotation changed"),Current.Contains(TEXT("look yaw: 0.0")));Hold(TEXT("P"));break;
            case 9: Test->TestTrue(TEXT("Editor Escape refuses without stopping PIE"),UTurboMCPEditToolset::EditTurboMCPPlayInput(TEXT("pie:0"),TEXT("hold"),TEXT("Escape"),TEXT(""),TEXT("0.15")).Contains(TEXT("editor play command")));Test->TestTrue(TEXT("Keyboard reopens Pause"),Current.Contains(TEXT("screen: Pause")));Hold(TEXT("BackSpace"));break;
            case 10: Test->TestTrue(TEXT("Keyboard Back resumes gameplay"),Current.Contains(TEXT("screen: Gameplay")) && Current.Contains(TEXT("paused: no")));Fixture->Destroy();Fixture.Reset();break;
            }
            ++Step;return false;
        }
        const FString Result=UTurboMCPReadToolset::ReadTurboMCPPlayCheck(TEXT(""),TEXT(""));
        if (!Result.Contains(TEXT("played for"))) return false;
        Record(Result);
        // test-vision-workflow checks each listed warning: it ignores only a failed Epic telemetry request.
        Test->TestTrue(TEXT("No runtime errors"),Result.Contains(TEXT(" and 0 error(s) in the window")));return true;
    }
};

// Opens and closes a CommonUI menu for each of two local players in turn. After each step the other
// player must keep the same screen and input mode. It drives two PIE clients and split screen.
class FMenuIsolation
{
public:
    struct FSide
    {
        FString Token;
        TWeakObjectPtr<UWorld> World;
        int32 PlayerIndex=0;
        TWeakObjectPtr<AActor> Fixture={};
    };
    TArray<FSide> Sides;
    FAutomationTestBase* Test=nullptr;
    TFunction<void(const FString&)> Record;
    // Call after normal ticks. Returns true when both players are done.
    bool Update()
    {
        const int32 Other=1-Current;
        const TCHAR* const Pause=TEXT("Gamepad_Special_Right");
        const TCHAR* const Back=TEXT("Gamepad_FaceButton_Right");
        if (Step==0)
        {
            if (!Sides[0].Fixture.IsValid()) for (FSide& Side:Sides) if (!Spawn(Side)) return true;
            Step=1;return false;
        }
        if (Step==1)
        {
            const FString Focus=UTurboMCPEditToolset::EditTurboMCPPlayInput(Sides[Current].Token,TEXT("focus"),TEXT(""),TEXT(""),TEXT(""));Record(Focus);
            Test->TestFalse(TEXT("Menu player takes focus"),Focus.StartsWith(TEXT("error:")));
            OtherMenu=Menu(Sides[Other]);
            Check(TEXT("before the menu"),TEXT("screen: Gameplay"),1);
            Hold(Pause);Step=2;return false;
        }
        if (Step==2)
        {
            Check(TEXT("after Pause"),TEXT("screen: Pause"),2);
            const FString Button=FocusedButton(Sides[Current]);
            if (Test->TestFalse(TEXT("The menu button has the focus of its player"),Button.IsEmpty()))
            {
                const FString Wrong=UTurboMCPEditToolset::EditTurboMCPMenuActivate(Sides[Other].Token,Button);Record(Wrong);
                Test->TestTrue(TEXT("The other player cannot press this button"),Wrong.StartsWith(TEXT("error: No runtime button")));
                const FString Activate=UTurboMCPEditToolset::EditTurboMCPMenuActivate(Sides[Current].Token,Button);Record(Activate);
                Test->TestTrue(TEXT("Menu activation is sent"),Activate.StartsWith(TEXT("menu activation requested")));
            }
            Step=3;return false;
        }
        if (Step==3) {Check(TEXT("after Settings"),TEXT("screen: Settings"),2);Hold(Back);Step=4;return false;}
        if (Step==4) {Check(TEXT("after the first Back"),TEXT("screen: Pause"),2);Hold(Back);Step=5;return false;}
        Check(TEXT("after the second Back"),TEXT("screen: Gameplay"),1);
        if (Current==1) {for (FSide& Side:Sides) if (Side.Fixture.IsValid()) Side.Fixture->Destroy();return true;}
        Current=1;Step=1;return false;
    }
private:
    int32 Current=0;
    int32 Step=0;
    FString OtherMenu;
    APlayerController* Controller(const FSide& Side) const
    {
        return Side.World.IsValid()?Side.World->GetGameInstance()->GetLocalPlayerByIndex(Side.PlayerIndex)->GetPlayerController(Side.World.Get()):nullptr;
    }
    bool Spawn(FSide& Side)
    {
        // CommonUI needs the Slate user of its player. Slate creates it on the first focus.
        Record(UTurboMCPEditToolset::EditTurboMCPPlayInput(Side.Token,TEXT("focus"),TEXT(""),TEXT(""),TEXT("")));
        UClass* Class=LoadClass<AActor>(nullptr,TEXT("/Script/TurboMCPTest.TurboMCPCommonPlayFixture"));
        const FIntProperty* Index=Class?FindFProperty<FIntProperty>(Class,TEXT("PlayerIndex")):nullptr;
        if (!Test->TestTrue(TEXT("Menu fixture class"),Index && Side.World.IsValid())) return false;
        AActor* Actor=Side.World->SpawnActorDeferred<AActor>(Class,FTransform::Identity);
        if (!Test->TestNotNull(TEXT("Menu fixture"),Actor)) return false;
        Index->SetPropertyValue_InContainer(Actor,Side.PlayerIndex);
        Actor->FinishSpawning(FTransform::Identity);
        Side.Fixture=Actor;
        return true;
    }
    // The fixture facts that input to another player must not change. The pause state is shared, so it is not one.
    FString Menu(const FSide& Side)
    {
        struct {FString ReturnValue;} Args;
        if (!Side.Fixture.IsValid()) return TEXT("fixture missing");
        Side.Fixture->ProcessEvent(Side.Fixture->FindFunctionChecked(TEXT("Describe")),&Args);
        Record(FString::Printf(TEXT("player %d of %s: %s"),Side.PlayerIndex,*Side.World->GetPathName(),*Args.ReturnValue));
        TArray<FString> Fields;Args.ReturnValue.ParseIntoArray(Fields,TEXT("; "));
        FString Out;
        for (const FString& Field:Fields)
            if (Field.StartsWith(TEXT("screen:")) || Field.StartsWith(TEXT("tab:")) || Field.StartsWith(TEXT("pauses:")) || Field.StartsWith(TEXT("routing mode:"))) Out+=Field+TEXT("; ");
        return Out;
    }
    void Check(const TCHAR* When,const TCHAR* Screen,int32 ActiveWidgets)
    {
        const FString Own=Menu(Sides[Current]);
        Test->TestTrue(FString::Printf(TEXT("Player %d %s: %s"),Current,When,Screen),Own.Contains(Screen));
        Test->TestEqual(FString::Printf(TEXT("The other player keeps its menu state %s"),When),Menu(Sides[1-Current]),OtherMenu);
        for (int32 Index=0;Index<2;++Index)
        {
            const FString State=UTurboMCPReadToolset::ReadTurboMCPPlayInputState(Sides[Index].Token,TEXT(""),0);
            const FString Expected=FString::Printf(TEXT("CommonUI active widgets: %d "),Index==Current?ActiveWidgets:1);
            if (!Test->TestTrue(FString::Printf(TEXT("State of player %d reads its own widgets %s"),Index,When),State.Contains(Expected))) Record(State);
        }
    }
    void Hold(const TCHAR* Key)
    {
        const FString Out=UTurboMCPEditToolset::EditTurboMCPPlayInput(Sides[Current].Token,TEXT("hold"),Key,TEXT(""),TEXT("0.15"));Record(Out);
        Test->TestTrue(FString::Printf(TEXT("%s is sent to player %d"),Key,Current),Out.StartsWith(TEXT("play input: routed ")));
    }
    FString FocusedButton(const FSide& Side) const
    {
        APlayerController* Player=Controller(Side);
        for (TObjectIterator<UUserWidget> It;It;++It)
            if (It->GetWorld()==Side.World.Get() && It->GetOwningPlayer()==Player && It->GetClass()->GetName()==TEXT("TurboMCPCommonPlayButton")
                && (It->HasUserFocus(Player) || It->HasUserFocusedDescendants(Player))) return It->GetPathName();
        return FString();
    }
};

// Reads the exact targets from discovery, in player order.
static TArray<FString> PlayTargetTokens(const FString& List)
{
    TArray<FString> Lines,Tokens;List.ParseIntoArrayLines(Lines);
    for (const FString& Line:Lines)
        if (Line.StartsWith(TEXT("target: "))) {FString Token,Tail;Line.Mid(8).Split(TEXT(";"),&Token,&Tail);Tokens.Add(Token);}
    return Tokens;
}

// The project setting "Skip Assigning Gamepad to Player 1", restored at the end of a test.
struct FSkipGamepadSetting
{
    const bool Saved=GetDefault<UGameMapsSettings>()->bOffsetPlayerGamepadIds;
    FSkipGamepadSetting() {Set(false);}
    ~FSkipGamepadSetting() {Set(Saved);}
    static void Set(bool Value) {GetMutableDefault<UGameMapsSettings>()->bOffsetPlayerGamepadIds=Value;}
};

// Two clients in one process. It owns only the PIE session it starts and never saves editor preferences or project assets.
class FPlayTargetProbe : public IAutomationLatentCommand
{
    FAutomationTestBase* Test;
    TStrongObjectPtr<ULevelEditorPlaySettings> Settings;
    TArray<FString> Tokens;
    TArray<TWeakObjectPtr<UWorld>> Worlds;
    int32 Stage=0;
    double Deadline=FPlatformTime::Seconds()+90;
    double Next=0;
    FMenuIsolation Menus;
    FString Evidence;
    FSkipGamepadSetting SkipGamepad;
    FString GamepadHold;
    int32 GamepadCase=0;
    int32 GamepadTarget=1;
    bool WasActive=false;
    bool OwnsPlay=false;
    // Both clients show one label. SL-01: the answer must say which client shows it and which window it did not search.
    const FString Label=TEXT("TMCPClientText_")+FGuid::NewGuid().ToString(EGuidFormats::Digits);
    TSharedPtr<FJsonObject> FindText(const FString& Text,const FString& Target=FString())
    {
        const FString Out=UTurboMCPReadToolset::ReadTurboMCPSlateText(Text,true,10,128,Target);Record(Out);
        TSharedPtr<FJsonObject> Json;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Out),Json) || !Json.IsValid())
        {Test->AddError(TEXT("Slate text answer is not JSON: ")+Out);return MakeShared<FJsonObject>();}
        return Json;
    }
    static TArray<FString> Rows(const TSharedPtr<FJsonObject>& Json,const TCHAR* List,const TCHAR* Field)
    {
        TArray<FString> Out;const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
        if (Json->TryGetArrayField(List,Values)) for (const TSharedPtr<FJsonValue>& Value:*Values) {FString Text;Value->AsObject()->TryGetStringField(Field,Text);Out.Add(Text);}
        return Out;
    }
    void CheckClientText()
    {
        TArray<FString> Names;
        for (int32 Index=0;Index<2;++Index)
        {
            Worlds[Index]->GetGameViewport()->AddViewportWidgetContent(SNew(STextBlock).Text(FText::FromString(Label)));
            Names.Add(FString::Printf(TEXT("pie:%d"),GEditor->GetWorldContextFromWorld(Worlds[Index].Get())->PIEInstance));
        }
        const TSharedPtr<FJsonObject> Both=FindText(Label);
        const TArray<FString> Owners=Rows(Both,TEXT("matches"),TEXT("playWorld"));
        Test->TestTrue(TEXT("Each client text names its own play world"),Owners.Num()==2 && Owners.Contains(Names[0]) && Owners.Contains(Names[1]));
        const TArray<FString> States=Rows(Both,TEXT("playWorlds"),TEXT("state"));
        Test->TestTrue(TEXT("Both play worlds are searched"),States.Num()==2 && States[0]==TEXT("searched") && States[1]==TEXT("searched"));
        for (int32 Index=0;Index<2;++Index)
            for (const FString& Target:{Names[Index],Tokens[Index]})
            {
                const TArray<FString> One=Rows(FindText(Label,Target),TEXT("matches"),TEXT("playWorld"));
                Test->TestTrue(TEXT("A target searches only its client"),One.Num()==1 && One[0]==Names[Index]);
            }
        Test->TestTrue(TEXT("An unknown target refuses"),UTurboMCPReadToolset::ReadTurboMCPSlateText(Label,true,10,128,TEXT("pie:999")).StartsWith(TEXT("error:")));
    }
    // The last check of the session: a minimized client can lose its focus.
    void CheckMinimizedClient()
    {
        const TSharedPtr<SWindow> Window=FSlateApplication::Get().FindWidgetWindow(Worlds[1]->GetGameViewport()->GetGameViewportWidget().ToSharedRef());
        if (!Test->TestTrue(TEXT("The second client has a window"),Window.IsValid())) return;
        Window->Minimize();
        if (!Test->TestTrue(TEXT("The second client is minimized"),Window->IsWindowMinimized())) return;
        const FString Name=FString::Printf(TEXT("pie:%d"),GEditor->GetWorldContextFromWorld(Worlds[1].Get())->PIEInstance);
        const TSharedPtr<FJsonObject> Json=FindText(Label+TEXT("_Absent"));
        const FString Finding=Json->GetStringField(TEXT("finding"));
        Test->TestTrue(TEXT("A minimized client makes the absence unknown"),Finding.StartsWith(TEXT("unknown")) && Finding.Contains(Name+TEXT(" (windowSkipped)")));
        Test->TestTrue(TEXT("The minimized window is listed as skipped"),Rows(Json,TEXT("windows"),TEXT("skipReason")).Contains(TEXT("minimized")));
        const TSharedPtr<FJsonObject> Targeted=FindText(Label,Name);
        Test->TestTrue(TEXT("A minimized target is unknown, not absent"),Targeted->GetStringField(TEXT("finding")).StartsWith(TEXT("unknown")));
    }
    void Record(const FString& Text)
    {
        Evidence+=Text+TEXT("\n");
        FFileHelper::SaveStringToFile(Evidence,*FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("TurboMCP/Workflow/play-clients.txt")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
    }
public:
    explicit FPlayTargetProbe(FAutomationTestBase* InTest):Test(InTest) {}
    ~FPlayTargetProbe()
    {
        if (OwnsPlay && GEditor) GEditor->RequestEndPlayMap();
        if (Stage>1 && FSlateApplication::IsInitialized()) FSlateApplication::Get().OnApplicationActivationChanged(WasActive);
    }
    bool Update() override
    {
        if (FPlatformTime::Seconds()>Deadline) {Test->AddError(TEXT("PIE target probe timed out."));return true;}
        if (FPlatformTime::Seconds()<Next) return false;
        if (Stage==0)
        {
            if (GEditor->IsPlaySessionInProgress()) {Test->AddError(TEXT("Target probe requires an idle editor."));return true;}
            Settings.Reset(DuplicateObject<ULevelEditorPlaySettings>(GetDefault<ULevelEditorPlaySettings>(),GetTransientPackage()));
            Settings->SetRunUnderOneProcess(true); Settings->SetPlayNumberOfClients(2); Settings->SetPlayNetMode(PIE_ListenServer);
            FRequestPlaySessionParams Params;
            Params.WorldType=EPlaySessionWorldType::PlayInEditor;
            Params.SessionDestination=EPlaySessionDestinationType::InProcess;
            Params.EditorPlaySettings=Settings.Get();
            GEditor->RequestPlaySession(Params); OwnsPlay=true; Stage=1; return false;
        }
        if (Stage==1)
        {
            Worlds.Reset();
            for (const FWorldContext& Context:GEditor->GetWorldContexts())
                if (Context.WorldType==EWorldType::PIE && Context.World() && Context.World()->GetFirstPlayerController()
                    && Context.World()->GetGameInstance() && Context.World()->GetGameInstance()->GetLocalPlayers().Num()==1
                    && Context.World()->GetGameViewport() && Context.World()->GetGameViewport()->GetGameViewportWidget().IsValid()) Worlds.Add(Context.World());
            if (Worlds.Num()!=2) return false;
            const FString List=UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("list"));Record(List);
            Tokens=PlayTargetTokens(List);
            if (!Test->TestEqual(TEXT("Two local targets discovered"),Tokens.Num(),2)) return true;
            Test->TestTrue(TEXT("Legacy alias refuses ambiguity"),UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0")).Contains(TEXT("exactly one live PIE world")));
            // Match tokens by reported world identity, not context ordering.
            if (!UTurboMCPReadToolset::ReadTurboMCPPlayInputState(Tokens[0]).Contains(Worlds[0]->GetPathName())) Swap(Tokens[0],Tokens[1]);
            for (int32 Index=0;Index<2;++Index)
                Test->TestTrue(TEXT("Token resolves exact world"),UTurboMCPReadToolset::ReadTurboMCPPlayInputState(Tokens[Index]).Contains(Worlds[Index]->GetPathName()));
            WasActive=FSlateApplication::Get().IsActive();FSlateApplication::Get().OnApplicationActivationChanged(true);
            Record(UTurboMCPEditToolset::EditTurboMCPPlayInput(Tokens[0],TEXT("focus"),TEXT(""),TEXT(""),TEXT("")));
            const FString Hold=UTurboMCPEditToolset::EditTurboMCPPlayInput(Tokens[0],TEXT("hold"),TEXT("K"),TEXT(""),TEXT("1"));Record(Hold);
            Test->TestFalse(TEXT("Selected-client hold admitted"),Hold.StartsWith(TEXT("error:")));
            const FString WrongRelease=UTurboMCPEditToolset::EditTurboMCPPlayInput(Tokens[1],TEXT("release"),TEXT(""),TEXT(""),TEXT(""));Record(WrongRelease);
            Test->TestTrue(TEXT("Other client cannot release owned input"),WrongRelease.Contains(TEXT("another")));
            // The console target selects only the exec world: the answer must name the other client and the editor.
            const FWorldContext* TargetContext=GEditor->GetWorldContextFromWorld(Worlds[0].Get());
            const FWorldContext* OtherContext=GEditor->GetWorldContextFromWorld(Worlds[1].Get());
            if (Test->TestTrue(TEXT("Both client world contexts exist"),TargetContext && OtherContext))
            {
                const FString Client=FString::Printf(TEXT("pie:%d"),TargetContext->PIEInstance);
                const FString Prefix=TEXT("Other live worlds in this process: ");
                for (const FString& Text:{UTurboMCPPreviewToolset::PreviewTurboMCPDiagnosticConsole(Client,TEXT("Log list LogTemp")),
                    UTurboMCPPreviewToolset::PreviewTurboMCPDiagnosticConsole(Client,TEXT("Log LogTemp log"))})
                {
                    Record(Text);
                    TArray<FString> ConsoleLines,Listed;Text.ParseIntoArrayLines(ConsoleLines);
                    for (const FString& Candidate:ConsoleLines) if (Candidate.StartsWith(Prefix)) Candidate.RightChop(Prefix.Len()).ParseIntoArray(Listed,TEXT(", "));
                    Test->TestTrue(TEXT("Named-client console answer states process-wide scope"),Text.Contains(TEXT("Scope: process-wide")));
                    Test->TestTrue(TEXT("Named-client console answer names the editor and the other client, not the target"),
                        Listed.Contains(TEXT("editor")) && Listed.Contains(FString::Printf(TEXT("pie:%d"),OtherContext->PIEInstance)) && !Listed.Contains(Client));
                }
            }
            Stage=2;Next=FPlatformTime::Seconds()+0.15;return false;
        }
        if (Stage==2)
        {
            Test->TestTrue(TEXT("Selected player received key"),Worlds[0]->GetFirstPlayerController()->IsInputKeyDown(EKeys::K));
            Test->TestFalse(TEXT("Other player did not receive key"),Worlds[1]->GetFirstPlayerController()->IsInputKeyDown(EKeys::K));
            Record(UTurboMCPEditToolset::EditTurboMCPPlayInput(Tokens[0],TEXT("release"),TEXT(""),TEXT(""),TEXT("")));
            Stage=3;return false;
        }
        if (Stage==3)
        {
            // Gamepad to each client in turn, with the skip setting off and then on. Each client has one player,
            // so the setting has no next player to redirect to, and each hold must reach its own client.
            GamepadTarget=1-GamepadCase%2;
            FSkipGamepadSetting::Set(GamepadCase>=2);
            // An axis, not a face button: CommonUI consumes face buttons as UI actions before the player.
            Record(UTurboMCPEditToolset::EditTurboMCPPlayInput(Tokens[GamepadTarget],TEXT("focus"),TEXT(""),TEXT(""),TEXT("")));
            GamepadHold=UTurboMCPEditToolset::EditTurboMCPPlayInput(Tokens[GamepadTarget],TEXT("hold"),TEXT("Gamepad_RightX"),TEXT("0.5"),TEXT("1"));Record(GamepadHold);
            Stage=4;Next=FPlatformTime::Seconds()+0.15;return false;
        }
        if (Stage==4)
        {
            const bool SelectedDown=Worlds[GamepadTarget]->GetFirstPlayerController()->GetInputAnalogKeyState(EKeys::Gamepad_RightX)!=0.f;
            const bool OtherDown=Worlds[1-GamepadTarget]->GetFirstPlayerController()->GetInputAnalogKeyState(EKeys::Gamepad_RightX)!=0.f;
            Test->TestFalse(TEXT("Gamepad input did not reach the other client"),OtherDown);
            Test->TestTrue(FString::Printf(TEXT("Gamepad hold for client %d is admitted: %s"),GamepadTarget,*GamepadHold),GamepadHold.StartsWith(TEXT("play input: routed ")));
            Test->TestTrue(TEXT("Selected client received the gamepad axis"),SelectedDown);
            Record(UTurboMCPReadToolset::ReadTurboMCPPlayInputState(Tokens[GamepadTarget]));
            Record(UTurboMCPEditToolset::EditTurboMCPPlayInput(Tokens[GamepadTarget],TEXT("release"),TEXT(""),TEXT(""),TEXT("")));
            if (++GamepadCase<4) {Stage=3;return false;}
            FSkipGamepadSetting::Set(false);
            // Each client window is captured by its token.
            for (int32 Index=0;Index<2;++Index)
            {
                const FString Capture=UTurboMCPLookToolset::LookTurboMCPCapture(TEXT(""),TEXT(""),TEXT("viewport"),Tokens[Index],TEXT(""));Record(Capture);
                Test->TestTrue(TEXT("Client capture names its world"),Capture.Contains(TEXT("\nimage: ")) && Capture.Contains(TEXT("world: ")+Worlds[Index]->GetPathName()));
            }
            CheckClientText();
            const FString Ambiguous=UTurboMCPLookToolset::LookTurboMCPCapture(TEXT(""),TEXT(""),TEXT("viewport"),TEXT("pie"),TEXT(""));Record(Ambiguous);
            Test->TestTrue(TEXT("A capture that names no client refuses and names discovery"),Ambiguous.StartsWith(TEXT("error:")) && Ambiguous.Contains(TEXT("Target=list")));
            Menus.Test=Test;Menus.Record=[this](const FString& Text){Record(Text);};
            Menus.Sides={{Tokens[0],Worlds[0],0},{Tokens[1],Worlds[1],0}};
            Stage=5;return false;
        }
        if (Stage==5)
        {
            if (!Worlds[0].IsValid() || !Worlds[1].IsValid()) {Test->AddError(TEXT("A client ended early."));return true;}
            Next=FPlatformTime::Seconds()+0.5;
            if (Menus.Update()) {CheckMinimizedClient();GEditor->RequestEndPlayMap();Stage=6;}
            return false;
        }
        if (GEditor->IsPlaySessionInProgress()) return false;
        OwnsPlay=false;
        for (const FString& Token:Tokens)
            Test->TestTrue(TEXT("Ended-session token refuses"),UTurboMCPReadToolset::ReadTurboMCPPlayInputState(Token).StartsWith(TEXT("error:")));
        const FString EditorConsole=UTurboMCPPreviewToolset::PreviewTurboMCPDiagnosticConsole(TEXT("editor"),TEXT("Log list LogTemp"));Record(EditorConsole);
        Test->TestTrue(TEXT("Console names no other world after play ends"),EditorConsole.Contains(TEXT("Other live worlds in this process: none")));
        Record(TEXT("Two-client probe finished; assertions determine result."));return true;
    }
};

// Two local players in one PIE client. Input, state and capture must use the player that the request names.
class FSplitScreenLoop : public IAutomationLatentCommand
{
    FAutomationTestBase* Test;
    TWeakObjectPtr<UWorld> World;
    TArray<FString> Tokens;
    FMenuIsolation Menus;
    FString Evidence;
    FSkipGamepadSetting SkipGamepad;
    FPlatformUserId SecondUser=PLATFORMUSERID_NONE;
    int32 Stage=0;
    double Next=FPlatformTime::Seconds()+2;
    double Deadline=FPlatformTime::Seconds()+90;
    bool SecondHadDevice=false;
    bool RestoreActive=false;
    bool WasActive=false;
    void Record(const FString& Text)
    {
        Evidence+=Text+TEXT("\n");
        FFileHelper::SaveStringToFile(Evidence,*FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("TurboMCP/Workflow/split-screen.txt")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
    }
    FString Input(const FString& Target,const TCHAR* Action,const TCHAR* Key=TEXT(""),const TCHAR* Value=TEXT(""),const TCHAR* Seconds=TEXT(""))
    {
        const FString Out=UTurboMCPEditToolset::EditTurboMCPPlayInput(Target,Action,Key,Value,Seconds);Record(Out);return Out;
    }
    APlayerController* Player(int32 Index) const {return World->GetGameInstance()->GetLocalPlayerByIndex(Index)->GetPlayerController(World.Get());}
    void HoldAxis(int32 Index)
    {
        Test->TestFalse(TEXT("Focus of the named player"),Input(Tokens[Index],TEXT("focus")).StartsWith(TEXT("error:")));
        const FString Out=Input(Tokens[Index],TEXT("hold"),TEXT("Gamepad_RightX"),TEXT("0.5"),TEXT("1"));
        Test->TestTrue(TEXT("The answer names the player that got the axis"),Out.Contains(FString::Printf(TEXT("for player %d,"),Index)));
    }
    void CheckAxis(int32 Index)
    {
        Test->TestTrue(TEXT("The named player got the axis"),Player(Index)->GetInputAnalogKeyState(EKeys::Gamepad_RightX)!=0.f);
        Test->TestEqual(TEXT("The other player did not get the axis"),Player(1-Index)->GetInputAnalogKeyState(EKeys::Gamepad_RightX),0.f);
        Input(Tokens[Index],TEXT("release"));
    }
    FIntPoint CaptureSize(const FString& Target,FString& Out)
    {
        Out=UTurboMCPLookToolset::LookTurboMCPCapture(TEXT(""),TEXT(""),TEXT("viewport"),Target,TEXT(""));Record(Out);
        Test->TestTrue(TEXT("Viewport capture: ")+Target,Out.Contains(TEXT("\nimage: ")));
        FString Before,After,Width,Height;
        if (!Out.Split(TEXT("\nsize: "),&Before,&After) || !After.Split(TEXT("x"),&Width,&Height)) return FIntPoint::ZeroValue;
        return FIntPoint(FCString::Atoi(*Width),FCString::Atoi(*Height));
    }
    void CheckCaptures()
    {
        FString Whole,First,Second;
        const FIntPoint All=CaptureSize(TEXT("pie"),Whole),A=CaptureSize(Tokens[0],First),B=CaptureSize(Tokens[1],Second);
        Test->TestTrue(TEXT("The whole capture names both players"),Whole.Contains(TEXT("2 local players exist")) && Whole.Contains(Tokens[0]) && Whole.Contains(Tokens[1]));
        Test->TestTrue(TEXT("A player capture names its player"),First.Contains(TEXT("player 0 of 2")) && Second.Contains(TEXT("player 1 of 2")));
        const bool Rows=A.X==All.X && B.X==All.X && FMath::Abs(A.Y+B.Y-All.Y)<=1;
        const bool Columns=A.Y==All.Y && B.Y==All.Y && FMath::Abs(A.X+B.X-All.X)<=1;
        Test->TestTrue(TEXT("The two player areas make the whole image"),All.X>0 && A.X>0 && A.Y>0 && B.X>0 && B.Y>0 && (Rows || Columns));
    }
public:
    explicit FSplitScreenLoop(FAutomationTestBase* InTest):Test(InTest) {}
    ~FSplitScreenLoop() {if (RestoreActive && FSlateApplication::IsInitialized()) FSlateApplication::Get().OnApplicationActivationChanged(WasActive);}
    bool Update() override
    {
        const double Now=FPlatformTime::Seconds();if (Now<Next) return false;Next=Now+0.5;
        if (Now>Deadline) {Test->AddError(TEXT("Split-screen workflow timed out."));return true;}
        if (Stage>0 && Stage<7 && !World.IsValid()) {Test->AddError(TEXT("The play session ended early."));return true;}
        switch (Stage)
        {
        case 0:
            if (!GEditor || !GEditor->PlayWorld || !GEditor->PlayWorld->GetFirstPlayerController()) return false;
            World=GEditor->PlayWorld;
            if (!Test->TestNotNull(TEXT("Second local player"),UGameplayStatics::CreatePlayer(World.Get(),-1,true))) return true;
            Stage=1;return false;
        case 1:
        {
            const FString List=UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("list"));Record(List);
            Tokens=PlayTargetTokens(List);
            if (!Test->TestEqual(TEXT("Two players discovered"),Tokens.Num(),2)) return true;
            WasActive=FSlateApplication::Get().IsActive();RestoreActive=true;FSlateApplication::Get().OnApplicationActivationChanged(true);
            SecondUser=World->GetGameInstance()->GetLocalPlayerByIndex(1)->GetPlatformUserId();
            SecondHadDevice=IPlatformInputDeviceMapper::Get().GetPrimaryInputDeviceForUser(SecondUser).IsValid();
            const FString Alias=UTurboMCPReadToolset::ReadTurboMCPPlayInputState(TEXT("pie:0"),TEXT(""),0);Record(Alias);
            Test->TestTrue(TEXT("A read that names no player says which player it used"),Alias.Contains(TEXT("2 local players exist; this answer is for player 0")) && Alias.Contains(Tokens[0]));
            Test->TestTrue(TEXT("An input that names no player refuses"),Input(TEXT("pie:0"),TEXT("hold"),TEXT("K"),TEXT(""),TEXT("0.1")).StartsWith(TEXT("error: pie:0 requires exactly one local player")));
            const FString State=UTurboMCPReadToolset::ReadTurboMCPPlayInputState(Tokens[1],TEXT(""),0);Record(State);
            Test->TestTrue(TEXT("The second player is readable before its first input"),State.Contains(TEXT("\nplayer: 1;")) && !State.Contains(TEXT("player selection:")));
            Test->TestEqual(TEXT("A read maps no device"),IPlatformInputDeviceMapper::Get().GetPrimaryInputDeviceForUser(SecondUser).IsValid(),SecondHadDevice);
            Input(Tokens[1],TEXT("focus"));
            const FString Hold=Input(Tokens[1],TEXT("hold"),TEXT("K"),TEXT(""),TEXT("1"));
            Test->TestTrue(TEXT("The answer names the second player"),Hold.Contains(TEXT("for player 1,")));
            Test->TestEqual(TEXT("The answer discloses a virtual device"),Hold.Contains(TEXT("input device: virtual")),!SecondHadDevice);
            Stage=2;return false;
        }
        case 2:
            Test->TestTrue(TEXT("The second player got the key"),Player(1)->IsInputKeyDown(EKeys::K));
            Test->TestFalse(TEXT("The first player did not get the key"),Player(0)->IsInputKeyDown(EKeys::K));
            Test->TestTrue(TEXT("The first player state says that the key went elsewhere"),UTurboMCPReadToolset::ReadTurboMCPPlayInputState(Tokens[0],TEXT(""),0).Contains(TEXT("last synthetic key: K (sent to another target)")));
            Input(Tokens[1],TEXT("release"));HoldAxis(1);Stage=3;return false;
        case 3:
        {
            CheckAxis(1);
            // Unreal gives the gamepad of player 0 to player 1 with this project setting.
            Input(Tokens[0],TEXT("focus"));
            {
                TGuardValue<bool> Offset(GetMutableDefault<UGameMapsSettings>()->bOffsetPlayerGamepadIds,true);
                Test->TestTrue(TEXT("A redirected gamepad key refuses"),Input(Tokens[0],TEXT("hold"),TEXT("Gamepad_RightX"),TEXT("0.5"),TEXT("1")).Contains(TEXT("would redirect this input to the next local player")));
            }
            // The same key is admitted without the setting.
            HoldAxis(0);Stage=4;return false;
        }
        case 4:
            CheckAxis(0);
            Menus.Test=Test;Menus.Record=[this](const FString& Text){Record(Text);};
            Menus.Sides={{Tokens[0],World,0},{Tokens[1],World,1}};
            CheckCaptures();Stage=5;return false;
        case 5:
            if (Menus.Update()) Stage=6;
            return false;
        default: break;
        }
        const FString Result=UTurboMCPReadToolset::ReadTurboMCPPlayCheck(TEXT(""),TEXT(""));
        if (!Result.Contains(TEXT("played for"))) {Stage=7;return false;}
        Record(Result);
        // test-play-targets checks each listed warning.
        Test->TestTrue(TEXT("No runtime errors"),Result.Contains(TEXT(" and 0 error(s) in the window")));
        Test->TestEqual(TEXT("Play end removes the virtual device"),IPlatformInputDeviceMapper::Get().GetPrimaryInputDeviceForUser(SecondUser).IsValid(),SecondHadDevice);
        Test->TestTrue(TEXT("An ended player refuses a capture"),UTurboMCPLookToolset::LookTurboMCPCapture(TEXT(""),TEXT(""),TEXT("viewport"),Tokens[1],TEXT("")).StartsWith(TEXT("error:")));
        return true;
    }
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPSplitScreenTest,"TurboMCP.Workflow.SplitScreen",EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPSplitScreenTest::RunTest(const FString&)
{
    TurboMCPPlayTest::IgnoreReaderFixtureErrors();
    const FString Start=UTurboMCPReadToolset::ReadTurboMCPPlayCheck(TEXT("35"),TEXT(""));
    if (Start.StartsWith(TEXT("error:")) || Start.Contains(TEXT("already playing"))) {AddError(Start);return false;}
    ADD_LATENT_AUTOMATION_COMMAND(FSplitScreenLoop(this));return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPPlayClientsTest,"TurboMCP.Workflow.PlayClients",EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPPlayClientsTest::RunTest(const FString&)
{
    ADD_LATENT_AUTOMATION_COMMAND(FPlayTargetProbe(this));return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTurboMCPCommonPlayTest,"TurboMCP.Workflow.CommonPlay",EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FTurboMCPCommonPlayTest::RunTest(const FString&)
{
    TestTrue(TEXT("Invocation without PIE refuses"),UTurboMCPPreviewToolset::PreviewTurboMCPPlayInvoke(TEXT("/Missing"),TEXT("/Missing"),TEXT("RecordEvent"),TEXT("{}")).Contains(TEXT("live in-process PIE")));
    TurboMCPPlayTest::IgnoreReaderFixtureErrors();
    FString Start=UTurboMCPReadToolset::ReadTurboMCPPlayCheck(TEXT("55"),TEXT(""));
    if (Start.StartsWith(TEXT("error:")) || Start.Contains(TEXT("already playing"))) {AddError(Start);return false;}
    ADD_LATENT_AUTOMATION_COMMAND(FCommonPlayLoop(this));return true;
}
#endif
