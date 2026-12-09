// Copyright Epic Games, Inc. All Rights Reserved.

#include "GameCore.h"

#include "Modules/ModuleManager.h"

#include "Async/FGameThreadTaskRunner.h"
#include "Config/FConfigRegistry.h"
#include "Config/FGameCoreRegistration.h"
#include "Listener/FListenerHub.h"
#include "Logging/GameCoreLog.h"
#include "Service/FGameServiceLocator.h"

/**
 * @brief 核心层主模块
 *
 * 编译开关桥接必须前置到模块加载点：早于任何 Gameplay 读取，与 GameInstance 生命周期解耦。
 */
class FGameCoreModule final : public FDefaultModuleImpl {
public:
    FGameCoreModule() = default;
    ~FGameCoreModule() override = default;

    FGameCoreModule(const FGameCoreModule&) = delete;
    FGameCoreModule& operator=(const FGameCoreModule&) = delete;
    FGameCoreModule(FGameCoreModule&&) = delete;
    FGameCoreModule& operator=(FGameCoreModule&&) = delete;

    /**
     * @brief 模块启动入口：初始化世界销毁清理委托并向全局 FConfigRegistry 注册核心编译期桥接开关
     */
    void StartupModule() override;

    /**
     * @brief 模块卸载入口：排空异步任务、重置事件总线、解绑世界隔离配置与服务定位器
     */
    void ShutdownModule() override;
};

/**
 * @brief 模块启动实现：注册世界清理委托与编译开关桥接键并记录初始化日志
 */
void FGameCoreModule::StartupModule() {
    FConfigRegistry::InitializeWorldCleanup();
    FGameServiceLocator::InitializeWorldCleanup();
    FGameCoreRegistration::RegisterAll();
    GAMECORE_LOG(LogGameCore, Log, TEXT("【GameCore】核心层主模块初始化完成。"));
}

/**
 * @brief 模块卸载实现：取消未开始的排队后台任务、等待在飞异步任务排空、重置监听总线与世界配置/服务注册表
 */
void FGameCoreModule::ShutdownModule() {
    FGameThreadTaskRunner::CancelAllPendingTasks();
    FGameThreadTaskRunner::FlushInFlightTasks(1.0);
    FListenerHub::Get().Reset();
    FConfigRegistry::Shutdown();
    FGameServiceLocator::Shutdown();
    GAMECORE_LOG(LogGameCore, Log, TEXT("【GameCore】核心层主模块注销完成。"));
}

IMPLEMENT_MODULE(FGameCoreModule, GameCore);
