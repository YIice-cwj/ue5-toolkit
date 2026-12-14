/**
 * @file GameCoroPromise.h
 * @brief C++20 无栈协程 Promise 协议与类型特征定义（Awaiter 实现见独立头文件）
 */

#pragma once

#include "CoreMinimal.h"
#include "Async/FGameCoroBindAwaiter.h"
#include "Async/TGameCoroChildAwaiter.h"
#include "Async/TGameCoroGuardedAwaiter.h"
#include "Async/TGameCoroState.h"

#include <coroutine>
#include <type_traits>

template <typename T>
class TGameCoroTask;

namespace Game::Coro::Detail {

/**
 * @brief 判定类型是否为 TGameCoroTask 实例的特征模板主模板（默认 false）
 * @tparam T 候选类型
 */
template <typename T>
struct TIsGameCoroTask : std::false_type {};

/**
 * @brief TGameCoroTask<U> 的特征特化（匹配为 true）
 * @tparam U 协程返回值类型
 */
template <typename U>
struct TIsGameCoroTask<TGameCoroTask<U>> : std::true_type {};

/**
 * @brief 协程 Promise 公共基类（负责初末态挂起策略、异常静默兜底与 await_transform 透明包装）
 * @tparam T 协程返回值类型
 */
template <typename T>
class TGameCoroPromiseBase {
public:
    /**
     * @brief 默认构造：分配跨线程共享状态
     */
    TGameCoroPromiseBase()
        : State(MakeShared<TGameCoroState<T>, ESPMode::ThreadSafe>()) {
    }

    /**
     * @brief 初始挂起策略：Eager 启动直达首个挂起点
     * @return std::suspend_never
     */
    [[nodiscard]] constexpr std::suspend_never initial_suspend() const noexcept {
        return {};
    }

    /**
     * @brief 最终挂起策略：结果已写入独立共享状态并派发完毕，返回 suspend_never 由运行时自动释放协程帧
     * @return std::suspend_never
     */
    [[nodiscard]] constexpr std::suspend_never final_suspend() const noexcept {
        return {};
    }

    /**
     * @brief UE5 无异常编译环境兜底：若触发异常则将状态置为已取消
     */
    void unhandled_exception() noexcept {
        State->MarkCancelled();
    }

    /**
     * @brief 拦截上下文绑定指令 co_await Game::Coro::BindContext(...)（仅接受临时右值以防误传左值拷贝）
     * @param InBinding 宿主与取消令牌绑定描述符右值
     * @return 绑定 Awaiter
     */
    [[nodiscard]] FBindContextAwaiter await_transform(FGameCoroContextBinding&& InBinding) noexcept {
        return FBindContextAwaiter{State, MoveTemp(InBinding)};
    }

    /**
     * @brief 禁止 co_await 左值绑定描述符，避免误用陈旧上下文拷贝
     */
    void await_transform(const FGameCoroContextBinding&) = delete;

    /**
     * @brief 拦截子协程嵌套等待 co_await TGameCoroTask<U>（同时绑定左值与右值）
     * @tparam U 子协程返回值类型
     * @param InChildTask 被等待的子协程句柄
     * @return 注入父协程生命周期守卫的子任务 Awaiter
     */
    template <typename U>
    [[nodiscard]] TGuardedAwaiter<TChildTaskAwaiter<U>> await_transform(const TGameCoroTask<U>& InChildTask);

    /**
     * @brief 拦截所有实现了 SuspendWithGuard 协议的 GameCore Awaiter 并自动注入生命周期自毁守卫
     * @tparam TAwaiter 满足 SuspendWithGuard 协议的等待器类型
     * @param InAwaiter 原始等待器右值
     * @return 包装后的安全等待器
     */
    template <
        typename TAwaiter,
        typename = std::enable_if_t<
            !TIsGameCoroTask<std::decay_t<TAwaiter>>::value
            && !std::is_same_v<std::decay_t<TAwaiter>, FGameCoroContextBinding>
        >
    >
    [[nodiscard]] TGuardedAwaiter<std::decay_t<TAwaiter>> await_transform(TAwaiter&& InAwaiter) {
        using FDecayedAwaiter = std::decay_t<TAwaiter>;
        return TGuardedAwaiter<FDecayedAwaiter>(State, Forward<TAwaiter>(InAwaiter));
    }

protected:
    TSharedRef<TGameCoroState<T>, ESPMode::ThreadSafe> State;
};

/**
 * @brief 泛型值返回协程 Promise 实现
 * @tparam T 返回值类型
 */
template <typename T>
class TGameCoroPromise final : public TGameCoroPromiseBase<T> {
public:
    /**
     * @brief 创建关联的外部协程任务句柄
     * @return TGameCoroTask<T> 实例
     */
    [[nodiscard]] TGameCoroTask<T> get_return_object() noexcept;

    /**
     * @brief 接收 co_return 返回值并写入共享状态（若此时宿主已失效或已请求取消则转为标记 Cancelled）
     * @tparam U 可转换为 T 的返回表达式类型
     * @param InValue 返回值
     */
    template <typename U>
    void return_value(U&& InValue) {
        if (this->State->ShouldAbort()) {
            this->State->MarkCancelled();
            return;
        }
        this->State->SetResult(Forward<U>(InValue));
    }
};

/**
 * @brief void 返回协程 Promise 特化实现
 */
template <>
class TGameCoroPromise<void> final : public TGameCoroPromiseBase<void> {
public:
    /**
     * @brief 创建关联的外部 void 协程任务句柄
     * @return TGameCoroTask<void> 实例
     */
    [[nodiscard]] TGameCoroTask<void> get_return_object() noexcept;

    /**
     * @brief 处理 co_return 完成并通知共享状态（若此时宿主已失效或已请求取消则转为标记 Cancelled）
     */
    void return_void() {
        if (this->State->ShouldAbort()) {
            this->State->MarkCancelled();
            return;
        }
        this->State->SetCompleted();
    }
};

} // namespace Game::Coro::Detail
