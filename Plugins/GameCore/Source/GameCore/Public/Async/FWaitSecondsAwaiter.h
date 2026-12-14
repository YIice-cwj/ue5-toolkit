/**
 * @file FWaitSecondsAwaiter.h
 * @brief 基于 FThrottledTickScheduler 的协程延时等待原语声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Async/FGameCoroSuspensionGuard.h"

class FThrottledTickScheduler;
class UObject;

namespace Game::Coro {

/**
 * @brief 基于 FThrottledTickScheduler 的帧延时等待 Awaiter
 */
class GAMECORE_API FWaitSecondsAwaiter {
public:
    /**
     * @brief 构造绑定纯 C++ 节流调度器的延时等待器
     * @param InScheduler 节流调度器指针
     * @param InDurationSeconds 等待秒数
     */
    FWaitSecondsAwaiter(FThrottledTickScheduler* InScheduler, float InDurationSeconds) noexcept;

    /**
     * @brief 若延时小于等于 0 则无需挂起
     * @return DurationSeconds <= 0 返回 true
     */
    [[nodiscard]] bool await_ready() const noexcept {
        return DurationSeconds <= 0.0f;
    }

    /**
     * @brief 在节流调度器中注册定时回调，到期后自动注销并恢复协程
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
    float DurationSeconds = 0.0f;
};

/**
 * @brief 基于纯 C++ 节流调度器挂起等待指定秒数
 * @param InScheduler 节流调度器引用
 * @param InDurationSeconds 等待秒数
 * @return 延时等待 Awaiter
 */
[[nodiscard]] inline FWaitSecondsAwaiter WaitSeconds(
    FThrottledTickScheduler& InScheduler,
    float InDurationSeconds
) noexcept {
    return FWaitSecondsAwaiter(&InScheduler, InDurationSeconds);
}

/**
 * @brief 基于世界上下文绑定的 UThrottledTickerSubsystem 挂起等待指定秒数
 * @param WorldContextObject 世界上下文对象
 * @param InDurationSeconds 等待秒数
 * @return 延时等待 Awaiter
 */
[[nodiscard]] GAMECORE_API FWaitSecondsAwaiter WaitSeconds(
    const UObject* WorldContextObject,
    float InDurationSeconds
) noexcept;

} // namespace Game::Coro
