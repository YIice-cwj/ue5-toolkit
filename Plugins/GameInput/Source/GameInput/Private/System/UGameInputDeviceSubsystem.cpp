/**
 * @file UGameInputDeviceSubsystem.cpp
 * @brief GameInstance 级单例物理设备采集与分屏/多 PIE 路由子系统实现
 */

#include "System/UGameInputDeviceSubsystem.h"

#include "Config/UGameInputSettings.h"
#include "Device/FGameInputPreprocessor.h"
#include "Device/FInputDeviceTracker.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Application/SlateUser.h"
#include "GameFramework/InputDeviceSubsystem.h"
#include "System/UGameInputSubsystem.h"
#include "Widgets/SViewport.h"
#include "Widgets/SWindow.h"

UGameInputDeviceSubsystem* UGameInputDeviceSubsystem::Get(const UObject* WorldContextObject) {
    if (!IsValid(WorldContextObject)) {
        return nullptr;
    }

    if (const UGameInstance* DirectGI = Cast<UGameInstance>(WorldContextObject)) {
        return DirectGI->GetSubsystem<UGameInputDeviceSubsystem>();
    }

    const UWorld* World = WorldContextObject->GetWorld();
    if (World == nullptr) {
        return nullptr;
    }

    const UGameInstance* GI = World->GetGameInstance();
    return GI != nullptr ? GI->GetSubsystem<UGameInputDeviceSubsystem>() : nullptr;
}

bool UGameInputDeviceSubsystem::ShouldCreateSubsystem([[maybe_unused]] UObject* Outer) const {
    return !IsRunningDedicatedServer();
}

void UGameInputDeviceSubsystem::Initialize(FSubsystemCollectionBase& Collection) {
    Super::Initialize(Collection);

    bPreprocessorEnabled = GetDefault<UGameInputSettings>()->bEnableDevicePreprocessor;
    RegisterPreprocessorIfAllowed();
}

void UGameInputDeviceSubsystem::Deinitialize() {
    UnregisterPreprocessor();
    Super::Deinitialize();
}

void UGameInputDeviceSubsystem::SetDevicePreprocessorEnabled(bool bEnabled) {
    if (bPreprocessorEnabled == bEnabled) {
        return;
    }

    bPreprocessorEnabled = bEnabled;
    if (bPreprocessorEnabled) {
        RegisterPreprocessorIfAllowed();
    } else {
        UnregisterPreprocessor();
    }
}

bool UGameInputDeviceSubsystem::ShouldAcceptSlateEvent(
    const FSlateApplication& SlateApp,
    int32 SlateUserIndex,
    bool bIsMouseMove
) const {
    if (!bPreprocessorEnabled) {
        return false;
    }

    const UGameInstance* GameInstance = GetGameInstance();
    if (GameInstance == nullptr) {
        return false;
    }

    const UGameViewportClient* ViewportClient = GameInstance->GetGameViewportClient();
    if (ViewportClient == nullptr) {
        return true;
    }

    const TSharedPtr<SWindow> OwnWindow = ViewportClient->GetWindow();
    if (!OwnWindow.IsValid()) {
        return true;
    }

    const TSharedPtr<SWindow> ActiveWindow = SlateApp.GetActiveTopLevelWindow();
    const bool bActiveWindowMatches = !ActiveWindow.IsValid() || ActiveWindow == OwnWindow;

    TSharedPtr<SWidget> FocusedWidget;
    bool bFocusedWindowMatches = true;
    if (SlateUserIndex >= 0) {
        FocusedWidget = SlateApp.GetUserFocusedWidget(static_cast<uint32>(SlateUserIndex));
        if (FocusedWidget.IsValid()) {
            const TSharedPtr<SWindow> FocusedWindow = SlateApp.FindWidgetWindow(FocusedWidget.ToSharedRef());
            bFocusedWindowMatches = !FocusedWindow.IsValid() || FocusedWindow == OwnWindow;
        }
    }

    const TSharedPtr<SViewport> ViewportWidget = ViewportClient->GetGameViewportWidget();
    const bool bHasViewportWidget = ViewportWidget.IsValid();
    const bool bViewportHovered = bHasViewportWidget && ViewportWidget->IsHovered();
    const bool bViewportFocused = bHasViewportWidget
        && ((FocusedWidget == ViewportWidget) || SlateApp.HasFocusedDescendants(ViewportWidget.ToSharedRef()));
    const bool bViewportCaptured = bHasViewportWidget && ViewportWidget->HasMouseCapture();

    return EvaluateViewportEligibility(
        bActiveWindowMatches,
        bFocusedWindowMatches,
        bHasViewportWidget,
        bViewportHovered,
        bViewportFocused,
        bViewportCaptured,
        bIsMouseMove
    );
}

bool UGameInputDeviceSubsystem::EvaluateViewportEligibility(
    bool bActiveWindowMatches,
    bool bFocusedWindowMatches,
    bool bHasViewportWidget,
    bool bViewportHovered,
    bool bViewportFocused,
    bool bViewportHasMouseCapture,
    bool bIsMouseMove
) noexcept {
    if (!bActiveWindowMatches || !bFocusedWindowMatches) {
        return false;
    }
    if (!bHasViewportWidget) {
        return true;
    }
    if (bIsMouseMove) {
        return bViewportHovered || bViewportHasMouseCapture;
    }
    return bViewportFocused || bViewportHovered || bViewportHasMouseCapture;
}

bool UGameInputDeviceSubsystem::RouteDeviceEventBySlateUserIndex(
    int32 SlateUserIndex,
    const FGameInputDeviceEvent& Event
) {
    return DispatchDeviceEventToPlayer(FindLocalPlayerForSlateUserIndex(SlateUserIndex), Event);
}

bool UGameInputDeviceSubsystem::RouteDeviceEventToPlayerIndex(
    int32 LocalPlayerIndex,
    const FGameInputDeviceEvent& Event
) {
    const UGameInstance* GameInstance = GetGameInstance();
    if (GameInstance == nullptr) {
        return false;
    }

    const TArray<ULocalPlayer*>& LocalPlayers = GameInstance->GetLocalPlayers();
    if (!LocalPlayers.IsValidIndex(LocalPlayerIndex)) {
        return false;
    }

    return DispatchDeviceEventToPlayer(LocalPlayers[LocalPlayerIndex], Event);
}

void UGameInputDeviceSubsystem::RegisterPreprocessorIfAllowed() {
    if (!bPreprocessorEnabled || Preprocessor.IsValid() || IsRunningDedicatedServer()) {
        return;
    }

    if (!FSlateApplication::IsInitialized()) {
        return;
    }

    Preprocessor = MakeShared<FGameInputPreprocessor>(this);
    FSlateApplication::Get().RegisterInputPreProcessor(Preprocessor);
}

void UGameInputDeviceSubsystem::UnregisterPreprocessor() {
    if (!Preprocessor.IsValid()) {
        return;
    }

    if (FSlateApplication::IsInitialized()) {
        FSlateApplication::Get().UnregisterInputPreProcessor(Preprocessor);
    }
    Preprocessor.Reset();
}

bool UGameInputDeviceSubsystem::DispatchDeviceEventToPlayer(
    ULocalPlayer* LocalPlayer,
    const FGameInputDeviceEvent& Event
) {
    UGameInputSubsystem* TargetSubsystem = UGameInputSubsystem::Get(LocalPlayer);
    if (TargetSubsystem == nullptr) {
        return false;
    }

    FGameInputDeviceEvent ResolvedEvent = Event;
    if (ResolvedEvent.SourceDevice == EGameInputDeviceType::Gamepad
        && ResolvedEvent.SourceGamepadFamily == EGameGamepadFamily::None) {
        if (const UInputDeviceSubsystem* InputDeviceSub = UInputDeviceSubsystem::Get()) {
            const FHardwareDeviceIdentifier HardwareId =
                InputDeviceSub->GetMostRecentlyUsedHardwareDevice(LocalPlayer->GetPlatformUserId());
            EGameGamepadFamily ResolvedFamily =
                FGameInputPreprocessor::ResolveGamepadFamilyFromName(HardwareId.HardwareDeviceIdentifier);
            if (ResolvedFamily == EGameGamepadFamily::None) {
                ResolvedFamily = FGameInputPreprocessor::ResolveGamepadFamilyFromName(HardwareId.InputClassName);
            }
            ResolvedEvent.SourceGamepadFamily = ResolvedFamily;
        }
    }

    return TargetSubsystem->ProcessDeviceEvent(ResolvedEvent);
}

ULocalPlayer* UGameInputDeviceSubsystem::FindLocalPlayerForSlateUserIndex(int32 SlateUserIndex) const {
    const UGameInstance* GameInstance = GetGameInstance();
    if (GameInstance == nullptr) {
        return nullptr;
    }

    const bool bSlateInitialized = FSlateApplication::IsInitialized();
    for (ULocalPlayer* LocalPlayer : GameInstance->GetLocalPlayers()) {
        if (!IsValid(LocalPlayer)) {
            continue;
        }
        if (bSlateInitialized) {
            if (const TSharedPtr<const FSlateUser> SlateUser = LocalPlayer->GetSlateUser()) {
                if (SlateUser->GetUserIndex() == SlateUserIndex) {
                    return LocalPlayer;
                }
                continue;
            }
        }
        if (LocalPlayer->GetControllerId() == SlateUserIndex) {
            return LocalPlayer;
        }
    }

    return nullptr;
}
