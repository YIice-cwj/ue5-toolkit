/**
 * @file GameCoroPromise.h
 * @brief C++20 无栈协程 await_transform 守卫代理与 Promise 协议实现
 */

#pragma once

#include "CoreMinimal.h"
#include "Async/FGameCoroStateBase.h"
#include "Async/FGameCoroSuspensionGuard.h"
#include "Async/GameCoroTypes.h"
#include "Async/TGameCoroState.h"

#include <coroutine>
#include <type_traits>

template <typename T>
class TGameCoroTask;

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

/**
 * @brief 子协程嵌套 co_await 等待器
 * @tparam TChild 子协程返回类型
 */
template <typename TChild>
class TChildTaskAwaiter {
public:
    /**
     * @brief 构造子协程等待器
     * @param InChildState 子协程共享状态
     */
    explicit TChildTaskAwaiter(TSharedRef<TGameCoroState<TChild>, ESPMode::ThreadSafe> InChildState) noexcept
        : ChildState(MoveTemp(InChildState)) {
    }

    /**
     * @brief 若子协程已处于终态则无需挂起
     * @return 已完成或已取消返回 true
     */
    [[nodiscard]] bool await_ready() const noexcept {
        return ChildState->GetStatus() != EGameCoroStatus::Running;
    }

    /**
     * @brief 将父协程的恢复守卫挂载至子协程完成回调链
     * @param InParentGuard 父协程挂起守卫
     */
    void SuspendWithGuard(TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> InParentGuard) {
        ChildState->AddCompletionCallback([InParentGuard]([[maybe_unused]] EGameCoroStatus ChildFinalStatus) {
            InParentGuard->ResumeOrAbort();
        });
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
};

/**
 * @brief 判定类型是否为 TGameCoroTask 实例的特征模板
 * @tparam T 候选类型
 */
template <typename T>
struct TIsGameCoroTask : std::false_type {};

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
     * @brief 拦截上下文绑定指令 co_await Game::Coro::BindContext(...)
     * @param InBinding 宿主与取消令牌绑定描述符
     * @return 绑定 Awaiter
     */
    [[nodiscard]] FBindContextAwaiter await_transform(FGameCoroContextBinding InBinding) noexcept {
        return FBindContextAwaiter{State, MoveTemp(InBinding)};
    }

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
        typename = std::enable_if_t<!TIsGameCoroTask<std::decay_t<TAwaiter>>::value>
    >
    [[nodiscard]] TGuardedAwaiter<std::decay_t<TAwaiter>> await_transform(TAwaiter&& InAwaiter) {
        using FDecayedAwaiter = std::decay_t<TAwaiter>;
        return TGuardedAwaiter<FDecayedAwaiter>(State, Forward<TAwaiter>(InAwaiter));
    }

    /**
     * @brief 获取当前协程关联的共享状态
     * @return 共享状态引用
     */
    [[nodiscard]] const TSharedRef<TGameCoroState<T>, ESPMode::ThreadSafe>& GetState() const noexcept {
        return State;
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
     * @brief 接收 co_return 返回值并写入共享状态（若此时宿主已失效则转为标记 Cancelled）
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
     * @brief 处理 co_return 完成并通知共享状态（若此时宿主已失效则转为标记 Cancelled）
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
