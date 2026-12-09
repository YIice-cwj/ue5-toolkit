/**
 * @file FInputDeviceTracker.cpp
 * @brief 纯 C++ 多设备自动感知与死区/位移/冷却防抖状态机实现
 */

#include "Device/FInputDeviceTracker.h"

#include "Math/UnrealMathUtility.h"

FInputDeviceTracker::FInputDeviceTracker(const FInputDeviceTrackerConfig& InConfig) {
    SetConfig(InConfig);
}

void FInputDeviceTracker::SetConfig(const FInputDeviceTrackerConfig& InConfig) {
    Config.AnalogDeadZone = FMath::Clamp(
        FMath::IsFinite(InConfig.AnalogDeadZone) ? InConfig.AnalogDeadZone : 0.25f,
        0.0f,
        1.0f
    );
    Config.MouseMoveThresholdPx = FMath::Max(
        0.0f,
        FMath::IsFinite(InConfig.MouseMoveThresholdPx) ? InConfig.MouseMoveThresholdPx : 16.0f
    );
    Config.SwitchCooldownSeconds = FMath::Max(
        0.0,
        FMath::IsFinite(InConfig.SwitchCooldownSeconds) ? InConfig.SwitchCooldownSeconds : 0.15
    );
}

bool FInputDeviceTracker::ProcessEvent(const FGameInputDeviceEvent& Event) {
    if (Event.SourceDevice == EGameInputDeviceType::Unknown || !FMath::IsFinite(Event.TimestampSeconds)) {
        return false;
    }

    if (Event.EventType == EGameInputRawEventType::AnalogAxis) {
        if (!FMath::IsFinite(Event.AnalogAbsValue) || FMath::Abs(Event.AnalogAbsValue) < Config.AnalogDeadZone) {
            return false;
        }
    } else if (Event.EventType == EGameInputRawEventType::MouseMove) {
        if (!FMath::IsFinite(Event.MouseDelta.X) || !FMath::IsFinite(Event.MouseDelta.Y)) {
            return false;
        }
        const float StepDistance = static_cast<float>(Event.MouseDelta.Size());
        AccumulatedMouseMovePx += StepDistance;
        if (ActiveDeviceType != EGameInputDeviceType::KeyboardMouse
            && ActiveDeviceType != EGameInputDeviceType::Unknown
            && AccumulatedMouseMovePx < Config.MouseMoveThresholdPx) {
            return false;
        }
        AccumulatedMouseMovePx = 0.0f;
    } else {
        AccumulatedMouseMovePx = 0.0f;
    }

    EGameGamepadFamily ResolvedFamily = EGameGamepadFamily::None;
    if (Event.SourceDevice == EGameInputDeviceType::Gamepad) {
        if (Event.SourceGamepadFamily != EGameGamepadFamily::None) {
            ResolvedFamily = Event.SourceGamepadFamily;
        } else if (ActiveGamepadFamily != EGameGamepadFamily::None) {
            ResolvedFamily = ActiveGamepadFamily;
        } else {
            ResolvedFamily = EGameGamepadFamily::Generic;
        }
    }

    const bool bDeviceChanged = (Event.SourceDevice != ActiveDeviceType);
    const bool bFamilyChanged = (ResolvedFamily != ActiveGamepadFamily);
    if (!bDeviceChanged && !bFamilyChanged) {
        return false;
    }

    if (bDeviceChanged
        && bHasEverSwitched
        && (Event.TimestampSeconds - LastSwitchTimeSeconds) < Config.SwitchCooldownSeconds) {
        return false;
    }

    ActiveDeviceType = Event.SourceDevice;
    ActiveGamepadFamily = ResolvedFamily;
    LastSwitchTimeSeconds = Event.TimestampSeconds;
    LastSwitchReason = Event.ReasonName;
    bHasEverSwitched = true;
    AccumulatedMouseMovePx = 0.0f;
    return true;
}

bool FInputDeviceTracker::ForceSetDevice(
    EGameInputDeviceType DeviceType,
    EGameGamepadFamily GamepadFamily,
    double TimestampSeconds,
    FName ReasonName
) {
    if (DeviceType == EGameInputDeviceType::Unknown) {
        return false;
    }

    const EGameGamepadFamily NormalizedFamily = (DeviceType == EGameInputDeviceType::Gamepad)
        ? (GamepadFamily == EGameGamepadFamily::None ? EGameGamepadFamily::Generic : GamepadFamily)
        : EGameGamepadFamily::None;

    if (ActiveDeviceType == DeviceType && ActiveGamepadFamily == NormalizedFamily) {
        return false;
    }

    ActiveDeviceType = DeviceType;
    ActiveGamepadFamily = NormalizedFamily;
    LastSwitchTimeSeconds = FMath::IsFinite(TimestampSeconds) ? TimestampSeconds : 0.0;
    LastSwitchReason = ReasonName;
    bHasEverSwitched = true;
    AccumulatedMouseMovePx = 0.0f;
    return true;
}

void FInputDeviceTracker::Reset() {
    ActiveDeviceType = EGameInputDeviceType::Unknown;
    ActiveGamepadFamily = EGameGamepadFamily::None;
    LastSwitchReason = NAME_None;
    LastSwitchTimeSeconds = -1000.0;
    AccumulatedMouseMovePx = 0.0f;
    bHasEverSwitched = false;
}
