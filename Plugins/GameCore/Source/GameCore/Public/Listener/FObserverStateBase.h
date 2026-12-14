/**
 * @file FObserverStateBase.h
 * @brief 观察者状态非模板基类（供 FObserverSubscription / FValueObserver / FListenerHub / FConfigRegistry 共用）
 */

#pragma once

#include "CoreMinimal.h"

class FObserverSubscription;

/**
 * @brief 观察者状态非模板基类：承担导出、订阅移除契约与 RAII 订阅守卫工厂创建
 */
class GAMECORE_API FObserverStateBase {
public:
    FObserverStateBase() = default;
    virtual ~FObserverStateBase() = default;
    FObserverStateBase(const FObserverStateBase&) = delete;
    FObserverStateBase& operator=(const FObserverStateBase&) = delete;
    FObserverStateBase(FObserverStateBase&&) = delete;
    FObserverStateBase& operator=(FObserverStateBase&&) = delete;

    /**
     * @brief 按订阅 ID 移除一条监听（子类实现，具体移除其回调条目）
     * @param SubscriptionId 订阅 ID
     */
    virtual void RemoveListener(uint64 SubscriptionId) = 0;

    /**
     * @brief 为指定观察者状态实例与订阅 ID 构造并绑定 RAII 订阅守卫（替代跨模块友元授权）
     * @param InState 观察者状态基类共享引用
     * @param InSubscriptionId 分配的唯一订阅 ID
     * @return 已完成绑定的 RAII 订阅守卫共享引用
     */
    [[nodiscard]] static TSharedRef<FObserverSubscription> CreateSubscription(
        const TSharedRef<FObserverStateBase>& InState,
        uint64 InSubscriptionId
    );
};
