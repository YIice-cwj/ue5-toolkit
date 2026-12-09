/**
 * @file GameInput.h
 * @brief GameInput 运行时模块接口与统一公共门面声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

#include "Asset/UGameInputConfig.h"
#include "Binding/UGameInputBinderComponent.h"
#include "Binding/UGameInputBindingLibrary.h"
#include "Blueprint/UGameInputBlueprintLibrary.h"
#include "Buffer/FInputBufferQueue.h"
#include "Config/UGameInputSettings.h"
#include "Context/FInputContextStack.h"
#include "Context/FInputContextToken.h"
#include "Core/GameInputTypes.h"
#include "Core/InputErrorCodes.h"
#include "Device/FInputDeviceTracker.h"
#include "Mode/FInputModeArbiter.h"
#include "Mode/FInputModeToken.h"
#include "System/UGameInputDeviceSubsystem.h"
#include "System/UGameInputSubsystem.h"

/**
 * @brief GameInput 运行时模块入口类
 */
class FGameInputModule : public IModuleInterface {
public:
    /**
     * @brief 模块启动生命周期回调
     */
    void StartupModule() override;

    /**
     * @brief 模块卸载生命周期回调
     */
    void ShutdownModule() override;
};
