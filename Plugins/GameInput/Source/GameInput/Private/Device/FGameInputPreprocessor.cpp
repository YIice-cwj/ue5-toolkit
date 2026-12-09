/**
 * @file FGameInputPreprocessor.cpp
 * @brief Slate IInputProcessor 物理设备采集预处理器私有实现
 */

#include "Device/FGameInputPreprocessor.h"

#include "HAL/PlatformTime.h"
#include "Input/Events.h"
#include "Misc/StringBuilder.h"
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
    if (InKeyEvent.IsRepeat()) {
        return false;
    }

    FGameInputDeviceEvent Event;
    if (ClassifyKeyDown(InKeyEvent.GetKey(), FPlatformTime::Seconds(), Event)) {
        DispatchSlateEvent(SlateApp, InKeyEvent.GetUserIndex(), Event);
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
        DispatchSlateEvent(SlateApp, InAnalogInputEvent.GetUserIndex(), Event);
    }
    return false;
}

bool FGameInputPreprocessor::HandleMouseMoveEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) {
    const FGameInputDeviceEvent Event = ClassifyPointerMove(
        MouseEvent.GetCursorDelta(),
        MouseEvent.IsTouchEvent(),
        FPlatformTime::Seconds()
    );
    DispatchSlateEvent(SlateApp, MouseEvent.GetUserIndex(), Event);
    return false;
}

bool FGameInputPreprocessor::HandleMouseButtonDownEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) {
    const FGameInputDeviceEvent Event = ClassifyPointerDown(
        MouseEvent.GetEffectingButton(),
        MouseEvent.IsTouchEvent(),
        FPlatformTime::Seconds()
    );
    DispatchSlateEvent(SlateApp, MouseEvent.GetUserIndex(), Event);
    return false;
}

bool FGameInputPreprocessor::HandleMouseWheelOrGestureEvent(
    FSlateApplication& SlateApp,
    const FPointerEvent& InWheelEvent,
    [[maybe_unused]] const FPointerEvent* InGestureEvent
) {
    DispatchSlateEvent(SlateApp, InWheelEvent.GetUserIndex(), ClassifyMouseWheel(FPlatformTime::Seconds()));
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

EGameGamepadFamily FGameInputPreprocessor::ResolveGamepadFamilyFromName(FName IdentifierName) {
    if (IdentifierName.IsNone()) {
        return EGameGamepadFamily::None;
    }

    TStringBuilder<128> NameBuffer;
    IdentifierName.AppendString(NameBuffer);
    const TCHAR* NamePtr = *NameBuffer;

    struct FFamilyToken {
        const TCHAR* Token;
        EGameGamepadFamily Family;
    };
    static constexpr FFamilyToken FamilyTokens[] = {
        { TEXT("PS4"), EGameGamepadFamily::PlayStation },
        { TEXT("PS5"), EGameGamepadFamily::PlayStation },
        { TEXT("DualSense"), EGameGamepadFamily::PlayStation },
        { TEXT("DualShock"), EGameGamepadFamily::PlayStation },
        { TEXT("PlayStation"), EGameGamepadFamily::PlayStation },
        { TEXT("Switch"), EGameGamepadFamily::Switch },
        { TEXT("JoyCon"), EGameGamepadFamily::Switch },
        { TEXT("ProController"), EGameGamepadFamily::Switch },
        { TEXT("Nintendo"), EGameGamepadFamily::Switch },
        { TEXT("Xbox"), EGameGamepadFamily::Xbox },
        { TEXT("XInput"), EGameGamepadFamily::Xbox }
    };

    for (const FFamilyToken& Entry : FamilyTokens) {
        if (FCString::Stristr(NamePtr, Entry.Token) != nullptr) {
            return Entry.Family;
        }
    }
    return EGameGamepadFamily::None;
}

EGameGamepadFamily FGameInputPreprocessor::ResolveGamepadFamily(const FKey& Key) {
    return ResolveGamepadFamilyFromName(Key.GetFName());
}

void FGameInputPreprocessor::DispatchSlateEvent(
    const FSlateApplication& SlateApp,
    int32 UserIndex,
    const FGameInputDeviceEvent& Event
) const {
    UGameInputDeviceSubsystem* Subsystem = OwnerSubsystemWeak.Get();
    const bool bIsMouseMove = (Event.EventType == EGameInputRawEventType::MouseMove);
    if (Subsystem != nullptr && Subsystem->ShouldAcceptSlateEvent(SlateApp, UserIndex, bIsMouseMove)) {
        Subsystem->RouteDeviceEventBySlateUserIndex(UserIndex, Event);
    }
}
