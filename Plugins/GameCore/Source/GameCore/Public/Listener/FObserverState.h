/**
 * @file FObserverState.h
 * @brief 观察者线程安全内部共享状态模板类（读写分离 + 实例级 FIFO 派发器 + 原子活跃守卫）
 */

#pragma once

#include "CoreMinimal.h"
#include "Misc/ScopeRWLock.h"
#include "UObject/WeakObjectPtrTemplates.h"

#include <atomic>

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
        /**
         * @brief 主线程在途派发计数 RAII 令牌（无论任务正常执行还是取消销毁均保证计数准确归零）
         */
        struct FPendingDispatchToken {
            TSharedRef<FListenerEntry, ESPMode::ThreadSafe> Entry;

            /**
             * @brief 构造并绑定目标监听条目引用
             * @param InEntry 监听条目共享引用
             */
            explicit FPendingDispatchToken(TSharedRef<FListenerEntry, ESPMode::ThreadSafe> InEntry) noexcept
                : Entry(MoveTemp(InEntry)) {
            }

            /**
             * @brief 析构时原子递减主线程在途派发计数
             */
            ~FPendingDispatchToken() noexcept {
                Entry->PendingGameThreadDispatches.fetch_sub(1, std::memory_order_acq_rel);
            }
        };

        uint64 SubscriptionId = 0;
        std::atomic<bool> bActive{true};
        FListener Callback;
        TWeakObjectPtr<UObject> Owner;
        mutable std::atomic<int32> PendingGameThreadDispatches{0};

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
            , Owner(MoveTemp(Other.Owner))
            , PendingGameThreadDispatches(Other.PendingGameThreadDispatches.load(std::memory_order_relaxed)) {
        }

        /**
         * @brief 检查显式绑定的宿主 UObject 是否已失效销毁
         * @return 宿主已销毁返回 true，未绑定宿主或宿主仍有效返回 false
         */
        [[nodiscard]] bool IsOwnerExpired() const {
            return !Owner.IsExplicitlyNull() && !Owner.IsValid();
        }

        /**
         * @brief 按宿主绑定策略与条目活跃态安全派发回调（含跨线程与在途排队场景的 FIFO 保序切回主线程）
         * @param Entry 监听条目强引用
         * @param ValueSnapshot 待派发的值快照
         * @param ObserverName 观察者诊断名称
         */
        static void InvokeEntryWithGuard(
            const TSharedRef<FListenerEntry, ESPMode::ThreadSafe>& Entry,
            ConstReference ValueSnapshot,
            const FName& ObserverName
        ) {
            if (!Entry->bActive.load(std::memory_order_acquire)) {
                return;
            }
            if (Entry->Owner.IsExplicitlyNull()) {
                Entry->Callback(ValueSnapshot);
                return;
            }
            if (IsInGameThread() && Entry->PendingGameThreadDispatches.load(std::memory_order_acquire) == 0) {
                if (Entry->Owner.IsValid()) {
                    Entry->Callback(ValueSnapshot);
                }
                return;
            }
            GAMECORE_LOG(
                LogGameCoreListener,
                Verbose,
                TEXT("【值观察者】观察者 [%s] 存在跨线程或在途主线程派发，通过主线程队列 FIFO 安全派发。"),
                *ObserverName.ToString()
            );
            Entry->PendingGameThreadDispatches.fetch_add(1, std::memory_order_acq_rel);
            const TSharedRef<FPendingDispatchToken, ESPMode::ThreadSafe> PendingToken =
                MakeShared<FPendingDispatchToken, ESPMode::ThreadSafe>(Entry);
            FGameThreadTaskRunner::RunOnGameThread(
                Entry->Owner,
                [Entry, ValueCopy = ValueSnapshot, PendingToken]() {
                    (void)PendingToken;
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

    /**
     * @brief 值提交结果结构
     */
    struct FSetValueResult {
        bool bChanged = false;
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
    [[nodiscard]] uint64 AddListener(FListener InListener, const TWeakObjectPtr<UObject>& InOwner) {
        return Listeners.Add(FListenerEntry(MoveTemp(InListener), InOwner));
    }

    /**
     * @brief 在值读锁内原子完成注册并抓取当前值入队回放通知
     * @param InListener 有效非空回调闭包
     * @param InOwner 可选绑定宿主弱引用
     * @param ObserverName 所属观察者诊断名称
     * @return 包含订阅 ID 与是否当选 Drainer 的结果
     */
    [[nodiscard]] FSubscribeSnapshot AddListenerWithReplay(
        FListener InListener,
        const TWeakObjectPtr<UObject>& InOwner,
        const FName& ObserverName
    ) {
        FSubscribeSnapshot Result;
        FReadScopeLock ValueReadLock(ValueLock);
        TSharedPtr<FListenerEntry, ESPMode::ThreadSafe> EntryPtr;
        Result.SubscriptionId = Listeners.Add(FListenerEntry(MoveTemp(InListener), InOwner), &EntryPtr);
        const TSharedRef<FListenerEntry, ESPMode::ThreadSafe> EntryRef = EntryPtr.ToSharedRef();
        Result.bShouldDrain = Dispatcher.Enqueue(
            [EntryRef, CurrentValue = Value, ObserverName]() {
                FListenerEntry::InvokeEntryWithGuard(EntryRef, CurrentValue, ObserverName);
            }
        );
        return Result;
    }

    /**
     * @brief 清理已销毁的 UObject 宿主监听条目（须在 GameThread 调用）
     */
    void PurgeExpiredOwners() {
        if (!IsInGameThread()) {
            return;
        }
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

    /**
     * @brief 在写锁内统一完成可选相等性判定、宿主清理、新值提交、版本号递增与广播入队
     * @tparam bOnlyIfChanged 是否在值未变化时短路跳过写入与广播
     * @tparam U 值转发类型
     * @param InValue 待提交的新值
     * @param bBroadcast 是否向监听者广播本次变更
     * @param InVersion 所属观察者的版本号原子计数器引用
     * @param ObserverName 所属观察者诊断名称
     * @return 包含实际变更标记与是否当选 Drainer 的结果结构
     */
    template <bool bOnlyIfChanged, typename U>
    [[nodiscard]] FSetValueResult SetValueInternal(
        U&& InValue,
        bool bBroadcast,
        std::atomic<uint32>& InVersion,
        const FName& ObserverName
    ) {
        FSetValueResult Result;
        FWriteScopeLock ValueWriteLock(ValueLock);
        if constexpr (bOnlyIfChanged) {
            if (Value == InValue) {
                return Result;
            }
        }
        Result.bChanged = true;
        PurgeExpiredOwners();
        Value = Forward<U>(InValue);
        if (!bBroadcast) {
            return Result;
        }
        InVersion.fetch_add(1, std::memory_order_release);
        const typename TCowListenerList<FListenerEntry>::FSnapshotPtr Snapshot = Listeners.GetSnapshot();
        if (!Snapshot.IsValid()) {
            return Result;
        }
        Result.bShouldDrain = Dispatcher.Enqueue(
            [Snapshot, ValueSnapshot = Value, ObserverName]() {
                for (const TSharedRef<FListenerEntry, ESPMode::ThreadSafe>& Entry : *Snapshot) {
                    FListenerEntry::InvokeEntryWithGuard(Entry, ValueSnapshot, ObserverName);
                }
            }
        );
        return Result;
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
