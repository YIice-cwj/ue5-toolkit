/**
 * @file FGameCoroSuspensionGuard.cpp
 * @brief 挂起点协程帧 RAII 托管守卫实现
 */

#include "Async/FGameCoroSuspensionGuard.h"

#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTLS.h"

/**
 * @brief 构造绑定挂起协程帧与共享状态的 RAII 守卫
 * @param InHandle 挂起中的标准协程句柄
 * @param InState 协程共享状态引用
 */
FGameCoroSuspensionGuard::FGameCoroSuspensionGuard(
    std::coroutine_handle<> InHandle,
    TSharedRef<FGameCoroStateBase, ESPMode::ThreadSafe> InState
) noexcept
    : CoroHandle(InHandle)
    , State(MoveTemp(InState))
    , SuspendingThreadId(FPlatformTLS::GetCurrentThreadId()) {
}

/**
 * @brief 析构函数：若挂起回调因调度器清空或关停从未被调用，自动销毁协程帧并标记 Cancelled 防内存泄漏
 */
FGameCoroSuspensionGuard::~FGameCoroSuspensionGuard() {
    const uint8 PreviousState = LifecycleState.exchange(
        static_cast<uint8>(ELifecycleState::Handled),
        std::memory_order_acq_rel
    );
    if (PreviousState != static_cast<uint8>(ELifecycleState::Handled)) {
        ExecuteAbortAndDestroy();
    }
}

/**
 * @brief 唤醒前校验宿主存活与取消状态：同线程同步调用延迟至 NotifySuspendCompleted，跨线程目标线程等待挂起收尾后严格在本线程 resume
 * @return 成功恢复执行（或同线程延迟至 await_suspend 退出时恢复）返回 true，被拦截并自毁返回 false
 */
bool FGameCoroSuspensionGuard::ResumeOrAbort() {
    const uint32 CurrentThreadId = FPlatformTLS::GetCurrentThreadId();
    uint8 Current = LifecycleState.load(std::memory_order_acquire);
    for (;;) {
        if (Current == static_cast<uint8>(ELifecycleState::Suspending)) {
            if (CurrentThreadId == SuspendingThreadId) {
                if (LifecycleState.compare_exchange_weak(
                    Current,
                    static_cast<uint8>(ELifecycleState::SuspendingPendingResume),
                    std::memory_order_acq_rel,
                    std::memory_order_acquire
                )) {
                    return true;
                }
                continue;
            }
            FPlatformProcess::Yield();
            Current = LifecycleState.load(std::memory_order_acquire);
            continue;
        }
        if (Current == static_cast<uint8>(ELifecycleState::Suspended)) {
            if (LifecycleState.compare_exchange_weak(
                Current,
                static_cast<uint8>(ELifecycleState::Handled),
                std::memory_order_acq_rel,
                std::memory_order_acquire
            )) {
                return ExecuteResumeOrAbort();
            }
            continue;
        }
        return false;
    }
}

/**
 * @brief 标记 await_suspend 已安全执行完成并退出底层调用栈，若期间有待恢复或待中止请求则统一执行
 */
void FGameCoroSuspensionGuard::NotifySuspendCompleted() {
    uint8 Current = LifecycleState.load(std::memory_order_acquire);
    for (;;) {
        if (Current == static_cast<uint8>(ELifecycleState::Suspending)) {
            if (LifecycleState.compare_exchange_weak(
                Current,
                static_cast<uint8>(ELifecycleState::Suspended),
                std::memory_order_acq_rel,
                std::memory_order_acquire
            )) {
                return;
            }
            continue;
        }
        if (Current == static_cast<uint8>(ELifecycleState::SuspendingPendingResume)) {
            if (LifecycleState.compare_exchange_weak(
                Current,
                static_cast<uint8>(ELifecycleState::Handled),
                std::memory_order_acq_rel,
                std::memory_order_acquire
            )) {
                ExecuteResumeOrAbort();
                return;
            }
            continue;
        }
        if (Current == static_cast<uint8>(ELifecycleState::SuspendingPendingAbort)) {
            if (LifecycleState.compare_exchange_weak(
                Current,
                static_cast<uint8>(ELifecycleState::Handled),
                std::memory_order_acq_rel,
                std::memory_order_acquire
            )) {
                ExecuteAbortAndDestroy();
                return;
            }
            continue;
        }
        return;
    }
}

/**
 * @brief 强制中止并销毁挂起中的协程帧（若仍在 await_suspend 栈帧内则延迟至 NotifySuspendCompleted 执行帧销毁与取消标记）
 */
void FGameCoroSuspensionGuard::AbortAndDestroyFrame() {
    uint8 Current = LifecycleState.load(std::memory_order_acquire);
    for (;;) {
        if (Current == static_cast<uint8>(ELifecycleState::Suspending)
            || Current == static_cast<uint8>(ELifecycleState::SuspendingPendingResume)) {
            if (LifecycleState.compare_exchange_weak(
                Current,
                static_cast<uint8>(ELifecycleState::SuspendingPendingAbort),
                std::memory_order_acq_rel,
                std::memory_order_acquire
            )) {
                return;
            }
            continue;
        }
        if (Current == static_cast<uint8>(ELifecycleState::Suspended)) {
            if (LifecycleState.compare_exchange_weak(
                Current,
                static_cast<uint8>(ELifecycleState::Handled),
                std::memory_order_acq_rel,
                std::memory_order_acquire
            )) {
                ExecuteAbortAndDestroy();
                return;
            }
            continue;
        }
        return;
    }
}

/**
 * @brief 执行实际恢复或自毁
 * @return 成功恢复返回 true，取消或自毁返回 false
 */
bool FGameCoroSuspensionGuard::ExecuteResumeOrAbort() {
    State->UnregisterSuspensionGuard(this);
    const std::coroutine_handle<> LocalHandle = CoroHandle;
    CoroHandle = nullptr;
    if (!LocalHandle) {
        return false;
    }
    if (State->ShouldAbort()) {
        FGameCoroStateBase::DestroyCoroFrameAndCancel(State, LocalHandle);
        return false;
    }
    LocalHandle.resume();
    return true;
}

/**
 * @brief 执行实际注销、协程帧销毁与取消标记
 */
void FGameCoroSuspensionGuard::ExecuteAbortAndDestroy() {
    State->UnregisterSuspensionGuard(this);
    const std::coroutine_handle<> LocalHandle = CoroHandle;
    CoroHandle = nullptr;
    FGameCoroStateBase::DestroyCoroFrameAndCancel(State, LocalHandle);
}
