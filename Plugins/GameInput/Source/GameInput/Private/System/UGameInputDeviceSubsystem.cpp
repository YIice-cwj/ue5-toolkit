/**
 * @file UGameInputDeviceSubsystem.cpp
 * @brief GameInstance 级单例物理设备采集与分屏/多 PIE 路由子系统实现
 */

#include "System/UGameInputDeviceSubsystem.h"

#include "Config/UGameInputSettings.h"
#include "Device/FGameInputPreprocessor.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Application/SlateUser.h"
#include "System/UGameInputSubsystem.h"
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

    if (const UGameInputSettings* Settings = GetDefault<UGameInputSettings>()) {
        bPreprocessorEnabled = Settings->bEnableDevicePreprocessor;
    }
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
    int32 SlateUserIndex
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
    if (ActiveWindow.IsValid() && ActiveWindow != OwnWindow) {
        return false;
    }

    if (SlateUserIndex >= 0) {
        if (const TSharedPtr<SWidget> FocusedWidget = SlateApp.GetUserFocusedWidget(static_cast<uint32>(SlateUserIndex))) {
            const TSharedPtr<SWindow> FocusedWindow = SlateApp.FindWidgetWindow(FocusedWidget.ToSharedRef());
            if (FocusedWindow.IsValid() && FocusedWindow != OwnWindow) {
                return false;
            }
        }
    }

    return true;
}

bool UGameInputDeviceSubsystem::RouteDeviceEventBySlateUserIndex(
    int32 SlateUserIndex,
    const FGameInputDeviceEvent& Event
) {
    UGameInputSubsystem* TargetSubsystem = FindInputSubsystemForSlateUserIndex(SlateUserIndex);
    if (TargetSubsystem == nullptr) {
        return false;
    }
    return TargetSubsystem->ProcessDeviceEvent(Event);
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

    UGameInputSubsystem* TargetSubsystem = UGameInputSubsystem::Get(LocalPlayers[LocalPlayerIndex]);
    return TargetSubsystem != nullptr && TargetSubsystem->ProcessDeviceEvent(Event);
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

UGameInputSubsystem* UGameInputDeviceSubsystem::FindInputSubsystemForSlateUserIndex(int32 SlateUserIndex) const {
    const UGameInstance* GameInstance = GetGameInstance();
    if (GameInstance == nullptr) {
        return nullptr;
    }

    for (ULocalPlayer* LocalPlayer : GameInstance->GetLocalPlayers()) {
        if (!IsValid(LocalPlayer)) {
            continue;
        }
        const TSharedPtr<const FSlateUser> SlateUser = LocalPlayer->GetSlateUser();
        if (SlateUser.IsValid() && SlateUser->GetUserIndex() == SlateUserIndex) {
            return UGameInputSubsystem::Get(LocalPlayer);
        }
    }

    return nullptr;
}
