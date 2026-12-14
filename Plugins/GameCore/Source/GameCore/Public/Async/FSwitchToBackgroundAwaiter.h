/**
 * @file FSwitchToBackgroundAwaiter.h
 * @brief 将当前协程切往后台工作线程继续执行的 Awaiter 声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Async/FGameCoroSuspensionGuard.h"

namespace Game::Coro {

/**
 * @brief 将当前协程切往后台工作线程继续执行的 Awaiter
 */
class GAMECORE_API FSwitchToBackgroundAwaiter {
public:
    /**
     * @brief 始终挂起并投递至后台工作线程
     * @return 恒返回 false
     */
    [[nodiscard]] constexpr bool await_ready() const noexcept {
        return false;
    }

    /**
     * @brief 挂起协程并通过 FGameThreadTaskRunner 投递至后台工作线程恢复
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
 * @brief 挂起当前协程并切往后台工作线程继续执行
 * @return 后台线程切换 Awaiter
 */
[[nodiscard]] inline FSwitchToBackgroundAwaiter SwitchToBackground() noexcept {
    return FSwitchToBackgroundAwaiter{};
}

} // namespace Game::Coro
