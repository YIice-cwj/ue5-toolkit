/**
 * @file FListenerHub.cpp
 * @brief 中央监听总线非模板实现（模板成员实现在 FListenerHub.h）
 */

#include "Listener/FListenerHub.h"

/**
 * @brief 获取全局单例
 * @return 单例引用
 */
FListenerHub& FListenerHub::Get() {
    static FListenerHub Instance;
    return Instance;
}

/**
 * @brief 清空重置所有已注册事件与监听器（先在锁外清空并释放全部通道，防止回调析构重入自死锁）
 */
void FListenerHub::Reset() {
    TMap<FName, TSharedPtr<FEventBase>> RetiredEvents;
    {
        FWriteScopeLock WriteLock(EventsLock);
        RetiredEvents = MoveTemp(Events);
        Events.Reset();
    }
    for (const TPair<FName, TSharedPtr<FEventBase>>& Pair : RetiredEvents) {
        if (Pair.Value.IsValid()) {
            Pair.Value->ResetAll();
        }
    }
    GAMECORE_LOG(LogGameCoreListener, Verbose, TEXT("【事件总线】已清空全部 %d 个事件通道及订阅。"), RetiredEvents.Num());
}

/**
 * @brief 获取当前已注册的事件通道总数
 * @return 活跃事件通道数量
 */
int32 FListenerHub::Num() const {
    FReadScopeLock ReadLock(EventsLock);
    return Events.Num();
}

/**
 * @brief 检查总线中是否没有任何已注册事件通道
 * @return 为空返回 true
 */
bool FListenerHub::IsEmpty() const {
    FReadScopeLock ReadLock(EventsLock);
    return Events.IsEmpty();
}

/**
 * @brief 检查指定名称的事件通道是否已存在
 * @param EventName 事件名
 * @return 存在返回 true
 */
bool FListenerHub::Contains(const FName& EventName) const {
    if (EventName.IsNone()) {
        return false;
    }
    FReadScopeLock ReadLock(EventsLock);
    return Events.Contains(EventName);
}

/**
 * @brief 检查指定事件通道当前是否有活跃监听者（供发射端在打包昂贵载荷前做短路优化）
 * @param EventName 事件名
 * @return 存在且有活跃监听者返回 true
 */
bool FListenerHub::HasListeners(const FName& EventName) const {
    return NumListeners(EventName) > 0;
}

/**
 * @brief 获取指定事件通道的当前活跃监听者数量
 * @param EventName 事件名
 * @return 活跃监听者数量；通道不存在返回 0
 */
int32 FListenerHub::NumListeners(const FName& EventName) const {
    if (EventName.IsNone()) {
        return 0;
    }
    TSharedPtr<FEventBase> FoundEvent;
    {
        FReadScopeLock ReadLock(EventsLock);
        if (const TSharedPtr<FEventBase>* Found = Events.Find(EventName)) {
            FoundEvent = *Found;
        }
    }
    return FoundEvent.IsValid() ? FoundEvent->NumListeners() : 0;
}

/**
 * @brief 尝试回收已空事件通道（写锁下二次校验是否为空，锁外释放通道对象）
 * @param EventName 事件名
 * @param TargetEvent 触发回收检查的事件指针
 */
void FListenerHub::TryPruneEmptyEvent(const FName& EventName, const FEventBase* TargetEvent) {
    TSharedPtr<FEventBase> RetiredEvent;
    {
        FWriteScopeLock WriteLock(EventsLock);
        TSharedPtr<FEventBase>* Found = Events.Find(EventName);
        if (Found != nullptr && Found->Get() == TargetEvent && (*Found)->NumListeners() == 0) {
            RetiredEvent = MoveTemp(*Found);
            Events.Remove(EventName);
        }
    }
}
