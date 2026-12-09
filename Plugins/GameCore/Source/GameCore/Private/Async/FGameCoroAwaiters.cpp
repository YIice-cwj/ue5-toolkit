/**
 * @file FGameCoroAwaiters.cpp
 * @brief GameCore C++20 协程挂起原语实现
 */

#include "Async/FGameCoroAwaiters.h"

#include "Async/FThrottledTickScheduler.h"
#include "Async/FTimeSliceScheduler.h"
#include "Async/UThrottledTickerSubsystem.h"
#include "Async/UTimeSlicedTaskSubsystem.h"
#include "Logging/GameCoreLog.h"

namespace Game::Coro {

namespace Detail {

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

} // namespace Detail

/**
 * @brief 挂起协程并通过 FGameThreadTaskRunner 投递至后台工作线程恢复
 * @param InGuard 挂起点协程帧安全守卫
 */
void FSwitchToBackgroundAwaiter::SuspendWithGuard(
    TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> InGuard
) const {
    FGameThreadTaskRunner::Run(
        FCancellationToken::None(),
        [InGuard]() {
            InGuard->ResumeOrAbort();
        }
    );
}

/**
 * @brief 挂起协程并通过 FGameThreadTaskRunner 投递回 GameThread 恢复
 * @param InGuard 挂起点协程帧安全守卫
 */
void FSwitchToGameThreadAwaiter::SuspendWithGuard(
    TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> InGuard
) const {
    if (IsInGameThread()) {
        InGuard->ResumeOrAbort();
        return;
    }
    FGameThreadTaskRunner::RunOnGameThread([InGuard]() {
        InGuard->ResumeOrAbort();
    });
}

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
    if (DurationSeconds <= 0.0f) {
        InGuard->ResumeOrAbort();
        return;
    }

    const float TargetDuration = DurationSeconds;
    const uint64 RegisteredHandle = Scheduler->RegisterIntervalTick(
        [InGuard]() {
            return !InGuard->IsHandled() && !InGuard->GetState()->ShouldAbort();
        },
        0.0f,
        [TargetDuration, ElapsedSeconds = 0.0f, InGuard](float DeltaTime) mutable {
            if (InGuard->GetState()->ShouldAbort()) {
                InGuard->AbortAndDestroyFrame();
                return;
            }
            ElapsedSeconds += FMath::Max(0.0f, DeltaTime);
            if (ElapsedSeconds + 1e-5f >= TargetDuration) {
                InGuard->ResumeOrAbort();
            }
        }
    );

    if (RegisteredHandle == 0ULL) {
        GAMECORE_LOG(LogGameCoreAsync, Warning, TEXT("【Async】WaitSeconds 向节流调度器注册心跳失败。"));
        InGuard->AbortAndDestroyFrame();
    }
}

/**
 * @brief 构造条件轮询等待器
 * @param InScheduler 节流调度器指针
 * @param InPollIntervalSeconds 轮询间隔秒数
 * @param InPredicate 条件断言闭包（返回 true 时唤醒协程）
 */
FWaitUntilAwaiter::FWaitUntilAwaiter(
    FThrottledTickScheduler* InScheduler,
    float InPollIntervalSeconds,
    TFunction<bool()> InPredicate
)
    : Scheduler(InScheduler)
    , PollIntervalSeconds(FMath::Max(0.0f, InPollIntervalSeconds))
    , Predicate(MoveTemp(InPredicate)) {
}

/**
 * @brief 若条件初始已满足则无需挂起直通执行
 * @return 条件已满足返回 true
 */
bool FWaitUntilAwaiter::await_ready() const {
    return Predicate && Predicate();
}

/**
 * @brief 在节流调度器中按指定间隔轮询条件，达成或取消时立即注销并唤醒
 * @param InGuard 挂起点协程帧安全守卫
 */
void FWaitUntilAwaiter::SuspendWithGuard(
    TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> InGuard
) {
    if (Scheduler == nullptr || !Predicate) {
        GAMECORE_LOG(LogGameCoreAsync, Warning, TEXT("【Async】WaitUntil 挂起失败：节流调度器或条件谓词为空。"));
        InGuard->AbortAndDestroyFrame();
        return;
    }

    const uint64 RegisteredHandle = Scheduler->RegisterIntervalTick(
        [InGuard]() {
            return !InGuard->IsHandled() && !InGuard->GetState()->ShouldAbort();
        },
        PollIntervalSeconds,
        [InGuard, Cond = MoveTemp(Predicate)]([[maybe_unused]] float DeltaTime) {
            if (InGuard->GetState()->ShouldAbort()) {
                InGuard->AbortAndDestroyFrame();
                return;
            }
            if (Cond()) {
                InGuard->ResumeOrAbort();
            }
        }
    );

    if (RegisteredHandle == 0ULL) {
        GAMECORE_LOG(LogGameCoreAsync, Warning, TEXT("【Async】WaitUntil 向节流调度器注册轮询失败。"));
        InGuard->AbortAndDestroyFrame();
    }
}

/**
 * @brief 构造绑定时间切片调度器的让出等待器
 * @param InScheduler 时间切片调度器指针
 */
FYieldTimeSliceAwaiter::FYieldTimeSliceAwaiter(FTimeSliceScheduler* InScheduler) noexcept
    : Scheduler(InScheduler) {
}

/**
 * @brief 将协程单步恢复任务压入 FTimeSliceScheduler
 * @param InGuard 挂起点协程帧安全守卫
 */
void FYieldTimeSliceAwaiter::SuspendWithGuard(
    TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> InGuard
) {
    if (Scheduler == nullptr) {
        GAMECORE_LOG(LogGameCoreAsync, Warning, TEXT("【Async】YieldTimeSlice 挂起失败：时间切片调度器为空。"));
        InGuard->AbortAndDestroyFrame();
        return;
    }

    const uint64 TaskId = Scheduler->EnqueueTask(
        [InGuard]() {
            return !InGuard->IsHandled() && !InGuard->GetState()->ShouldAbort();
        },
        [InGuard]() {
            InGuard->ResumeOrAbort();
            return false;
        }
    );

    if (TaskId == 0ULL) {
        GAMECORE_LOG(LogGameCoreAsync, Warning, TEXT("【Async】YieldTimeSlice 向时间切片调度器入队失败。"));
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

/**
 * @brief 基于世界上下文绑定的 UThrottledTickerSubsystem 按固定间隔轮询直至条件满足
 * @param WorldContextObject 世界上下文对象
 * @param InPollIntervalSeconds 轮询间隔秒数
 * @param InPredicate 条件断言闭包
 * @return 条件等待 Awaiter
 */
FWaitUntilAwaiter WaitUntil(
    const UObject* WorldContextObject,
    float InPollIntervalSeconds,
    TFunction<bool()> InPredicate
) {
    UThrottledTickerSubsystem* Subsystem = UThrottledTickerSubsystem::GetPtr(WorldContextObject);
    return FWaitUntilAwaiter(
        Subsystem ? &Subsystem->GetScheduler() : nullptr,
        InPollIntervalSeconds,
        MoveTemp(InPredicate)
    );
}

/**
 * @brief 基于世界上下文绑定的 UTimeSlicedTaskSubsystem 让出当前时间切片
 * @param WorldContextObject 世界上下文对象
 * @return 时间切片让出 Awaiter
 */
FYieldTimeSliceAwaiter YieldTimeSlice(const UObject* WorldContextObject) noexcept {
    UTimeSlicedTaskSubsystem* Subsystem = UTimeSlicedTaskSubsystem::GetPtr(WorldContextObject);
    return FYieldTimeSliceAwaiter(Subsystem ? &Subsystem->GetScheduler() : nullptr);
}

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
            if (InGuard->GetState()->ShouldAbort()) {
                InGuard->AbortAndDestroyFrame();
                return;
            }
            InGuard->ResumeOrAbort();
        }
    );

    if (RegisteredHandle == 0ULL) {
        GAMECORE_LOG(LogGameCoreAsync, Warning, TEXT("【Async】NextFrame 向节流调度器注册心跳失败。"));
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
