/**
 * @file FObserverState.h
 * @brief 观察者线程安全内部共享状态模板类（读写分离 + 实例级 FIFO 派发器 + 原子活跃守卫）
 */

#pragma once

#include "CoreMinimal.h"
#include "Misc/ScopeRWLock.h"
#include "UObject/WeakObjectPtrTemplates.h"

#include "Async/FGameThreadTaskRunner.h"
#include "Listener/FNotificationDispatcher.h"
#include "Listener/FObserverStateBase.h"
#include "Listener/TCowListenerList.h"
#include "Logging/GameCoreLog.h"

class UObject;

/**
 * @brief 模板状态：受保护值 + 复用 TCowListenerList + 实例级 FIFO 通知派发器
 * @tparam T 值类型
 */
template<typename T>
class FObserverState : public FObserverStateBase {
public:
    using ValueType = T;
    using ConstReference = const T&;
    using FListener = TFunction<void(ConstReference)>;

    /**
     * @brief 监听条目结构（含订阅 ID、原子活跃守卫、回调及弱引用宿主）
     */
    struct FListenerEntry {
        uint64 SubscriptionId = 0;
        std::atomic<bool> bActive{true};
        FListener Callback;
        TWeakObjectPtr<UObject> Owner;

        /**
         * @brief 构造监听条目
         * @param InCallback 回调闭包
         * @param InOwner 弱引用宿主
         */
        FListenerEntry(FListener InCallback, const TWeakObjectPtr<UObject>& InOwner)
            : Callback(MoveTemp(InCallback))
            , Owner(InOwner) {
        }

        /**
         * @brief 移动构造函数
         * @param Other 源监听条目
         */
        FListenerEntry(FListenerEntry&& Other) noexcept
            : SubscriptionId(Other.SubscriptionId)
            , bActive(Other.bActive.load(std::memory_order_relaxed))
            , Callback(MoveTemp(Other.Callback))
            , Owner(MoveTemp(Other.Owner)) {
        }

        /**
         * @brief 检查显式绑定的宿主 UObject 是否已失效销毁
         * @return 宿主已销毁返回 true，未绑定宿主或宿主仍有效返回 false
         */
        [[nodiscard]] bool IsOwnerExpired() const {
            return !Owner.IsExplicitlyNull() && !Owner.IsValid();
        }

        /**
         * @brief 按宿主绑定策略与条目活跃态安全派发回调（非主线程触发 UObject 宿主回调时自动切回主线程并在执行前二次校验 bActive）
         * @param Entry 监听条目强引用
         * @param ValueSnapshot 待派发的值快照
         */
        static void InvokeEntryWithGuard(
            const TSharedRef<FListenerEntry, ESPMode::ThreadSafe>& Entry,
            ConstReference ValueSnapshot
        ) {
            if (!Entry->bActive.load(std::memory_order_acquire)) {
                return;
            }
            if (Entry->Owner.IsExplicitlyNull()) {
                Entry->Callback(ValueSnapshot);
                return;
            }
            if (IsInGameThread()) {
                if (Entry->Owner.IsValid()) {
                    Entry->Callback(ValueSnapshot);
                }
                return;
            }
            GAMECORE_LOG(
                LogGameCoreListener,
                Verbose,
                TEXT("【值观察者】检测到跨线程触发带 UObject 宿主回调，已切回游戏主线程安全派发。")
            );
            FGameThreadTaskRunner::RunOnGameThread(
                Entry->Owner,
                [Entry, ValueCopy = ValueSnapshot]() {
                    if (Entry->bActive.load(std::memory_order_acquire)) {
                        Entry->Callback(ValueCopy);
                    }
                }
            );
        }
    };

    /**
     * @brief 注册并回放结果结构
     */
    struct FSubscribeSnapshot {
        uint64 SubscriptionId = 0;
        bool bShouldDrain = false;
    };

    FObserverState() = default;

    /**
     * @brief 携带指定初始值构造观察者内部共享状态
     * @param InitialValue 初始值常量引用
     */
    explicit FObserverState(ConstReference InitialValue)
        : Value(InitialValue) {
    }

private:
    template<typename> friend class FValueObserver;

    /**
     * @brief 注册监听回调
     * @param InListener 有效非空回调闭包
     * @param InOwner 可选绑定宿主弱引用
     * @return 分配的订阅 ID
     */
    uint64 AddListener(FListener InListener, const TWeakObjectPtr<UObject>& InOwner) {
        return Listeners.Add(FListenerEntry(MoveTemp(InListener), InOwner));
    }

    /**
     * @brief 在值读锁内原子完成注册并抓取当前值入队回放通知
     * @param InListener 有效非空回调闭包
     * @param InOwner 可选绑定宿主弱引用
     * @return 包含订阅 ID 与是否当选 Drainer 的结果
     */
    [[nodiscard]] FSubscribeSnapshot AddListenerWithReplay(FListener InListener, const TWeakObjectPtr<UObject>& InOwner) {
        FSubscribeSnapshot Result;
        FReadScopeLock ValueReadLock(ValueLock);
        TSharedPtr<FListenerEntry, ESPMode::ThreadSafe> EntryPtr;
        Result.SubscriptionId = Listeners.Add(FListenerEntry(MoveTemp(InListener), InOwner), &EntryPtr);
        if (EntryPtr.IsValid()) {
            const TSharedRef<FListenerEntry, ESPMode::ThreadSafe> EntryRef = EntryPtr.ToSharedRef();
            Result.bShouldDrain = Dispatcher.Enqueue(
                [EntryRef, CurrentValue = Value]() {
                    FListenerEntry::InvokeEntryWithGuard(EntryRef, CurrentValue);
                }
            );
        }
        return Result;
    }

    /**
     * @brief 写值、清理已过期宿主条目并按需将快照广播压入实例 FIFO 队列
     * @param InValue 待写入的新值
     * @param bBroadcast 是否向监听者广播本次变更
     * @return 若当前调用当选 Drainer 则返回 true
     */
    [[nodiscard]] bool SetValueAndPurge(ConstReference InValue, bool bBroadcast) {
        FWriteScopeLock ValueWriteLock(ValueLock);
        if (IsInGameThread()) {
            const int32 PurgedCount = Listeners.RemoveIf([](const FListenerEntry& Entry) {
                return Entry.IsOwnerExpired();
            });
            if (PurgedCount > 0) {
                GAMECORE_LOG(
                    LogGameCoreListener,
                    Verbose,
                    TEXT("【值观察者】主线程惰性清理了 %d 条宿主已销毁的订阅。"),
                    PurgedCount
                );
            }
        }
        Value = InValue;
        if (!bBroadcast) {
            return false;
        }
        const typename TCowListenerList<FListenerEntry>::FSnapshotPtr Snapshot = Listeners.GetSnapshot();
        if (!Snapshot.IsValid() || Snapshot->IsEmpty()) {
            return false;
        }
        return Dispatcher.Enqueue(
            [Snapshot, ValueSnapshot = Value]() {
                for (const TSharedRef<FListenerEntry, ESPMode::ThreadSafe>& Entry : *Snapshot) {
                    FListenerEntry::InvokeEntryWithGuard(Entry, ValueSnapshot);
                }
            }
        );
    }

    /**
     * @brief 排空本观察者实例的挂起通知队列
     */
    void DrainNotifications() {
        Dispatcher.Drain();
    }

    /**
     * @brief 在读锁保护下读取当前值拷贝
     * @return 当前值副本
     */
    [[nodiscard]] ValueType GetValue() const {
        FReadScopeLock ValueReadLock(ValueLock);
        return Value;
    }

    /**
     * @brief 按订阅 ID 移除对应监听者
     * @param SubscriptionId 待移除的订阅 ID
     */
    void RemoveListener(uint64 SubscriptionId) override {
        Listeners.Remove(SubscriptionId);
    }

    /**
     * @brief 返回当前存活监听者数量（主线程调用时自动跳过已失效宿主条目）
     * @return 存活监听者数量
     */
    [[nodiscard]] int32 NumListeners() const {
        const typename TCowListenerList<FListenerEntry>::FSnapshotPtr Snapshot = Listeners.GetSnapshot();
        if (!Snapshot.IsValid()) {
            return 0;
        }
        if (!IsInGameThread()) {
            return Snapshot->Num();
        }
        int32 ActiveCount = 0;
        for (const TSharedRef<FListenerEntry, ESPMode::ThreadSafe>& Entry : *Snapshot) {
            if (!Entry->IsOwnerExpired()) {
                ++ActiveCount;
            }
        }
        return ActiveCount;
    }

private:
    ValueType Value{};
    mutable FRWLock ValueLock;
    TCowListenerList<FListenerEntry> Listeners;
    FNotificationDispatcher Dispatcher;
};
