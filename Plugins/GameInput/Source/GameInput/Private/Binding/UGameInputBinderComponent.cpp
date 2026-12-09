/**
 * @file UGameInputBinderComponent.cpp
 * @brief 组合式 Tag 输入绑定与 Pawn 级动作输入缓冲组件实现
 */

#include "Binding/UGameInputBinderComponent.h"

#include "Asset/UGameInputConfig.h"
#include "Binding/FGameInputBindingUtils.h"
#include "Config/UGameInputSettings.h"
#include "Core/InputErrorCodes.h"
#include "Engine/World.h"
#include "EnhancedInputComponent.h"
#include "GameInputLog.h"
#include "HAL/PlatformTime.h"

UGameInputBinderComponent::UGameInputBinderComponent()
    : BufferQueue(GetDefault<UGameInputSettings>()->DefaultBufferCapacity) {
    PrimaryComponentTick.bCanEverTick = false;
}

void UGameInputBinderComponent::EndPlay(const EEndPlayReason::Type EndPlayReason) {
    UnbindAll();
    ClearAllBufferedActions();
    Super::EndPlay(EndPlayReason);
}

TGameStatusResult<int32> UGameInputBinderComponent::BindToInputComponent(
    UEnhancedInputComponent* InputComponent,
    const UGameInputConfig* Config
) {
    if (!IsValid(InputComponent)) {
        GAME_LOG(Warning, TEXT("【GameInput】BindToInputComponent 失败：InputComponent 为空或无效。"));
        return TGameStatusResult<int32>::Failure(
            Game::ModuleId::Input,
            Game::InputErrorCodes::InputComponentNotFound,
            TEXT("UEnhancedInputComponent is null or invalid.")
        );
    }

    if (!IsValid(Config)) {
        GAME_LOG(Warning, TEXT("【GameInput】BindToInputComponent 失败：UGameInputConfig 为空或无效。"));
        return TGameStatusResult<int32>::Failure(
            Game::ModuleId::Input,
            Game::InputErrorCodes::InvalidArgument,
            TEXT("UGameInputConfig is null or invalid.")
        );
    }

    UnbindAll();
    BoundInputComponentWeak = InputComponent;

    int32 BoundEntryCount = 0;
    for (const FGameInputActionBindingEntry& Entry : Config->ActionEntries) {
        if (!Entry.ActionTag.IsValid() || !IsValid(Entry.InputAction)) {
            continue;
        }

        if (BindConfigEntry(*InputComponent, Entry)) {
            ++BoundEntryCount;
        }
    }

    return TGameStatusResult<int32>::Success(BoundEntryCount);
}

bool UGameInputBinderComponent::BindConfigEntry(
    UEnhancedInputComponent& InputComponent,
    const FGameInputActionBindingEntry& Entry
) {
    const FGameplayTag ActionTag = Entry.ActionTag;
    const bool bAutoBuffer = Entry.bAutoBufferOnTrigger;
    const float WindowSeconds = Entry.DefaultBufferWindowSeconds;
    const int32 Priority = Entry.DefaultBufferPriority;
    const EGameInputClockMode ClockMode = Entry.BufferClockMode;
    const ETriggerEvent AutoBufferEvent = Entry.AutoBufferTriggerEvent;

    const uint8 AutoBufferBit = (bAutoBuffer && AutoBufferEvent != ETriggerEvent::None)
        ? static_cast<uint8>(AutoBufferEvent)
        : 0u;
    const uint8 EffectiveMask = Entry.BoundTriggerEventsMask | AutoBufferBit;
    if (EffectiveMask == 0u) {
        return false;
    }

    static constexpr ETriggerEvent SupportedEvents[] = {
        ETriggerEvent::Started,
        ETriggerEvent::Triggered,
        ETriggerEvent::Ongoing,
        ETriggerEvent::Canceled,
        ETriggerEvent::Completed
    };

    TWeakObjectPtr<UGameInputBinderComponent> WeakSelf(this);
    for (const ETriggerEvent CandidateEvent : SupportedEvents) {
        if ((EffectiveMask & static_cast<uint8>(CandidateEvent)) == 0u) {
            continue;
        }

        const bool bShouldBuffer = bAutoBuffer && AutoBufferEvent == CandidateEvent;
        const FEnhancedInputActionEventBinding& Binding = InputComponent.BindActionValueLambda(
            Entry.InputAction,
            CandidateEvent,
            [WeakSelf, ActionTag, CandidateEvent, bShouldBuffer, WindowSeconds, Priority, ClockMode](
                const FInputActionValue& Value
            ) {
                if (UGameInputBinderComponent* Self = WeakSelf.Get()) {
                    Self->DispatchTagActionEvent(
                        ActionTag,
                        CandidateEvent,
                        Value,
                        bShouldBuffer,
                        WindowSeconds,
                        Priority,
                        ClockMode
                    );
                }
            }
        );
        BoundHandles.Add(Binding.GetHandle());
    }
    return true;
}

bool UGameInputBinderComponent::BindConfigToInputComponent(
    UEnhancedInputComponent* InputComponent,
    const UGameInputConfig* Config
) {
    return BindToInputComponent(InputComponent, Config).IsSuccess();
}

int32 UGameInputBinderComponent::UnbindAll() {
    const int32 RemovedCount = FGameInputBindingUtils::UnbindHandles(BoundInputComponentWeak.Get(), BoundHandles);
    BoundInputComponentWeak.Reset();
    return RemovedCount;
}

void UGameInputBinderComponent::HandleUnPossess() {
    UnbindAll();
    ClearAllBufferedActions();
}

bool UGameInputBinderComponent::BufferAction(
    const FGameplayTag& ActionTag,
    float WindowSeconds,
    int32 Priority,
    const FInputActionValue& Value,
    EGameInputClockMode ClockMode
) {
    const double NowSeconds = ResolveClockTimeSeconds(ClockMode);
    return BufferQueue.BufferAction(ActionTag, NowSeconds, WindowSeconds, Priority, Value, ClockMode);
}

bool UGameInputBinderComponent::ConsumeBufferedAction(
    const FGameplayTag& ActionTag,
    FBufferedInputEntry& OutEntry,
    EGameInputClockMode ClockMode
) {
    const double NowSeconds = ResolveClockTimeSeconds(ClockMode);
    return BufferQueue.ConsumeAction(ActionTag, NowSeconds, OutEntry, ClockMode);
}

bool UGameInputBinderComponent::ConsumeBestBufferedAction(
    const FGameplayTagContainer& AllowedTags,
    FBufferedInputEntry& OutEntry,
    EGameInputClockMode ClockMode
) {
    const double NowSeconds = ResolveClockTimeSeconds(ClockMode);
    return BufferQueue.ConsumeBestAction(AllowedTags, NowSeconds, OutEntry, ClockMode);
}

bool UGameInputBinderComponent::PeekBestBufferedAction(
    const FGameplayTagContainer& AllowedTags,
    FBufferedInputEntry& OutEntry,
    EGameInputClockMode ClockMode
) const {
    const double NowSeconds = ResolveClockTimeSeconds(ClockMode);
    return BufferQueue.PeekBestAction(AllowedTags, NowSeconds, OutEntry, ClockMode);
}

int32 UGameInputBinderComponent::ClearBufferedAction(const FGameplayTag& ActionTag) {
    return BufferQueue.ClearAction(ActionTag);
}

void UGameInputBinderComponent::ClearAllBufferedActions() {
    BufferQueue.ClearAll();
}

double UGameInputBinderComponent::ResolveClockTimeSeconds(EGameInputClockMode ClockMode) const {
    if (const UWorld* World = GetWorld()) {
        return ClockMode == EGameInputClockMode::RealTime ? World->GetRealTimeSeconds() : World->GetTimeSeconds();
    }
    return FPlatformTime::Seconds();
}

void UGameInputBinderComponent::DispatchTagActionEvent(
    const FGameplayTag& ActionTag,
    ETriggerEvent TriggerEvent,
    const FInputActionValue& Value,
    bool bAutoBuffer,
    float BufferWindowSeconds,
    int32 BufferPriority,
    EGameInputClockMode ClockMode
) {
    if (bAutoBuffer) {
        BufferAction(ActionTag, BufferWindowSeconds, BufferPriority, Value, ClockMode);
    }

    OnTagActionEventNative.Broadcast(ActionTag, TriggerEvent, Value);
    if (OnTagActionEvent.IsBound()) {
        OnTagActionEvent.Broadcast(ActionTag, TriggerEvent, Value);
    }
}
