/**
 * @file FWaitUntilAwaiter.cpp
 * @brief 基于 FThrottledTickScheduler 的低频条件轮询等待原语实现
 */

#include "Async/FWaitUntilAwaiter.h"

#include "Async/FGameCoroStateBase.h"
#include "Async/FThrottledTickScheduler.h"
#include "Async/UThrottledTickerSubsystem.h"
#include "Logging/GameCoreLog.h"

namespace Game::Coro {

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
            if (Cond()) {
                InGuard->ResumeOrAbort();
            }
        }
    );

    if (RegisteredHandle == 0ULL) {
        GAMECORE_LOG(LogGameCoreAsync, Verbose, TEXT("【Async】WaitUntil 挂起前协程已被取消或宿主已失效，取消轮询注册。"));
        InGuard->AbortAndDestroyFrame();
    }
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

} // namespace Game::Coro
