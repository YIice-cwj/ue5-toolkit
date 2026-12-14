/**
 * @file FCancellationState.h
 * @brief 异步取消内部共享状态（承载原子取消标志、互斥锁与出锁派发列表）
 */

#pragma once

#include "CoreMinimal.h"
#include "Async/FCancellationTokenRegistration.h"
#include "HAL/CriticalSection.h"
#include "Templates/Function.h"
#include "Templates/SharedPointer.h"

#include <atomic>

/**
 * @brief 内部取消共享状态（承载原子取消标志、互斥锁与出锁派发列表）
 */
class GAMECORE_API FCancellationState : public TSharedFromThis<FCancellationState> {
public:
    FCancellationState() = default;
    ~FCancellationState() = default;

    FCancellationState(const FCancellationState&) = delete;
    FCancellationState& operator=(const FCancellationState&) = delete;
    FCancellationState(FCancellationState&&) = delete;
    FCancellationState& operator=(FCancellationState&&) = delete;

    /**
     * @brief 查询是否已触发取消请求
     * @return 已取消返回 true
     */
    [[nodiscard]] bool IsCancellationRequested() const noexcept {
        return bCancelled.load(std::memory_order_acquire);
    }

    /**
     * @brief 触发取消并无锁派发所有已注册的回调（严格遵循出锁派发铁律）
     * @return 首次触发返回 true，若此前已处于取消态返回 false
     */
    bool RequestCancel();

    /**
     * @brief 注册取消监听回调（若已处于取消态则出锁立即同步调用）
     * @param Callback 待派发的回调闭包
     * @return 注销控制句柄
     */
    [[nodiscard]] FCancellationTokenRegistration RegisterCallback(TFunction<void()> Callback);

    /**
     * @brief 根据序号移除已注册的回调
     * @param CallbackId 目标回调序号
     */
    void UnregisterCallback(uint64 CallbackId) noexcept;

private:
    struct FCallbackEntry {
        uint64 Id = 0;
        TFunction<void()> Action;
    };

private:
    std::atomic<bool> bCancelled{false};
    mutable FCriticalSection Lock;
    TArray<FCallbackEntry> Callbacks;
    uint64 NextCallbackId = 1;
};
