/**
 * @file FGameCoroStateBase.cpp
 * @brief C++20 协程跨线程共享状态基类实现
 */

#include "Async/FGameCoroStateBase.h"

#include "Async/FGameCoroSuspensionGuard.h"
#include "Async/FGameThreadTaskRunner.h"
#include "Logging/GameCoreLog.h"
#include "Misc/ScopeLock.h"

/**
 * @brief 析构函数：确保外部取消令牌监听安全注销
 */
FGameCoroStateBase::~FGameCoroStateBase() {
    FCancellationTokenRegistration OldReg;
    {
        FScopeLock Lock(&StateLock);
        OldReg = MoveTemp(ExternalTokenReg);
    }
    OldReg.Unregister();
}

/**
 * @brief 绑定宿主 UObject 生命周期守卫与外部取消令牌，并建立推送式取消联动
 * @param InOwner 宿主对象弱引用
 * @param bInHasOwner 是否启用宿主存活强制校验
 * @param InToken 外部协同取消令牌
 */
void FGameCoroStateBase::BindExecutionContext(
    TWeakObjectPtr<UObject> InOwner,
    bool bInHasOwner,
    FCancellationToken InToken
) {
    FCancellationTokenRegistration PreviousReg;
    FCancellationToken LocalToken;
    {
        FScopeLock Lock(&StateLock);
        PreviousReg = MoveTemp(ExternalTokenReg);
        OwnerWeak = InOwner;
        bOwnerNullAtBind = bInHasOwner && InOwner.IsExplicitlyNull();
        bHasOwnerGuard.store(bInHasOwner, std::memory_order_release);
        ExternalToken = MoveTemp(InToken);
        bHasExternalToken.store(ExternalToken.CanBeCancelled(), std::memory_order_release);
        LocalToken = ExternalToken;
    }
    PreviousReg.Unregister();

    if (LocalToken.CanBeCancelled() && Status.load(std::memory_order_acquire) == EGameCoroStatus::Running) {
        TWeakPtr<FGameCoroStateBase, ESPMode::ThreadSafe> WeakSelf = AsWeak();
        FCancellationTokenRegistration NewReg = LocalToken.Register([WeakSelf]() {
            if (const TSharedPtr<FGameCoroStateBase, ESPMode::ThreadSafe> Pinned = WeakSelf.Pin()) {
                Pinned->RequestCancel();
            }
        });

        bool bKeepReg = false;
        FCancellationTokenRegistration ExcessReg;
        {
            FScopeLock Lock(&StateLock);
            if (Status.load(std::memory_order_acquire) == EGameCoroStatus::Running
                && ExternalToken == LocalToken) {
                ExternalTokenReg = MoveTemp(NewReg);
                bKeepReg = true;
            } else {
                ExcessReg = MoveTemp(NewReg);
            }
        }
        if (!bKeepReg) {
            ExcessReg.Unregister();
        }
    }

    if (bOwnerNullAtBind) {
        GAMECORE_LOG(LogGameCoreAsync, Verbose, TEXT("【Async】协程 BindExecutionContext 检测到空宿主指针，将自动触发取消。"));
    }
}

/**
 * @brief 主动请求取消当前运行中的协程；若正处于挂起点则立即唤醒守卫自毁协程帧
 * @return 首次成功触发取消请求返回 true；若已进入终态或已请求取消则返回 false
 */
bool FGameCoroStateBase::RequestCancel() noexcept {
    if (Status.load(std::memory_order_acquire) != EGameCoroStatus::Running) {
        return false;
    }
    const bool bFirst = !bCancelRequested.exchange(true, std::memory_order_acq_rel);
    if (!bFirst) {
        return false;
    }

    TSharedPtr<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> GuardPin;
    {
        FScopeLock Lock(&StateLock);
        if (Status.load(std::memory_order_acquire) != EGameCoroStatus::Running) {
            return false;
        }
        GuardPin = CurrentSuspensionGuard.Pin();
        CurrentSuspensionGuard.Reset();
    }
    if (GuardPin.IsValid()) {
        GuardPin->AbortAndDestroyFrame();
    }
    return true;
}

/**
 * @brief 注册当前挂起状态的守卫弱引用（若协程已取消或外部令牌已触发，返回 false 避免继续挂起）
 * @param InGuard 挂起守卫共享引用
 * @return 注册成功返回 true，已处于取消态返回 false
 */
bool FGameCoroStateBase::RegisterSuspensionGuard(
    const TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe>& InGuard
) {
    FScopeLock Lock(&StateLock);
    if (bCancelRequested.load(std::memory_order_acquire)
        || Status.load(std::memory_order_acquire) != EGameCoroStatus::Running
        || ExternalToken.IsCancellationRequested()) {
        return false;
    }
    CurrentSuspensionGuard = InGuard;
    return true;
}

/**
 * @brief 注销当前挂起守卫
 * @param InGuard 待注销守卫指针
 */
void FGameCoroStateBase::UnregisterSuspensionGuard(const FGameCoroSuspensionGuard* InGuard) {
    FScopeLock Lock(&StateLock);
    if (const TSharedPtr<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> Pinned = CurrentSuspensionGuard.Pin()) {
        if (Pinned.Get() == InGuard) {
            CurrentSuspensionGuard.Reset();
        }
    }
}

/**
 * @brief 查询当前协程是否已被请求取消或绑定宿主已销毁失效
 * @return 应当立即中止并销毁协程帧返回 true
 */
bool FGameCoroStateBase::ShouldAbort() const noexcept {
    if (bCancelRequested.load(std::memory_order_acquire)) {
        return true;
    }
    if (Status.load(std::memory_order_acquire) == EGameCoroStatus::Cancelled) {
        return true;
    }

    const bool bCheckToken = bHasExternalToken.load(std::memory_order_acquire);
    const bool bCheckOwner = bHasOwnerGuard.load(std::memory_order_acquire);
    if (!bCheckToken && !bCheckOwner) {
        return false;
    }

    FCancellationToken LocalToken;
    TWeakObjectPtr<UObject> LocalOwner;
    bool bLocalNullAtBind = false;
    {
        FScopeLock Lock(&StateLock);
        if (bCheckToken) {
            LocalToken = ExternalToken;
        }
        if (bCheckOwner) {
            LocalOwner = OwnerWeak;
            bLocalNullAtBind = bOwnerNullAtBind;
        }
    }
    if (bCheckToken && LocalToken.IsCancellationRequested()) {
        return true;
    }
    if (bCheckOwner) {
        if (bLocalNullAtBind) {
            return true;
        }
        if (IsInGameThread()) {
            if (!LocalOwner.IsValid()) {
                return true;
            }
        } else {
            if (!LocalOwner.IsValid(false, true)) {
                return true;
            }
        }
    }
    return false;
}

/**
 * @brief 将协程状态原子标记为已取消并出锁派发所有完成回调
 * @return 首次进入终态返回 true
 */
bool FGameCoroStateBase::MarkCancelled() {
    TArray<FCompletionCallback> LocalCallbacks;
    FCancellationTokenRegistration LocalReg;
    {
        FScopeLock Lock(&StateLock);
        EGameCoroStatus Expected = EGameCoroStatus::Running;
        if (!Status.compare_exchange_strong(Expected, EGameCoroStatus::Cancelled, std::memory_order_acq_rel)) {
            return false;
        }
        bCancelRequested.store(true, std::memory_order_release);
        LocalCallbacks = MoveTemp(CompletionCallbacks);
        LocalReg = MoveTemp(ExternalTokenReg);
    }
    DispatchCompletionOutOfLock(EGameCoroStatus::Cancelled, MoveTemp(LocalCallbacks), MoveTemp(LocalReg));
    return true;
}

/**
 * @brief 注册当协程到达终态（Completed 或 Cancelled）时执行的回调（若已处于终态则出锁立即执行）
 * @param InCallback 终态回调闭包
 */
void FGameCoroStateBase::AddCompletionCallback(FCompletionCallback InCallback) {
    if (!InCallback) {
        return;
    }
    EGameCoroStatus ImmediateStatus = EGameCoroStatus::Running;
    bool bInvokeImmediately = false;
    {
        FScopeLock Lock(&StateLock);
        ImmediateStatus = Status.load(std::memory_order_acquire);
        if (ImmediateStatus != EGameCoroStatus::Running) {
            bInvokeImmediately = true;
        } else {
            CompletionCallbacks.Add(MoveTemp(InCallback));
        }
    }
    if (bInvokeImmediately) {
        InCallback(ImmediateStatus);
    }
}

/**
 * @brief 统一销毁协程帧并将状态置为已取消（先销毁帧再标终态，若需 GameThread 亲和且当前在后台线程则自动切回主线程执行）
 * @param InState 协程共享状态引用
 * @param InHandle 待销毁协程句柄
 */
void FGameCoroStateBase::DestroyCoroFrameAndCancel(
    TSharedRef<FGameCoroStateBase, ESPMode::ThreadSafe> InState,
    std::coroutine_handle<> InHandle
) noexcept {
    auto ExecuteDestroyAndCancel = [PinnedState = MoveTemp(InState), InHandle]() {
        if (InHandle) {
            InHandle.destroy();
        }
        PinnedState->MarkCancelled();
    };

    if (InState->RequiresGameThreadDestroy() && !IsInGameThread()) {
        FGameThreadTaskRunner::RunOnGameThread(MoveTemp(ExecuteDestroyAndCancel));
        return;
    }
    ExecuteDestroyAndCancel();
}

/**
 * @brief 构造统一的中文取消错误信息
 * @return 标准 FGameError
 */
FGameError FGameCoroStateBase::MakeCancelledError() {
    return FGameError(
        Game::ModuleId::Core,
        Game::CommonErrorCodes::Cancelled,
        EGameErrorSeverity::Error,
        TEXT("【Async】协程已取消或绑定的 UObject 宿主已失效。")
    );
}

/**
 * @brief 构造统一的中文未完成错误信息
 * @return 标准 FGameError
 */
FGameError FGameCoroStateBase::MakeNotCompletedError() {
    return FGameError(
        Game::ModuleId::Core,
        Game::CommonErrorCodes::InvalidState,
        EGameErrorSeverity::Error,
        TEXT("【Async】协程尚未执行完成。")
    );
}

/**
 * @brief 在已持有 StateLock 的前提下尝试将状态从 Running 转换至 Completed 并取出待派发回调与令牌注册
 * @param OutCallbacks 输出完成回调数组
 * @param OutTokenReg 输出外部令牌注销句柄
 * @return 状态成功从 Running 转换至 Completed 返回 true
 */
bool FGameCoroStateBase::TransitionToCompletedUnderLock(
    TArray<FCompletionCallback>& OutCallbacks,
    FCancellationTokenRegistration& OutTokenReg
) {
    EGameCoroStatus Expected = EGameCoroStatus::Running;
    if (!Status.compare_exchange_strong(Expected, EGameCoroStatus::Completed, std::memory_order_acq_rel)) {
        return false;
    }
    OutCallbacks = MoveTemp(CompletionCallbacks);
    OutTokenReg = MoveTemp(ExternalTokenReg);
    return true;
}

/**
 * @brief 在锁外注销外部令牌回调并派发终态回调列表
 * @param FinalStatus 最终生命周期状态
 * @param LocalCallbacks 待派发回调列表
 * @param LocalReg 待注销的外部令牌监听句柄
 */
void FGameCoroStateBase::DispatchCompletionOutOfLock(
    EGameCoroStatus FinalStatus,
    TArray<FCompletionCallback> LocalCallbacks,
    FCancellationTokenRegistration LocalReg
) {
    LocalReg.Unregister();
    for (const FCompletionCallback& Callback : LocalCallbacks) {
        if (Callback) {
            Callback(FinalStatus);
        }
    }
}

/**
 * @brief 将协程状态原子标记为已完成并出锁派发所有完成回调
 * @return 首次进入终态返回 true
 */
bool FGameCoroStateBase::MarkCompletedProtected() {
    TArray<FCompletionCallback> LocalCallbacks;
    FCancellationTokenRegistration LocalReg;
    {
        FScopeLock Lock(&StateLock);
        if (!TransitionToCompletedUnderLock(LocalCallbacks, LocalReg)) {
            return false;
        }
    }
    DispatchCompletionOutOfLock(EGameCoroStatus::Completed, MoveTemp(LocalCallbacks), MoveTemp(LocalReg));
    return true;
}
