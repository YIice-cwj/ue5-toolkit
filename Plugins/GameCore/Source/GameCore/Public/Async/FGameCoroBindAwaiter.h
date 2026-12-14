/**
 * @file FGameCoroBindAwaiter.h
 * @brief 协程内部执行上下文与取消令牌绑定等待器声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Async/FGameCoroStateBase.h"
#include "Async/GameCoroTypes.h"

#include <coroutine>

namespace Game::Coro::Detail {

/**
 * @brief 协程内绑定宿主与取消令牌的内部 Awaiter
 */
struct FBindContextAwaiter {
    TSharedRef<FGameCoroStateBase, ESPMode::ThreadSafe> State;
    FGameCoroContextBinding Binding;

    /**
     * @brief 写入绑定配置并立即检查是否已处于失效/取消态
     * @return 宿主有效且未取消返回 true（零开销直通），否则返回 false 进入挂起自毁
     */
    [[nodiscard]] bool await_ready() const {
        State->BindExecutionContext(Binding.Owner, Binding.bHasOwner, Binding.Token);
        return !State->ShouldAbort();
    }

    /**
     * @brief 若绑定时即已失效，原地销毁协程帧并标记 Cancelled
     * @param InHandle 当前协程句柄
     * @return 转移给空协程安全交接控制权
     */
    std::coroutine_handle<> await_suspend(std::coroutine_handle<> InHandle) const noexcept {
        FGameCoroStateBase::DestroyCoroFrameAndCancel(State, InHandle);
        return std::noop_coroutine();
    }

    /**
     * @brief 恢复空操作
     */
    constexpr void await_resume() const noexcept {
    }
};

} // namespace Game::Coro::Detail
