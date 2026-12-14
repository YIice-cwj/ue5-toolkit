/**
 * @file TGameCoroChildAwaiter.h
 * @brief 子协程嵌套 co_await 等待器模板声明（支持 GameThread 亲和自动切回）
 */

#pragma once

#include "CoreMinimal.h"
#include "Async/FGameCoroSuspensionGuard.h"
#include "Async/FGameThreadTaskRunner.h"
#include "Async/TGameCoroState.h"

#include <type_traits>

namespace Game::Coro::Detail {

/**
 * @brief 子协程嵌套 co_await 等待器（记录父协程挂起线程亲和：若父协程发起于 GameThread 而子协程结束于后台线程，自动切回 GameThread 恢复父协程）
 * @tparam TChild 子协程返回类型
 */
template <typename TChild>
class TChildTaskAwaiter {
public:
    /**
     * @brief 构造子协程等待器并捕获父协程挂起时是否处于 GameThread
     * @param InChildState 子协程共享状态
     */
    explicit TChildTaskAwaiter(TSharedRef<TGameCoroState<TChild>, ESPMode::ThreadSafe> InChildState) noexcept
        : ChildState(MoveTemp(InChildState))
        , bReturnToGameThread(IsInGameThread()) {
    }

    /**
     * @brief 若子协程已处于终态则无需挂起
     * @return 已完成或已取消返回 true
     */
    [[nodiscard]] bool await_ready() const noexcept {
        return ChildState->GetStatus() != EGameCoroStatus::Running;
    }

    /**
     * @brief 将父协程的恢复守卫挂载至子协程完成回调链（按需切回 GameThread）
     * @param InParentGuard 父协程挂起守卫
     */
    void SuspendWithGuard(TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> InParentGuard) {
        const bool bHopBackToGameThread = bReturnToGameThread;
        ChildState->AddCompletionCallback(
            [InParentGuard, bHopBackToGameThread]([[maybe_unused]] EGameCoroStatus ChildFinalStatus) {
                if (bHopBackToGameThread && !IsInGameThread()) {
                    FGameThreadTaskRunner::RunOnGameThread([InParentGuard]() {
                        InParentGuard->ResumeOrAbort();
                    });
                } else {
                    InParentGuard->ResumeOrAbort();
                }
            }
        );
    }

    /**
     * @brief 子协程结束恢复父协程后返回 TGameResult<TChild>
     * @return 子协程执行结果
     */
    [[nodiscard]] TGameResult<TChild> await_resume() const {
        if constexpr (std::is_void_v<TChild> || std::is_copy_constructible_v<TChild>) {
            return ChildState->GetResult();
        } else {
            return ChildState->TakeResult();
        }
    }

private:
    TSharedRef<TGameCoroState<TChild>, ESPMode::ThreadSafe> ChildState;
    bool bReturnToGameThread = false;
};

} // namespace Game::Coro::Detail
