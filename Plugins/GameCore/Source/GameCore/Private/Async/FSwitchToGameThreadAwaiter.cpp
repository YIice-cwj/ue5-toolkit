/**
 * @file FSwitchToGameThreadAwaiter.cpp
 * @brief 将当前协程切回 GameThread 主线程继续执行的 Awaiter 实现
 */

#include "Async/FSwitchToGameThreadAwaiter.h"

#include "Async/FGameThreadTaskRunner.h"

namespace Game::Coro {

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

} // namespace Game::Coro
