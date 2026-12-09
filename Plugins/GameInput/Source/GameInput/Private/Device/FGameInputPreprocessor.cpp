/**
 * @file FGameInputPreprocessor.cpp
 * @brief Slate IInputProcessor 物理设备采集预处理器私有实现
 */

#include "Device/FGameInputPreprocessor.h"

#include "HAL/PlatformTime.h"
#include "Input/Events.h"
#include "System/UGameInputDeviceSubsystem.h"

FGameInputPreprocessor::FGameInputPreprocessor(UGameInputDeviceSubsystem* InOwnerSubsystem)
    : OwnerSubsystemWeak(InOwnerSubsystem) {
}

void FGameInputPreprocessor::Tick(
    [[maybe_unused]] const float DeltaTime,
    [[maybe_unused]] FSlateApplication& SlateApp,
    [[maybe_unused]] TSharedRef<ICursor> Cursor
) {
}

bool FGameInputPreprocessor::HandleKeyDownEvent(FSlateApplication& SlateApp, const FKeyEvent& InKeyEvent) {
    FGameInputDeviceEvent Event;
    if (ClassifyKeyDown(InKeyEvent.GetKey(), FPlatformTime::Seconds(), Event)) {
        TryDispatchSlateEvent(SlateApp, InKeyEvent.GetUserIndex(), Event);
    }
    return false;
}

bool FGameInputPreprocessor::HandleAnalogInputEvent(
    FSlateApplication& SlateApp,
    const FAnalogInputEvent& InAnalogInputEvent
) {
    FGameInputDeviceEvent Event;
    if (ClassifyAnalog(
            InAnalogInputEvent.GetKey(),
            InAnalogInputEvent.GetAnalogValue(),
            FPlatformTime::Seconds(),
            Event
        )) {
        TryDispatchSlateEvent(SlateApp, InAnalogInputEvent.GetUserIndex(), Event);
    }
    return false;
}

bool FGameInputPreprocessor::HandleMouseMoveEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) {
    const FGameInputDeviceEvent Event = ClassifyPointerMove(
        MouseEvent.GetCursorDelta(),
        MouseEvent.IsTouchEvent(),
        FPlatformTime::Seconds()
    );
    TryDispatchSlateEvent(SlateApp, MouseEvent.GetUserIndex(), Event);
    return false;
}

bool FGameInputPreprocessor::HandleMouseButtonDownEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) {
    const FGameInputDeviceEvent Event = ClassifyPointerDown(
        MouseEvent.GetEffectingButton(),
        MouseEvent.IsTouchEvent(),
        FPlatformTime::Seconds()
    );
    TryDispatchSlateEvent(SlateApp, MouseEvent.GetUserIndex(), Event);
    return false;
}

bool FGameInputPreprocessor::HandleMouseWheelOrGestureEvent(
    FSlateApplication& SlateApp,
    const FPointerEvent& InWheelEvent,
    [[maybe_unused]] const FPointerEvent* InGestureEvent
) {
    TryDispatchSlateEvent(SlateApp, InWheelEvent.GetUserIndex(), ClassifyMouseWheel(FPlatformTime::Seconds()));
    return false;
}

bool FGameInputPreprocessor::ClassifyKeyDown(
    const FKey& Key,
    double TimestampSeconds,
    FGameInputDeviceEvent& OutEvent
) {
    if (!Key.IsValid()) {
        return false;
    }

    OutEvent = FGameInputDeviceEvent();
    OutEvent.EventType = EGameInputRawEventType::KeyDown;
    OutEvent.TimestampSeconds = TimestampSeconds;
    OutEvent.ReasonName = Key.GetFName();

    if (Key.IsGamepadKey()) {
        OutEvent.SourceDevice = EGameInputDeviceType::Gamepad;
        OutEvent.SourceGamepadFamily = ResolveGamepadFamily(Key);
    } else if (Key.IsTouch()) {
        OutEvent.SourceDevice = EGameInputDeviceType::Touch;
    } else {
        OutEvent.SourceDevice = EGameInputDeviceType::KeyboardMouse;
    }
    return true;
}

bool FGameInputPreprocessor::ClassifyAnalog(
    const FKey& Key,
    float AnalogValue,
    double TimestampSeconds,
    FGameInputDeviceEvent& OutEvent
) {
    if (!Key.IsGamepadKey()) {
        return false;
    }

    OutEvent = FGameInputDeviceEvent();
    OutEvent.EventType = EGameInputRawEventType::AnalogAxis;
    OutEvent.SourceDevice = EGameInputDeviceType::Gamepad;
    OutEvent.SourceGamepadFamily = ResolveGamepadFamily(Key);
    OutEvent.AnalogAbsValue = FMath::Abs(AnalogValue);
    OutEvent.TimestampSeconds = TimestampSeconds;
    OutEvent.ReasonName = Key.GetFName();
    return true;
}

FGameInputDeviceEvent FGameInputPreprocessor::ClassifyPointerMove(
    const FVector2D& Delta,
    bool bIsTouch,
    double TimestampSeconds
) {
    FGameInputDeviceEvent Event;
    Event.TimestampSeconds = TimestampSeconds;
    Event.MouseDelta = Delta;
    if (bIsTouch) {
        Event.EventType = EGameInputRawEventType::Touch;
        Event.SourceDevice = EGameInputDeviceType::Touch;
        Event.ReasonName = FName(TEXT("TouchMove"));
    } else {
        Event.EventType = EGameInputRawEventType::MouseMove;
        Event.SourceDevice = EGameInputDeviceType::KeyboardMouse;
        Event.ReasonName = FName(TEXT("MouseMove"));
    }
    return Event;
}

FGameInputDeviceEvent FGameInputPreprocessor::ClassifyPointerDown(
    const FKey& EffectingButton,
    bool bIsTouch,
    double TimestampSeconds
) {
    FGameInputDeviceEvent Event;
    Event.TimestampSeconds = TimestampSeconds;
    if (bIsTouch) {
        Event.EventType = EGameInputRawEventType::Touch;
        Event.SourceDevice = EGameInputDeviceType::Touch;
        Event.ReasonName = FName(TEXT("TouchDown"));
    } else {
        Event.EventType = EGameInputRawEventType::MouseButton;
        Event.SourceDevice = EGameInputDeviceType::KeyboardMouse;
        Event.ReasonName = EffectingButton.GetFName();
    }
    return Event;
}

FGameInputDeviceEvent FGameInputPreprocessor::ClassifyMouseWheel(double TimestampSeconds) {
    FGameInputDeviceEvent Event;
    Event.EventType = EGameInputRawEventType::MouseButton;
    Event.SourceDevice = EGameInputDeviceType::KeyboardMouse;
    Event.TimestampSeconds = TimestampSeconds;
    Event.ReasonName = FName(TEXT("MouseWheel"));
    return Event;
}

EGameGamepadFamily FGameInputPreprocessor::ResolveGamepadFamily(const FKey& Key) {
    const FString KeyName = Key.GetFName().ToString();
    if (KeyName.Contains(TEXT("PS4"), ESearchCase::IgnoreCase)
        || KeyName.Contains(TEXT("PS5"), ESearchCase::IgnoreCase)
        || KeyName.Contains(TEXT("DualSense"), ESearchCase::IgnoreCase)
        || KeyName.Contains(TEXT("PlayStation"), ESearchCase::IgnoreCase)) {
        return EGameGamepadFamily::PlayStation;
    }
    if (KeyName.Contains(TEXT("Switch"), ESearchCase::IgnoreCase)
        || KeyName.Contains(TEXT("JoyCon"), ESearchCase::IgnoreCase)
        || KeyName.Contains(TEXT("ProController"), ESearchCase::IgnoreCase)) {
        return EGameGamepadFamily::Switch;
    }
    if (KeyName.Contains(TEXT("Xbox"), ESearchCase::IgnoreCase)
        || KeyName.Contains(TEXT("XInput"), ESearchCase::IgnoreCase)) {
        return EGameGamepadFamily::Xbox;
    }
    return EGameGamepadFamily::Generic;
}

bool FGameInputPreprocessor::TryDispatchSlateEvent(
    const FSlateApplication& SlateApp,
    int32 UserIndex,
    const FGameInputDeviceEvent& Event
) const {
    UGameInputDeviceSubsystem* Subsystem = OwnerSubsystemWeak.Get();
    if (Subsystem != nullptr && Subsystem->ShouldAcceptSlateEvent(SlateApp, UserIndex)) {
        Subsystem->RouteDeviceEventBySlateUserIndex(UserIndex, Event);
    }
    return false;
}
