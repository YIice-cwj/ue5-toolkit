/**
 * @file TRunOnBackgroundAwaiter.cpp
 * @brief 后台协程计算与回主线程辅助调度实现
 */

#include "Async/TRunOnBackgroundAwaiter.h"

#include "Async/FGameCoroStateBase.h"
#include "Async/FGameThreadTaskRunner.h"
#include "Logging/GameCoreLog.h"

namespace Game::Coro::Detail {

/**
 * @brief 统一的后台计算调度与回原线程恢复执行辅助函数
 * @param InGuard 挂起点协程帧安全守卫
 * @param bHopBackToGameThread 完成后是否自动切回 GameThread
 * @param ExecuteWork 后台工作闭包
 */
void DispatchBackgroundAwaiterWork(
    TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> InGuard,
    bool bHopBackToGameThread,
    TFunction<void()> ExecuteWork
) {
    FGameThreadTaskRunner::Run(
        FCancellationToken::None(),
        [InGuard, bHopBackToGameThread, BgWork = MoveTemp(ExecuteWork)]() mutable {
            if (InGuard->GetState()->ShouldAbort()) {
                InGuard->AbortAndDestroyFrame();
                return;
            }
            BgWork();
            if (InGuard->GetState()->ShouldAbort()) {
                InGuard->AbortAndDestroyFrame();
                return;
            }
            if (bHopBackToGameThread && !IsInGameThread()) {
                FGameThreadTaskRunner::RunOnGameThread([InGuard]() {
                    InGuard->ResumeOrAbort();
                });
            } else {
                InGuard->ResumeOrAbort();
            }
        }
    );
}

/**
 * @brief 记录后台计算传入空闭包时的中文告警日志
 */
void LogEmptyBackgroundWorkWarning() {
    GAMECORE_LOG(LogGameCoreAsync, Warning, TEXT("【Async】RunOnBackground 挂起失败：传入的后台工作闭包为空。"));
}

} // namespace Game::Coro::Detail
