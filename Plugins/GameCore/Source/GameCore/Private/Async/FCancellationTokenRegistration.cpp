/**
 * @file FCancellationTokenRegistration.cpp
 * @brief 异步取消回调注销控制句柄实现
 */

#include "Async/FCancellationTokenRegistration.h"

#include "Async/FCancellationState.h"

/**
 * @brief 构造注销控制句柄
 * @param InState 状态弱引用
 * @param InCallbackId 回调序号
 */
FCancellationTokenRegistration::FCancellationTokenRegistration(
    TWeakPtr<FCancellationState> InState,
    uint64 InCallbackId
) noexcept
    : WeakState(MoveTemp(InState))
    , CallbackId(InCallbackId) {
}

/**
 * @brief 析构时自动解绑回调
 */
FCancellationTokenRegistration::~FCancellationTokenRegistration() {
    Unregister();
}

/**
 * @brief 移动构造函数
 * @param Other 源句柄
 */
FCancellationTokenRegistration::FCancellationTokenRegistration(FCancellationTokenRegistration&& Other) noexcept
    : WeakState(MoveTemp(Other.WeakState))
    , CallbackId(Other.CallbackId) {
    Other.CallbackId = 0;
}

/**
 * @brief 移动赋值操作符
 * @param Other 源句柄
 * @return 自身引用
 */
FCancellationTokenRegistration& FCancellationTokenRegistration::operator=(FCancellationTokenRegistration&& Other) noexcept {
    if (this != &Other) {
        Unregister();
        WeakState = MoveTemp(Other.WeakState);
        CallbackId = Other.CallbackId;
        Other.CallbackId = 0;
    }
    return *this;
}

/**
 * @brief 主动解绑注销回调
 */
void FCancellationTokenRegistration::Unregister() noexcept {
    if (CallbackId != 0) {
        if (const TSharedPtr<FCancellationState> Pinned = WeakState.Pin()) {
            Pinned->UnregisterCallback(CallbackId);
        }
        CallbackId = 0;
    }
}
