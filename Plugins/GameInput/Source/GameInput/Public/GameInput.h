/**
 * @file GameInput.h
 * @brief GameInput 运行时模块接口声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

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
