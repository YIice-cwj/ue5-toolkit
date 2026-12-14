/**
 * @file TGameCoroGuardedAwaiter.h
 * @brief 通用 Awaiter 生命周期守卫包装器模板声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Async/FGameCoroStateBase.h"
#include "Async/FGameCoroSuspensionGuard.h"

#include <coroutine>

namespace Game::Coro::Detail {

/**
 * @brief 包装任意底层 Awaiter 的生命周期守卫代理（在挂起入口与恢复前强制拦截取消/宿主销毁）
 * @tparam TInnerAwaiter 被包装的底层 Awaiter 类型
 */
template <typename TInnerAwaiter>
class TGuardedAwaiter {
public:
    /**
     * @brief 构造生命周期守卫代理 Awaiter
     * @tparam TActualAwaiter 底层等待器通用转发类型
     * @param InState 当前协程共享状态
     * @param InAwaiter 底层 Awaiter 实例
     */
    template <typename TActualAwaiter>
    TGuardedAwaiter(
        TSharedRef<FGameCoroStateBase, ESPMode::ThreadSafe> InState,
        TActualAwaiter&& InAwaiter
    )
        : State(MoveTemp(InState))
        , InnerAwaiter(Forward<TActualAwaiter>(InAwaiter)) {
    }

    /**
     * @brief 若当前协程已失效则强制进入 await_suspend 自毁；否则委托给底层 Awaiter
     * @return 无需挂起返回 true
     */
    [[nodiscard]] bool await_ready() {
        if (State->ShouldAbort()) {
            return false;
        }
        return InnerAwaiter.await_ready();
    }

    /**
     * @brief 挂起当前协程：若已失效则原地自毁，否则创建 FGameCoroSuspensionGuard 交由底层 Awaiter 调度
     * @param InHandle 当前协程句柄
     */
    void await_suspend(std::coroutine_handle<> InHandle) {
        if (State->ShouldAbort()) {
            FGameCoroStateBase::DestroyCoroFrameAndCancel(State, InHandle);
            return;
        }
        const TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> Guard =
            MakeShared<FGameCoroSuspensionGuard, ESPMode::ThreadSafe>(InHandle, State);
        if (!State->RegisterSuspensionGuard(Guard)) {
            Guard->AbortAndDestroyFrame();
            Guard->NotifySuspendCompleted();
            return;
        }
        InnerAwaiter.SuspendWithGuard(Guard);
        Guard->NotifySuspendCompleted();
    }

    /**
     * @brief 恢复执行并提取底层 Awaiter 返回值
     * @return 底层 Awaiter 结果
     */
    decltype(auto) await_resume() {
        return InnerAwaiter.await_resume();
    }

private:
    TSharedRef<FGameCoroStateBase, ESPMode::ThreadSafe> State;
    TInnerAwaiter InnerAwaiter;
};

} // namespace Game::Coro::Detail
