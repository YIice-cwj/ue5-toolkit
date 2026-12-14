/**
 * @file GameCore.cpp
 * @brief GameCore 运行时模块生命周期挂载实现
 */

#include "GameCore.h"

#include "Async/FGameThreadTaskRunner.h"
#include "Config/FConfigRegistry.h"
#include "Config/FGameCoreRegistration.h"
#include "Logging/GameCoreLog.h"
#include "Listener/FListenerHub.h"
#include "Memory/FScopedFrameScratchpad.h"
#include "Misc/CoreDelegates.h"
#include "Service/FGameServiceLocator.h"

#define LOCTEXT_NAMESPACE "FGameCoreModule"

/**
 * @brief GameCore 运行时模块实现类
 */
class FGameCoreModule final : public FDefaultModuleImpl {
public:
    /**
     * @brief 模块启动生命周期钩子：初始化世界清理委托、注册核心配置与挂载帧末刮擦内存复位钩子
     */
    void StartupModule() override {
        FConfigRegistry::InitializeWorldCleanup();
        FListenerHub::InitializeWorldCleanup();
        FGameServiceLocator::InitializeWorldCleanup();
        FGameCoreRegistration::RegisterAll();
        EndFrameScratchpadHandle = FCoreDelegates::OnEndFrame.AddStatic(&FScopedFrameScratchpad::ResetThreadLocalArena);
        GAMECORE_LOG(LogGameCore, Log, TEXT("GameCore 模块启动完毕（PreDefault 阶段世界监听、核心配置注册及 OnEndFrame 刮擦池钩子已完成初始化）。"));
    }

    /**
     * @brief 模块注销生命周期钩子：按严格 LIFO 逆序取消后台任务、排空并销毁追踪表、释放帧刮擦池并清理核心全局设施
     */
    void ShutdownModule() override {
        if (EndFrameScratchpadHandle.IsValid()) {
            FCoreDelegates::OnEndFrame.Remove(EndFrameScratchpadHandle);
            EndFrameScratchpadHandle.Reset();
        }

        FGameThreadTaskRunner::CancelAllPendingTasks();
        constexpr double ShutdownFlushTimeoutSeconds = 1.0;
        const bool bFlushedCleanly = FGameThreadTaskRunner::FlushInFlightTasks(ShutdownFlushTimeoutSeconds);
        FGameThreadTaskRunner::Shutdown();
        FScopedFrameScratchpad::ReleaseThreadLocalArena();
        FListenerHub::Shutdown();
        FGameServiceLocator::Shutdown();
        FConfigRegistry::Shutdown();

        GAMECORE_LOG(
            LogGameCore,
            Log,
            TEXT("GameCore 模块关闭完成（后台任务排空: %s）。"),
            bFlushedCleanly ? TEXT("全部完成") : TEXT("超时强制截断")
        );
    }

private:
    FDelegateHandle EndFrameScratchpadHandle;
};

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FGameCoreModule, GameCore)
