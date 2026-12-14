/**
 * @file FYieldTimeSliceAwaiter.h
 * @brief 基于 FTimeSliceScheduler 的帧预算时间切片让出等待原语声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Async/FGameCoroSuspensionGuard.h"

class FTimeSliceScheduler;
class UObject;

namespace Game::Coro {

/**
 * @brief 基于 FTimeSliceScheduler 的帧预算时间切片让出 Awaiter
 */
class GAMECORE_API FYieldTimeSliceAwaiter {
public:
    /**
     * @brief 构造绑定时间切片调度器的让出等待器
     * @param InScheduler 时间切片调度器指针
     */
    explicit FYieldTimeSliceAwaiter(FTimeSliceScheduler* InScheduler) noexcept;

    /**
     * @brief 始终挂起以交由时间切片调度器根据当前帧预算决定当帧继续或跨帧恢复
     * @return 恒返回 false
     */
    [[nodiscard]] constexpr bool await_ready() const noexcept {
        return false;
    }

    /**
     * @brief 将协程单步恢复任务压入 FTimeSliceScheduler
     * @param InGuard 挂起点协程帧安全守卫
     */
    void SuspendWithGuard(TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> InGuard);

    /**
     * @brief 恢复执行空操作
     */
    constexpr void await_resume() const noexcept {
    }

private:
    FTimeSliceScheduler* Scheduler = nullptr;
};

/**
 * @brief 基于纯 C++ 时间切片调度器让出当前步骤（超帧预算时自动跨帧恢复）
 * @param InScheduler 时间切片调度器引用
 * @return 时间切片让出 Awaiter
 */
[[nodiscard]] inline FYieldTimeSliceAwaiter YieldTimeSlice(FTimeSliceScheduler& InScheduler) noexcept {
    return FYieldTimeSliceAwaiter(&InScheduler);
}

/**
 * @brief 基于世界上下文绑定的 UTimeSlicedTaskSubsystem 让出当前时间切片
 * @param WorldContextObject 世界上下文对象
 * @return 时间切片让出 Awaiter
 */
[[nodiscard]] GAMECORE_API FYieldTimeSliceAwaiter YieldTimeSlice(const UObject* WorldContextObject) noexcept;

} // namespace Game::Coro
