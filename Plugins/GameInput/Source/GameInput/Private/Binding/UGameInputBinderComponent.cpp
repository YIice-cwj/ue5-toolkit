/**
 * @file UGameInputBinderComponent.cpp
 * @brief 组合式 Tag 输入绑定与 Pawn 级动作输入缓冲组件实现
 */

#include "Binding/UGameInputBinderComponent.h"

#include "Config/UGameInputSettings.h"
#include "Core/InputErrorCodes.h"
#include "Engine/World.h"
#include "EnhancedInputComponent.h"
#include "GameInputLog.h"
#include "HAL/PlatformTime.h"

UGameInputBinderComponent::UGameInputBinderComponent()
    : BufferQueue(
        GetDefault<UGameInputSettings>() != nullptr
            ? GetDefault<UGameInputSettings>()->DefaultBufferCapacity
            : FInputBufferQueue::DefaultCapacity
    ) {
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
    TWeakObjectPtr<UGameInputBinderComponent> WeakSelf(this);

    for (const FGameInputActionBindingEntry& Entry : Config->ActionEntries) {
        if (!Entry.ActionTag.IsValid() || !IsValid(Entry.InputAction)) {
            continue;
        }

        const FGameplayTag ActionTag = Entry.ActionTag;
        const bool bAutoBuffer = Entry.bAutoBufferOnTrigger;
        const float WindowSeconds = Entry.DefaultBufferWindowSeconds;
        const int32 Priority = Entry.DefaultBufferPriority;
        const EGameInputClockMode ClockMode = Entry.BufferClockMode;
        const ETriggerEvent AutoBufferEvent = Entry.AutoBufferTriggerEvent;

        const FEnhancedInputActionEventBinding& StartedBinding = InputComponent->BindActionValueLambda(
            Entry.InputAction,
            ETriggerEvent::Started,
            [WeakSelf, ActionTag, bAutoBuffer, AutoBufferEvent, WindowSeconds, Priority, ClockMode](
                const FInputActionValue& Value
            ) {
                if (UGameInputBinderComponent* Self = WeakSelf.Get()) {
                    const bool bShouldBuffer = bAutoBuffer && AutoBufferEvent == ETriggerEvent::Started;
                    Self->DispatchTagActionEvent(
                        ActionTag,
                        ETriggerEvent::Started,
                        Value,
                        bShouldBuffer,
                        WindowSeconds,
                        Priority,
                        ClockMode
                    );
                }
            }
        );
        BoundHandles.Add(StartedBinding.GetHandle());

        const FEnhancedInputActionEventBinding& TriggeredBinding = InputComponent->BindActionValueLambda(
            Entry.InputAction,
            ETriggerEvent::Triggered,
            [WeakSelf, ActionTag, bAutoBuffer, AutoBufferEvent, WindowSeconds, Priority, ClockMode](
                const FInputActionValue& Value
            ) {
                if (UGameInputBinderComponent* Self = WeakSelf.Get()) {
                    const bool bShouldBuffer = bAutoBuffer && AutoBufferEvent == ETriggerEvent::Triggered;
                    Self->DispatchTagActionEvent(
                        ActionTag,
                        ETriggerEvent::Triggered,
                        Value,
                        bShouldBuffer,
                        WindowSeconds,
                        Priority,
                        ClockMode
                    );
                }
            }
        );
        BoundHandles.Add(TriggeredBinding.GetHandle());

        const FEnhancedInputActionEventBinding& CompletedBinding = InputComponent->BindActionValueLambda(
            Entry.InputAction,
            ETriggerEvent::Completed,
            [WeakSelf, ActionTag](const FInputActionValue& Value) {
                if (UGameInputBinderComponent* Self = WeakSelf.Get()) {
                    Self->DispatchTagActionEvent(
                        ActionTag,
                        ETriggerEvent::Completed,
                        Value,
                        false,
                        0.0f,
                        0,
                        EGameInputClockMode::RealTime
                    );
                }
            }
        );
        BoundHandles.Add(CompletedBinding.GetHandle());

        ++BoundEntryCount;
    }

    return TGameStatusResult<int32>::Success(BoundEntryCount);
}

bool UGameInputBinderComponent::BindConfigToInputComponent(
    UEnhancedInputComponent* InputComponent,
    const UGameInputConfig* Config
) {
    return BindToInputComponent(InputComponent, Config).IsSuccess();
}

TGameStatusResult<uint32> UGameInputBinderComponent::BindSingleActionByTag(
    UEnhancedInputComponent* InputComponent,
    const UGameInputConfig* Config,
    const FGameplayTag& ActionTag,
    ETriggerEvent TriggerEvent
) {
    if (!IsValid(InputComponent)) {
        return TGameStatusResult<uint32>::Failure(
            Game::ModuleId::Input,
            Game::InputErrorCodes::InputComponentNotFound,
            TEXT("UEnhancedInputComponent is null or invalid.")
        );
    }
    if (!IsValid(Config) || !ActionTag.IsValid()) {
        return TGameStatusResult<uint32>::Failure(
            Game::ModuleId::Input,
            Game::InputErrorCodes::InvalidArgument,
            TEXT("Invalid UGameInputConfig or ActionTag.")
        );
    }

    FGameInputActionBindingEntry Entry;
    if (!Config->FindEntryByTag(ActionTag, Entry) || !IsValid(Entry.InputAction)) {
        return TGameStatusResult<uint32>::Failure(
            Game::ModuleId::Input,
            Game::InputErrorCodes::ActionNotFound,
            FString::Printf(TEXT("ActionTag '%s' not found in config."), *ActionTag.ToString())
        );
    }

    if (BoundInputComponentWeak.Get() != InputComponent) {
        UnbindAll();
        BoundInputComponentWeak = InputComponent;
    }

    TWeakObjectPtr<UGameInputBinderComponent> WeakSelf(this);
    const bool bAutoBuffer = Entry.bAutoBufferOnTrigger && Entry.AutoBufferTriggerEvent == TriggerEvent;
    const float WindowSeconds = Entry.DefaultBufferWindowSeconds;
    const int32 Priority = Entry.DefaultBufferPriority;
    const EGameInputClockMode ClockMode = Entry.BufferClockMode;

    const FEnhancedInputActionEventBinding& Binding = InputComponent->BindActionValueLambda(
        Entry.InputAction,
        TriggerEvent,
        [WeakSelf, ActionTag, TriggerEvent, bAutoBuffer, WindowSeconds, Priority, ClockMode](
            const FInputActionValue& Value
        ) {
            if (UGameInputBinderComponent* Self = WeakSelf.Get()) {
                Self->DispatchTagActionEvent(
                    ActionTag,
                    TriggerEvent,
                    Value,
                    bAutoBuffer,
                    WindowSeconds,
                    Priority,
                    ClockMode
                );
            }
        }
    );

    const uint32 Handle = Binding.GetHandle();
    BoundHandles.Add(Handle);
    return TGameStatusResult<uint32>::Success(Handle);
}

int32 UGameInputBinderComponent::UnbindAll() {
    int32 RemovedCount = 0;
    if (UEnhancedInputComponent* InputComponent = BoundInputComponentWeak.Get()) {
        for (const uint32 Handle : BoundHandles) {
            if (InputComponent->RemoveBindingByHandle(Handle)) {
                ++RemovedCount;
            }
        }
    }
    BoundHandles.Reset();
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
    OnTagActionEvent.Broadcast(ActionTag, TriggerEvent, Value);
}
