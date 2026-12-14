/**
 * @file FWaitSecondsAwaiter.cpp
 * @brief 基于 FThrottledTickScheduler 的协程延时等待原语实现
 */

#include "Async/FWaitSecondsAwaiter.h"

#include "Async/FGameCoroStateBase.h"
#include "Async/FThrottledTickScheduler.h"
#include "Async/UThrottledTickerSubsystem.h"
#include "Logging/GameCoreLog.h"

namespace Game::Coro {

/**
 * @brief 构造绑定纯 C++ 节流调度器的延时等待器
 * @param InScheduler 节流调度器指针
 * @param InDurationSeconds 等待秒数
 */
FWaitSecondsAwaiter::FWaitSecondsAwaiter(
    FThrottledTickScheduler* InScheduler,
    float InDurationSeconds
) noexcept
    : Scheduler(InScheduler)
    , DurationSeconds(InDurationSeconds) {
}

/**
 * @brief 在节流调度器中注册定时回调，到期后自动注销并恢复协程
 * @param InGuard 挂起点协程帧安全守卫
 */
void FWaitSecondsAwaiter::SuspendWithGuard(
    TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> InGuard
) {
    if (Scheduler == nullptr) {
        GAMECORE_LOG(LogGameCoreAsync, Warning, TEXT("【Async】WaitSeconds 挂起失败：节流调度器为空。"));
        InGuard->AbortAndDestroyFrame();
        return;
    }

    const float TargetDuration = DurationSeconds;
    const uint64 RegisteredHandle = Scheduler->RegisterIntervalTick(
        [InGuard]() {
            return !InGuard->IsHandled() && !InGuard->GetState()->ShouldAbort();
        },
        0.0f,
        [TargetDuration, ElapsedSeconds = 0.0f, InGuard](float DeltaTime) mutable {
            ElapsedSeconds += FMath::Max(0.0f, DeltaTime);
            if (ElapsedSeconds + 1e-5f >= TargetDuration) {
                InGuard->ResumeOrAbort();
            }
        }
    );

    if (RegisteredHandle == 0ULL) {
        GAMECORE_LOG(LogGameCoreAsync, Verbose, TEXT("【Async】WaitSeconds 挂起前协程已被取消或宿主已失效，取消心跳注册。"));
        InGuard->AbortAndDestroyFrame();
    }
}

/**
 * @brief 基于世界上下文绑定的 UThrottledTickerSubsystem 挂起等待指定秒数
 * @param WorldContextObject 世界上下文对象
 * @param InDurationSeconds 等待秒数
 * @return 延时等待 Awaiter
 */
FWaitSecondsAwaiter WaitSeconds(
    const UObject* WorldContextObject,
    float InDurationSeconds
) noexcept {
    UThrottledTickerSubsystem* Subsystem = UThrottledTickerSubsystem::GetPtr(WorldContextObject);
    return FWaitSecondsAwaiter(Subsystem ? &Subsystem->GetScheduler() : nullptr, InDurationSeconds);
}

} // namespace Game::Coro
