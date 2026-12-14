/**
 * @file FGameCoroSuspensionGuard.h
 * @brief 挂起点协程帧 RAII 托管守卫声明（确保 resume 与 destroy 严格互斥且仅执行一次）
 */

#pragma once

#include "CoreMinimal.h"

#include <atomic>
#include <coroutine>

class FGameCoroStateBase;

/**
 * @brief 挂起点协程帧 RAII 托管守卫（确保 resume 与 destroy 严格互斥且仅执行一次，调度器清退时自动销毁帧防泄漏）
 *
 * 锁顺序与 ABBA 防死锁契约：
 * 1. `LifecycleState` 原子状态机与 `FGameCoroStateBase::StateLock` 保持严格偏序隔离；
 * 2. `RequestCancel()` 必须在释放 `StateLock` 后才调用 `AbortAndDestroyFrame()`，禁止持 `StateLock` 重入守卫状态机；
 * 3. `ExecuteResumeOrAbort()` / `ExecuteAbortAndDestroy()` 先将 `LifecycleState` 原子切入终态 `Handled`，再调用 `State->UnregisterSuspensionGuard(this)` 获取 `StateLock`，从结构上杜绝 ABBA 锁环。
 */
class GAMECORE_API FGameCoroSuspensionGuard : public TSharedFromThis<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> {
public:
    /**
     * @brief 构造绑定挂起协程帧与共享状态的 RAII 守卫
     * @param InHandle 挂起中的标准协程句柄
     * @param InState 协程共享状态引用
     */
    FGameCoroSuspensionGuard(
        std::coroutine_handle<> InHandle,
        TSharedRef<FGameCoroStateBase, ESPMode::ThreadSafe> InState
    ) noexcept;

    /**
     * @brief 析构函数：若挂起回调因调度器清空或关停从未被调用，自动销毁协程帧并标记 Cancelled 防内存泄漏
     */
    ~FGameCoroSuspensionGuard();

    FGameCoroSuspensionGuard(const FGameCoroSuspensionGuard&) = delete;
    FGameCoroSuspensionGuard& operator=(const FGameCoroSuspensionGuard&) = delete;

    /**
     * @brief 唤醒前校验宿主存活与取消状态：同线程同步调用延迟至 NotifySuspendCompleted，跨线程目标线程退避等待挂起收尾后严格在本线程 resume
     * @return 成功恢复执行（或同线程延迟至 await_suspend 退出时恢复）返回 true，被拦截并自毁返回 false
     */
    bool ResumeOrAbort();

    /**
     * @brief 标记 await_suspend 已安全执行完成并退出底层调用栈，若期间有待恢复或待中止请求则统一执行
     */
    void NotifySuspendCompleted();

    /**
     * @brief 强制中止并销毁挂起中的协程帧（若仍在 await_suspend 栈帧内则延迟至 NotifySuspendCompleted 执行帧销毁与取消标记）
     */
    void AbortAndDestroyFrame();

    /**
     * @brief 获取关联的协程共享状态引用
     * @return 共享状态引用
     */
    [[nodiscard]] const TSharedRef<FGameCoroStateBase, ESPMode::ThreadSafe>& GetState() const noexcept {
        return State;
    }

    /**
     * @brief 查询守卫是否已进入最终消费处置态
     * @return 已执行 resume 或 abort/destroy 返回 true
     */
    [[nodiscard]] bool IsHandled() const noexcept {
        return LifecycleState.load(std::memory_order_acquire) == ELifecycleState::Handled;
    }

private:
    enum class ELifecycleState : uint8 {
        Suspending = 0,
        SuspendingPendingResume = 1,
        SuspendingPendingAbort = 2,
        Suspended = 3,
        Handled = 4
    };

private:
    /**
     * @brief 执行实际恢复或自毁
     * @return 成功恢复返回 true，取消或自毁返回 false
     */
    bool ExecuteResumeOrAbort();

    /**
     * @brief 执行实际注销、协程帧销毁与取消标记
     */
    void ExecuteAbortAndDestroy();

private:
    std::coroutine_handle<> CoroHandle;
    TSharedRef<FGameCoroStateBase, ESPMode::ThreadSafe> State;
    const uint32 SuspendingThreadId = 0;
    std::atomic<ELifecycleState> LifecycleState{ELifecycleState::Suspending};
};
