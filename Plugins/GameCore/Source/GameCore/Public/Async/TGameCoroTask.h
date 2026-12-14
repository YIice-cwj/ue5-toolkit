/**
 * @file TGameCoroTask.h
 * @brief C++20 轻量级生产协程任务句柄（单文件单主类，底层状态与 Promise 拆分于 GameCoroPromise.h）
 */

#pragma once

#include "CoreMinimal.h"
#include "Async/GameCoroPromise.h"

/**
 * @brief C++20 轻量级生产协程任务句柄（支持值返回、void 返回、嵌套 co_await、主动取消与 Fire-and-Forget）
 * @tparam T 协程返回值类型（默认为 void）
 */
template <typename T = void>
class TGameCoroTask {
public:
    using promise_type = Game::Coro::Detail::TGameCoroPromise<T>;

public:
    /**
     * @brief 基于内部共享状态构造协程任务句柄
     * @param InState 共享状态引用
     */
    explicit TGameCoroTask(TSharedRef<TGameCoroState<T>, ESPMode::ThreadSafe> InState) noexcept
        : State(MoveTemp(InState)) {
    }

    /**
     * @brief 查询当前协程状态（Running / Completed / Cancelled）
     * @return 协程状态枚举
     */
    [[nodiscard]] EGameCoroStatus GetStatus() const noexcept {
        return State->GetStatus();
    }

    /**
     * @brief 查询协程是否已成功执行完毕
     * @return 已成功完成返回 true
     */
    [[nodiscard]] bool IsCompleted() const noexcept {
        return State->GetStatus() == EGameCoroStatus::Completed;
    }

    /**
     * @brief 查询协程是否已因取消或宿主销毁而中止
     * @return 已取消返回 true
     */
    [[nodiscard]] bool IsCancelled() const noexcept {
        return State->GetStatus() == EGameCoroStatus::Cancelled;
    }

    /**
     * @brief 查询协程是否已结束（Completed 或 Cancelled）
     * @return 已结束返回 true
     */
    [[nodiscard]] bool IsDone() const noexcept {
        return State->GetStatus() != EGameCoroStatus::Running;
    }

    /**
     * @brief 向协程发送取消请求（将在下一个挂起点恢复前拦截并安全销毁协程帧）
     * @return 首次触发取消返回 true
     */
    bool Cancel() noexcept {
        return State->RequestCancel();
    }

    /**
     * @brief 获取协程执行结果拷贝（仅当 T 为 void 或可拷贝构造时启用；若已被 TakeResult 消费则返回 InvalidState 错误）
     * @return TGameResult<T> 结果对象
     */
    [[nodiscard]] TGameResult<T> GetResult() const
        requires (std::is_void_v<T> || std::is_copy_constructible_v<T>) {
        return State->GetResult();
    }

    /**
     * @brief 以移动语义提取协程执行结果（支持 TUniquePtr 等仅移动返回类型；重复提取返回 InvalidState 错误）
     * @return TGameResult<T> 结果对象
     */
    [[nodiscard]] TGameResult<T> TakeResult()
        requires (!std::is_void_v<T>) {
        return State->TakeResult();
    }

    /**
     * @brief 注册当协程结束（完成或取消）时触发的回调（若已结束则立即在当前线程调用）
     * @param InCallback 接收 TGameResult<T> 的回调闭包
     */
    void WhenCompleted(TFunction<void(TGameResult<T>)> InCallback) const {
        if (!InCallback) {
            return;
        }
        TSharedRef<TGameCoroState<T>, ESPMode::ThreadSafe> CapturedState = State;
        State->AddCompletionCallback(
            [CapturedState, Callback = MoveTemp(InCallback)]([[maybe_unused]] EGameCoroStatus FinalStatus) {
                if constexpr (std::is_void_v<T> || std::is_copy_constructible_v<T>) {
                    Callback(CapturedState->GetResult());
                } else {
                    Callback(CapturedState->TakeResult());
                }
            }
        );
    }

    /**
     * @brief 获取底层线程安全共享状态引用
     * @return 共享状态引用
     */
    [[nodiscard]] const TSharedRef<TGameCoroState<T>, ESPMode::ThreadSafe>& GetSharedState() const noexcept {
        return State;
    }

private:
    TSharedRef<TGameCoroState<T>, ESPMode::ThreadSafe> State;
};

namespace Game::Coro::Detail {

template <typename T>
template <typename U>
TGuardedAwaiter<TChildTaskAwaiter<U>> TGameCoroPromiseBase<T>::await_transform(const TGameCoroTask<U>& InChildTask) {
    return TGuardedAwaiter<TChildTaskAwaiter<U>>(
        State,
        TChildTaskAwaiter<U>(InChildTask.GetSharedState())
    );
}

template <typename T>
TGameCoroTask<T> TGameCoroPromise<T>::get_return_object() noexcept {
    return TGameCoroTask<T>(this->State);
}

inline TGameCoroTask<void> TGameCoroPromise<void>::get_return_object() noexcept {
    return TGameCoroTask<void>(this->State);
}

} // namespace Game::Coro::Detail
