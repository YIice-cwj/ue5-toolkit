/**
 * @file FWaitUntilAwaiter.h
 * @brief 基于 FThrottledTickScheduler 的低频条件轮询等待原语声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Async/FGameCoroSuspensionGuard.h"
#include "Templates/Function.h"

class FThrottledTickScheduler;
class UObject;

namespace Game::Coro {

/**
 * @brief 基于 FThrottledTickScheduler 的低频条件轮询等待 Awaiter
 */
class GAMECORE_API FWaitUntilAwaiter {
public:
    /**
     * @brief 构造条件轮询等待器
     * @param InScheduler 节流调度器指针
     * @param InPollIntervalSeconds 轮询间隔秒数
     * @param InPredicate 条件断言闭包（返回 true 时唤醒协程）
     */
    FWaitUntilAwaiter(
        FThrottledTickScheduler* InScheduler,
        float InPollIntervalSeconds,
        TFunction<bool()> InPredicate
    );

    /**
     * @brief 若条件初始已满足则无需挂起直通执行
     * @return 条件已满足返回 true
     */
    [[nodiscard]] bool await_ready() const;

    /**
     * @brief 在节流调度器中按指定间隔轮询条件，达成或取消时立即注销并唤醒
     * @param InGuard 挂起点协程帧安全守卫
     */
    void SuspendWithGuard(TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> InGuard);

    /**
     * @brief 恢复执行空操作
     */
    constexpr void await_resume() const noexcept {
    }

private:
    FThrottledTickScheduler* Scheduler = nullptr;
    float PollIntervalSeconds = 0.0f;
    TFunction<bool()> Predicate;
};

/**
 * @brief 基于纯 C++ 节流调度器按固定间隔轮询直至条件满足
 * @param InScheduler 节流调度器引用
 * @param InPollIntervalSeconds 轮询间隔秒数
 * @param InPredicate 条件断言闭包
 * @return 条件等待 Awaiter
 */
[[nodiscard]] inline FWaitUntilAwaiter WaitUntil(
    FThrottledTickScheduler& InScheduler,
    float InPollIntervalSeconds,
    TFunction<bool()> InPredicate
) {
    return FWaitUntilAwaiter(&InScheduler, InPollIntervalSeconds, MoveTemp(InPredicate));
}

/**
 * @brief 基于世界上下文绑定的 UThrottledTickerSubsystem 按固定间隔轮询直至条件满足
 * @param WorldContextObject 世界上下文对象
 * @param InPollIntervalSeconds 轮询间隔秒数
 * @param InPredicate 条件断言闭包
 * @return 条件等待 Awaiter
 */
[[nodiscard]] GAMECORE_API FWaitUntilAwaiter WaitUntil(
    const UObject* WorldContextObject,
    float InPollIntervalSeconds,
    TFunction<bool()> InPredicate
);

} // namespace Game::Coro
