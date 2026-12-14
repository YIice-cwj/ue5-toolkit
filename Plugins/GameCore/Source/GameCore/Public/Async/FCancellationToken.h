/**
 * @file FCancellationToken.h
 * @brief 纯值语义异步协同取消令牌定义（内部共享状态见 FCancellationState.h，注销句柄见 FCancellationTokenRegistration.h）
 */

#pragma once

#include "CoreMinimal.h"
#include "Async/FCancellationState.h"
#include "Async/FCancellationTokenRegistration.h"

/**
 * @brief 纯值语义异步协同取消令牌
 */
class GAMECORE_API FCancellationToken {
public:
    FCancellationToken() noexcept = default;

    /**
     * @brief 基于共享状态构造取消令牌
     * @param InState 状态指针
     */
    explicit FCancellationToken(TSharedPtr<FCancellationState> InState) noexcept
        : State(MoveTemp(InState)) {
    }

    /**
     * @brief 查询当前令牌是否已收到取消请求（零锁原子轮询）
     * @return 已被请求取消返回 true
     */
    [[nodiscard]] bool IsCancellationRequested() const noexcept {
        return State.IsValid() && State->IsCancellationRequested();
    }

    /**
     * @brief 查询当前令牌是否具备被取消的可能（未绑定源时恒为 false）
     * @return 具备取消能力返回 true
     */
    [[nodiscard]] bool CanBeCancelled() const noexcept {
        return State.IsValid();
    }

    /**
     * @brief 注册当取消发生时执行的响应回调
     * @param Callback 取消回调闭包
     * @return 注销控制句柄
     */
    [[nodiscard]] FCancellationTokenRegistration Register(TFunction<void()> Callback) const {
        if (!State.IsValid()) {
            return FCancellationTokenRegistration();
        }
        return State->RegisterCallback(MoveTemp(Callback));
    }

    /**
     * @brief 布尔显式类型转换操作符（已被请求取消返回 true）
     * @return 已取消返回 true
     */
    [[nodiscard]] explicit operator bool() const noexcept {
        return IsCancellationRequested();
    }

    /**
     * @brief 令牌相等比较操作符（比较内部共享状态同一性）
     * @param Other 待比较令牌
     * @return 状态源同一返回 true
     */
    [[nodiscard]] bool operator==(const FCancellationToken& Other) const noexcept {
        return State == Other.State;
    }

    /**
     * @brief 构造不可被取消的空令牌纯右值
     * @return 恒为 false 的空令牌对象
     */
    [[nodiscard]] static FCancellationToken None() noexcept {
        return FCancellationToken();
    }

private:
    TSharedPtr<FCancellationState> State;
};
