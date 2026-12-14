/**
 * @file FCancellationState.cpp
 * @brief 异步取消内部共享状态实现（严格遵循出锁派发铁律）
 */

#include "Async/FCancellationState.h"

#include "Logging/GameCoreLog.h"
#include "Misc/ScopeLock.h"

/**
 * @brief 触发取消并无锁派发所有已注册的回调
 * @return 首次触发返回 true，重复调用返回 false
 */
bool FCancellationState::RequestCancel() {
    bool bExpected = false;
    if (!bCancelled.compare_exchange_strong(bExpected, true, std::memory_order_acq_rel)) {
        return false;
    }

    TArray<FCallbackEntry> PendingCallbacks;
    {
        FScopeLock ScopeLock(&Lock);
        PendingCallbacks = MoveTemp(Callbacks);
    }

    GAMECORE_LOG(LogGameCoreAsync, Verbose, TEXT("【Async】FCancellationState::RequestCancel 触发取消并出锁派发 %d 个回调。"), PendingCallbacks.Num());
    for (const FCallbackEntry& Entry : PendingCallbacks) {
        if (Entry.Action) {
            Entry.Action();
        }
    }

    return true;
}

/**
 * @brief 注册取消监听回调
 * @param Callback 待派发的回调闭包
 * @return 注销控制句柄
 */
FCancellationTokenRegistration FCancellationState::RegisterCallback(TFunction<void()> Callback) {
    if (!Callback) {
        return FCancellationTokenRegistration();
    }

    if (bCancelled.load(std::memory_order_acquire)) {
        Callback();
        return FCancellationTokenRegistration();
    }

    bool bCallImmediately = false;
    uint64 AssignedId = 0;

    {
        FScopeLock ScopeLock(&Lock);
        if (bCancelled.load(std::memory_order_acquire)) {
            bCallImmediately = true;
        } else {
            AssignedId = NextCallbackId++;
            Callbacks.Add(FCallbackEntry{AssignedId, MoveTemp(Callback)});
        }
    }

    if (bCallImmediately) {
        Callback();
        return FCancellationTokenRegistration();
    }

    return FCancellationTokenRegistration(AsWeak(), AssignedId);
}

/**
 * @brief 根据序号移除已注册的回调
 * @param CallbackId 目标回调序号
 */
void FCancellationState::UnregisterCallback(uint64 CallbackId) noexcept {
    if (CallbackId == 0) {
        return;
    }

    FScopeLock ScopeLock(&Lock);
    Callbacks.RemoveAllSwap([CallbackId](const FCallbackEntry& Entry) noexcept {
        return Entry.Id == CallbackId;
    });
}
