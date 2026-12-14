/**
 * @file FSwitchToBackgroundAwaiter.cpp
 * @brief 将当前协程切往后台工作线程继续执行的 Awaiter 实现
 */

#include "Async/FSwitchToBackgroundAwaiter.h"

#include "Async/FGameThreadTaskRunner.h"

namespace Game::Coro {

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

} // namespace Game::Coro
