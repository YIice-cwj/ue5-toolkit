/**
 * @file FNextFrameAwaiter.cpp
 * @brief 基于 FThrottledTickScheduler 的下一帧 Tick 唤醒等待原语实现
 */

#include "Async/FNextFrameAwaiter.h"

#include "Async/FGameCoroStateBase.h"
#include "Async/FThrottledTickScheduler.h"
#include "Async/UThrottledTickerSubsystem.h"
#include "Logging/GameCoreLog.h"

namespace Game::Coro {

/**
 * @brief 挂起协程并在下一次 Tick 到达时单次唤醒
 * @param InGuard 挂起点协程帧安全守卫
 */
void FNextFrameAwaiter::SuspendWithGuard(
    TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> InGuard
) {
    if (Scheduler == nullptr) {
        GAMECORE_LOG(LogGameCoreAsync, Warning, TEXT("【Async】NextFrame 挂起失败：节流调度器为空。"));
        InGuard->AbortAndDestroyFrame();
        return;
    }

    const uint64 RegisteredHandle = Scheduler->RegisterIntervalTick(
        [InGuard]() {
            return !InGuard->IsHandled() && !InGuard->GetState()->ShouldAbort();
        },
        0.0f,
        [InGuard](float) {
            InGuard->ResumeOrAbort();
        }
    );

    if (RegisteredHandle == 0ULL) {
        GAMECORE_LOG(LogGameCoreAsync, Verbose, TEXT("【Async】NextFrame 挂起前协程已被取消或宿主已失效，取消注册。"));
        InGuard->AbortAndDestroyFrame();
    }
}

/**
 * @brief 基于世界上下文绑定的 UThrottledTickerSubsystem 挂起并等待至下一帧恢复
 * @param WorldContextObject 世界上下文对象
 * @return 下一帧等待 Awaiter
 */
FNextFrameAwaiter NextFrame(const UObject* WorldContextObject) noexcept {
    UThrottledTickerSubsystem* Subsystem = UThrottledTickerSubsystem::GetPtr(WorldContextObject);
    return FNextFrameAwaiter(Subsystem ? &Subsystem->GetScheduler() : nullptr);
}

} // namespace Game::Coro
