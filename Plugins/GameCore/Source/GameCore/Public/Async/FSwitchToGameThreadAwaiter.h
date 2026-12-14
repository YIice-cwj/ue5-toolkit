/**
 * @file FSwitchToGameThreadAwaiter.h
 * @brief 将当前协程切回 GameThread 主线程继续执行的 Awaiter 声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Async/FGameCoroSuspensionGuard.h"

namespace Game::Coro {

/**
 * @brief 将当前协程切回 GameThread 主线程继续执行的 Awaiter（若当前已在 GameThread 则零开销直通）
 */
class GAMECORE_API FSwitchToGameThreadAwaiter {
public:
    /**
     * @brief 若当前已处于 GameThread 则无需挂起直通执行
     * @return 在 GameThread 返回 true
     */
    [[nodiscard]] bool await_ready() const noexcept {
        return IsInGameThread();
    }

    /**
     * @brief 挂起协程并通过 FGameThreadTaskRunner 投递回 GameThread 恢复
     * @param InGuard 挂起点协程帧安全守卫
     */
    void SuspendWithGuard(TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> InGuard) const;

    /**
     * @brief 恢复执行空操作
     */
    constexpr void await_resume() const noexcept {
    }
};

/**
 * @brief 挂起当前协程并切回 GameThread 主线程继续执行（若已在 GameThread 则零开销直通）
 * @return 主线程切换 Awaiter
 */
[[nodiscard]] inline FSwitchToGameThreadAwaiter SwitchToGameThread() noexcept {
    return FSwitchToGameThreadAwaiter{};
}

} // namespace Game::Coro
