/**
 * @file UGameInputBindingLibrary.cpp
 * @brief 无需挂载组件的 Tag 驱动输入静态绑定函数库实现
 */

#include "Binding/UGameInputBindingLibrary.h"

#include "Core/InputErrorCodes.h"

int32 UGameInputBindingLibrary::UnbindHandles(
    UEnhancedInputComponent* InputComponent,
    TArray<uint32>& BindingHandles
) {
    int32 RemovedCount = 0;
    if (IsValid(InputComponent)) {
        for (const uint32 Handle : BindingHandles) {
            if (InputComponent->RemoveBindingByHandle(Handle)) {
                ++RemovedCount;
            }
        }
    }
    BindingHandles.Reset();
    return RemovedCount;
}

TGameStatusResult<void> UGameInputBindingLibrary::ResolveActionForBinding(
    const UEnhancedInputComponent* InputComponent,
    const UGameInputConfig* Config,
    const FGameplayTag& ActionTag,
    const UInputAction*& OutAction
) {
    OutAction = nullptr;
    if (!IsValid(InputComponent)) {
        return TGameStatusResult<void>::Failure(
            Game::ModuleId::Input,
            Game::InputErrorCodes::InputComponentNotFound,
            TEXT("UEnhancedInputComponent is null or invalid.")
        );
    }

    if (!IsValid(Config) || !ActionTag.IsValid()) {
        return TGameStatusResult<void>::Failure(
            Game::ModuleId::Input,
            Game::InputErrorCodes::InvalidArgument,
            TEXT("UGameInputConfig or ActionTag is invalid.")
        );
    }

    OutAction = Config->FindActionByTag(ActionTag);
    if (!IsValid(OutAction)) {
        return TGameStatusResult<void>::Failure(
            Game::ModuleId::Input,
            Game::InputErrorCodes::ActionNotFound,
            FString::Printf(TEXT("ActionTag '%s' not found in config."), *ActionTag.ToString())
        );
    }

    return TGameStatusResult<void>::Success();
}
