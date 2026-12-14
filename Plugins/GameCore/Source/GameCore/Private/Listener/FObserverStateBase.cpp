/**
 * @file FObserverStateBase.cpp
 * @brief 观察者状态非模板基类实现
 */

#include "Listener/FObserverStateBase.h"

#include "Listener/FObserverSubscription.h"

/**
 * @brief 为指定观察者状态实例与订阅 ID 构造并绑定 RAII 订阅守卫
 * @param InState 观察者状态基类共享引用
 * @param InSubscriptionId 分配的唯一订阅 ID
 * @return 已完成绑定的 RAII 订阅守卫共享引用
 */
TSharedRef<FObserverSubscription> FObserverStateBase::CreateSubscription(
    const TSharedRef<FObserverStateBase>& InState,
    uint64 InSubscriptionId
) {
    const TSharedRef<FObserverSubscription> Subscription = MakeShared<FObserverSubscription>();
    Subscription->Initialize(InState, InSubscriptionId);
    return Subscription;
}
