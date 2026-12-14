/**
 * @file FCancellationTokenRegistration.h
 * @brief 异步取消回调注销控制句柄（支持析构自动注销与主动解除绑定）
 */

#pragma once

#include "CoreMinimal.h"
#include "Templates/SharedPointer.h"

class FCancellationState;

/**
 * @brief 取消回调注销控制句柄（支持析构自动注销与主动解除）
 */
class GAMECORE_API FCancellationTokenRegistration {
public:
    FCancellationTokenRegistration() = default;

    /**
     * @brief 构造包含有效绑定的注销句柄
     * @param InState 内部状态弱引用
     * @param InCallbackId 回调唯一序号
     */
    FCancellationTokenRegistration(TWeakPtr<FCancellationState> InState, uint64 InCallbackId) noexcept;

    ~FCancellationTokenRegistration();

    FCancellationTokenRegistration(const FCancellationTokenRegistration&) = delete;
    FCancellationTokenRegistration& operator=(const FCancellationTokenRegistration&) = delete;

    /**
     * @brief 移动构造函数
     * @param Other 源注销句柄
     */
    FCancellationTokenRegistration(FCancellationTokenRegistration&& Other) noexcept;

    /**
     * @brief 移动赋值操作符
     * @param Other 源注销句柄
     * @return 自身引用
     */
    FCancellationTokenRegistration& operator=(FCancellationTokenRegistration&& Other) noexcept;

    /**
     * @brief 主动解绑注销回调
     */
    void Unregister() noexcept;

    /**
     * @brief 查询当前句柄是否仍持有有效的注册回调
     * @return 处于注册态返回 true
     */
    [[nodiscard]] bool IsRegistered() const noexcept {
        return CallbackId != 0;
    }

    /**
     * @brief 布尔显式类型转换运算符
     * @return 处于注册态返回 true
     */
    [[nodiscard]] explicit operator bool() const noexcept {
        return IsRegistered();
    }

private:
    TWeakPtr<FCancellationState> WeakState;
    uint64 CallbackId = 0;
};
