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
    auto SanitizeMin = [](double Value, double Fallback, double MinValue) {
        return FMath::Max(MinValue, FMath::IsFinite(Value) ? Value : Fallback);
    };

    Config.AnalogDeadZone = FMath::Clamp(
        static_cast<float>(SanitizeMin(InConfig.AnalogDeadZone, 0.25, 0.0)),
        0.0f,
        1.0f
    );
    Config.MouseMoveThresholdPx = static_cast<float>(SanitizeMin(InConfig.MouseMoveThresholdPx, 16.0, 0.0));
    Config.MouseAccumulationDecaySeconds = SanitizeMin(InConfig.MouseAccumulationDecaySeconds, 0.5, 0.0);
    Config.SwitchCooldownSeconds = SanitizeMin(InConfig.SwitchCooldownSeconds, 0.15, 0.0);
}

bool FInputDeviceTracker::ProcessEvent(const FGameInputDeviceEvent& Event) {
    if (Event.SourceDevice == EGameInputDeviceType::Unknown || !FMath::IsFinite(Event.TimestampSeconds)) {
        return false;
    }

    if (Event.EventType == EGameInputRawEventType::AnalogAxis) {
        if (!FMath::IsFinite(Event.AnalogAbsValue) || FMath::Abs(Event.AnalogAbsValue) < Config.AnalogDeadZone) {
            return false;
        }
        AccumulatedMouseMovePx = 0.0f;
    } else if (Event.EventType == EGameInputRawEventType::MouseMove) {
        if (!EvaluateMouseMove(Event)) {
            return false;
        }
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
    LastMouseMoveTimeSeconds = -1000.0;
    AccumulatedMouseMovePx = 0.0f;
    bHasEverSwitched = false;
}

bool FInputDeviceTracker::EvaluateMouseMove(const FGameInputDeviceEvent& Event) {
    if (!FMath::IsFinite(Event.MouseDelta.X) || !FMath::IsFinite(Event.MouseDelta.Y)) {
        return false;
    }

    const float StepDistance = static_cast<float>(Event.MouseDelta.Size());
    if (StepDistance <= KINDA_SMALL_NUMBER) {
        return false;
    }

    if (Config.MouseAccumulationDecaySeconds > 0.0
        && (Event.TimestampSeconds - LastMouseMoveTimeSeconds) > Config.MouseAccumulationDecaySeconds) {
        AccumulatedMouseMovePx = 0.0f;
    }
    LastMouseMoveTimeSeconds = Event.TimestampSeconds;

    if (ActiveDeviceType == EGameInputDeviceType::KeyboardMouse) {
        return false;
    }

    AccumulatedMouseMovePx += StepDistance;
    return ActiveDeviceType == EGameInputDeviceType::Unknown
        || AccumulatedMouseMovePx >= Config.MouseMoveThresholdPx;
}
