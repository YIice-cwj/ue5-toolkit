/**
 * @file UGameInputTestReceiver.h
 * @brief GameInput 动态多播委托与 Tag 绑定测试接收器声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Core/GameInputTypes.h"
#include "InputActionValue.h"
#include "InputTriggers.h"
#include "UObject/Object.h"

#include "UGameInputTestReceiver.generated.h"

/**
 * @brief 用于测试 GameInput 动态多播委托与 Tag 绑定回调的私有测试接收器对象
 */
UCLASS(NotBlueprintable, Hidden, Transient)
class UGameInputTestReceiver : public UObject {
    GENERATED_BODY()

public:
    /**
     * @brief 输入模式变更动态委托接收回调
     * @param NewState 新的有效输入模式状态
     */
    UFUNCTION()
    void HandleModeStateChanged(const FGameInputModeState& NewState) {
        ++ModeChangeCount;
        LastModeState = NewState;
    }

    /**
     * @brief 设备切换动态委托接收回调
     * @param NewDevice 新设备类型
     * @param NewFamily 新手柄家族
     */
    UFUNCTION()
    void HandleDeviceChanged(EGameInputDeviceType NewDevice, EGameGamepadFamily NewFamily) {
        ++DeviceChangeCount;
        LastDeviceType = NewDevice;
        LastGamepadFamily = NewFamily;
    }

    /**
     * @brief Tag 绑定动作触发动态委托接收回调
     * @param ActionTag 触发动作标签
     * @param TriggerEvent 触发事件阶段
     * @param Value 输入载荷
     */
    UFUNCTION()
    void HandleTagAction(const FGameplayTag& ActionTag, ETriggerEvent TriggerEvent, const FInputActionValue& Value) {
        ++TagActionCount;
        LastActionTag = ActionTag;
        LastTriggerEvent = TriggerEvent;
        LastActionValue = Value;
    }

    /**
     * @brief 供静态函数库 BindActionByTag 测试使用的原生成员回调
     * @param Value 输入载荷
     */
    void HandleNativeAction(const FInputActionValue& Value) {
        ++NativeActionCount;
        LastActionValue = Value;
    }

public:
    int32 ModeChangeCount = 0;
    FGameInputModeState LastModeState;

    int32 DeviceChangeCount = 0;
    EGameInputDeviceType LastDeviceType = EGameInputDeviceType::Unknown;
    EGameGamepadFamily LastGamepadFamily = EGameGamepadFamily::None;

    int32 TagActionCount = 0;
    int32 NativeActionCount = 0;
    FGameplayTag LastActionTag;
    ETriggerEvent LastTriggerEvent = ETriggerEvent::None;
    FInputActionValue LastActionValue;
};
