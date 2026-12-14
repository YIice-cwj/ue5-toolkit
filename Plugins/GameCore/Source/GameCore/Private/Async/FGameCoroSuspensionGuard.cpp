/**
 * @file FGameCoroSuspensionGuard.cpp
 * @brief 挂起点协程帧 RAII 托管守卫实现
 */

#include "Async/FGameCoroSuspensionGuard.h"

#include "Async/FGameCoroStateBase.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTLS.h"
#include "Logging/GameCoreLog.h"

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
    checkf(static_cast<bool>(CoroHandle), TEXT("【Async】FGameCoroSuspensionGuard 需要有效的非空 std::coroutine_handle。"));
}

/**
 * @brief 析构函数：若挂起回调因调度器清空或关停从未被调用，自动销毁协程帧并标记 Cancelled 防内存泄漏
 */
FGameCoroSuspensionGuard::~FGameCoroSuspensionGuard() {
    const ELifecycleState PreviousState = LifecycleState.exchange(
        ELifecycleState::Handled,
        std::memory_order_acq_rel
    );
    if (PreviousState != ELifecycleState::Handled) {
        GAMECORE_LOG(LogGameCoreAsync, Verbose, TEXT("【Async】FGameCoroSuspensionGuard 析构兜底清理未消费的挂起协程帧。"));
        ExecuteAbortAndDestroy();
    }
}

/**
 * @brief 唤醒前校验宿主存活与取消状态：同线程同步调用延迟至 NotifySuspendCompleted，跨线程目标线程退避等待挂起收尾后严格在本线程 resume
 * @return 成功恢复执行（或同线程延迟至 await_suspend 退出时恢复）返回 true，被拦截并自毁返回 false
 */
bool FGameCoroSuspensionGuard::ResumeOrAbort() {
    const uint32 CurrentThreadId = FPlatformTLS::GetCurrentThreadId();
    ELifecycleState Current = LifecycleState.load(std::memory_order_acquire);
    uint32 SpinCount = 0;

    for (;;) {
        switch (Current) {
        case ELifecycleState::Suspending:
            if (CurrentThreadId == SuspendingThreadId) {
                if (LifecycleState.compare_exchange_weak(
                    Current,
                    ELifecycleState::SuspendingPendingResume,
                    std::memory_order_acq_rel,
                    std::memory_order_acquire
                )) {
                    return true;
                }
            } else {
                if (SpinCount < 32U) {
                    FPlatformProcess::Yield();
                } else {
                    FPlatformProcess::SleepNoStats(0.0f);
                }
                ++SpinCount;
                Current = LifecycleState.load(std::memory_order_acquire);
            }
            break;

        case ELifecycleState::Suspended:
            if (LifecycleState.compare_exchange_weak(
                Current,
                ELifecycleState::Handled,
                std::memory_order_acq_rel,
                std::memory_order_acquire
            )) {
                return ExecuteResumeOrAbort();
            }
            break;

        case ELifecycleState::SuspendingPendingResume:
        case ELifecycleState::SuspendingPendingAbort:
        case ELifecycleState::Handled:
        default:
            return false;
        }
    }
}

/**
 * @brief 标记 await_suspend 已安全执行完成并退出底层调用栈，若期间有待恢复或待中止请求则统一执行
 */
void FGameCoroSuspensionGuard::NotifySuspendCompleted() {
    ELifecycleState Current = LifecycleState.load(std::memory_order_acquire);
    for (;;) {
        switch (Current) {
        case ELifecycleState::Suspending:
            if (LifecycleState.compare_exchange_weak(
                Current,
                ELifecycleState::Suspended,
                std::memory_order_acq_rel,
                std::memory_order_acquire
            )) {
                return;
            }
            break;

        case ELifecycleState::SuspendingPendingResume:
            if (LifecycleState.compare_exchange_weak(
                Current,
                ELifecycleState::Handled,
                std::memory_order_acq_rel,
                std::memory_order_acquire
            )) {
                ExecuteResumeOrAbort();
                return;
            }
            break;

        case ELifecycleState::SuspendingPendingAbort:
            if (LifecycleState.compare_exchange_weak(
                Current,
                ELifecycleState::Handled,
                std::memory_order_acq_rel,
                std::memory_order_acquire
            )) {
                ExecuteAbortAndDestroy();
                return;
            }
            break;

        case ELifecycleState::Suspended:
        case ELifecycleState::Handled:
        default:
            return;
        }
    }
}

/**
 * @brief 强制中止并销毁挂起中的协程帧（若仍在 await_suspend 栈帧内则延迟至 NotifySuspendCompleted 执行帧销毁与取消标记）
 */
void FGameCoroSuspensionGuard::AbortAndDestroyFrame() {
    ELifecycleState Current = LifecycleState.load(std::memory_order_acquire);
    for (;;) {
        switch (Current) {
        case ELifecycleState::Suspending:
        case ELifecycleState::SuspendingPendingResume:
            if (LifecycleState.compare_exchange_weak(
                Current,
                ELifecycleState::SuspendingPendingAbort,
                std::memory_order_acq_rel,
                std::memory_order_acquire
            )) {
                return;
            }
            break;

        case ELifecycleState::Suspended:
            if (LifecycleState.compare_exchange_weak(
                Current,
                ELifecycleState::Handled,
                std::memory_order_acq_rel,
                std::memory_order_acquire
            )) {
                ExecuteAbortAndDestroy();
                return;
            }
            break;

        case ELifecycleState::SuspendingPendingAbort:
        case ELifecycleState::Handled:
        default:
            return;
        }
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
