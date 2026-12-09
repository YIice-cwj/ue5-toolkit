/**
 * @file FListenerHub.h
 * @brief 中央监听总线（单例）：跨动态库稳定编译期类型指纹 + Copy-on-Write 回调快照
 *
 * 设计思路：
 * - 事件按 FName 存储于 TSharedPtr<FEventBase>（共享所有权），复用 FObserverSubscription RAII 守卫；
 * - 类型安全：以编译期类型签名的 64 位稳定哈希作 TypeID（跨同编译器 DLL/dylib 一致），
 *   叠加载荷 sizeof 一致性双指纹断言，将哈希碰撞压至可忽略；
 * - 并发：基于 TCowListenerList 维护 COW 快照与每条订阅的原子 bActive 守卫；
 *   Emit 仅瞬态持读锁抓取快照指针，出锁后零锁遍历，且退订后的条目立即可见停发；
 * - 生命周期：最后一个监听者退订后自动回收空事件通道，防止动态通道名无界膨胀；
 * - 未注册事件：Subscribe 自动创建（空回调直接返回非活跃守卫而不污染通道）；Emit 静默返回 false。
 */

#pragma once

#include "CoreMinimal.h"
#include "Misc/ScopeRWLock.h"

#include "Listener/FObserverSubscription.h"
#include "Listener/TCowListenerList.h"
#include "Logging/GameCoreLog.h"
#include "Types/FGameTypeFingerprint.h"

/**
 * @brief 中央监听总线（函数局部静态单例：线程安全初始化，支持模块卸载重置）
 */
class GAMECORE_API FListenerHub {
public:
    /**
     * @brief 获取全局单例
     * @return 单例引用
     */
    static FListenerHub& Get();

    /**
     * @brief 注册事件监听（事件不存在则自动创建；若同名事件已注册为不同载荷类型或参数无效则返回非活跃守卫）
     * @tparam T 载荷类型
     * @param EventName 事件名
     * @param InListener 回调（收到载荷；回调内新增或退订自下一轮 Emit 起生效，退订立即停发）
     * @return RAII 订阅守卫，业务方必须持有；析构守卫即注销
     */
    template<typename T>
    [[nodiscard]] TSharedRef<FObserverSubscription> Subscribe(const FName& EventName, TFunction<void(const T&)> InListener);

    /**
     * @brief 触发事件广播（基于 COW 快照遍历；事件不存在或载荷双指纹不匹配时返回 false 并记录告警）
     * @tparam T 载荷类型
     * @param EventName 事件名
     * @param Payload 载荷
     * @return 事件存在且载荷类型匹配完成广播返回 true，否则返回 false
     */
    template<typename T>
    bool Emit(const FName& EventName, const T& Payload);

    /**
     * @brief 清空重置所有已注册事件与监听器（供单元测试、PIE 会话重置与模块关停清理）
     */
    void Reset();

    /**
     * @brief 获取当前已注册的事件通道总数
     * @return 活跃事件通道数量
     */
    [[nodiscard]] int32 Num() const;

    /**
     * @brief 检查总线中是否没有任何已注册事件通道
     * @return 为空返回 true
     */
    [[nodiscard]] bool IsEmpty() const;

    /**
     * @brief 检查指定名称的事件通道是否已存在
     * @param EventName 事件名
     * @return 存在返回 true
     */
    [[nodiscard]] bool Contains(const FName& EventName) const;

    /**
     * @brief 检查指定事件通道当前是否有活跃监听者（供发射端在打包昂贵载荷前做短路优化）
     * @param EventName 事件名
     * @return 存在且有活跃监听者返回 true
     */
    [[nodiscard]] bool HasListeners(const FName& EventName) const;

    /**
     * @brief 获取指定事件通道的当前活跃监听者数量
     * @param EventName 事件名
     * @return 活跃监听者数量；通道不存在返回 0
     */
    [[nodiscard]] int32 NumListeners(const FName& EventName) const;

private:
    /**
     * @brief 类型擦除事件基类（复用 RAII 订阅守卫与双指纹校验）
     */
    class FEventBase : public FObserverStateBase {
    public:
        /**
         * @brief 构造类型擦除事件基类并固化载荷类型指纹与字节大小
         * @param InPayloadTypeId 载荷类型 64 位指纹
         * @param InPayloadSize 载荷字节大小
         */
        constexpr FEventBase(uint64 InPayloadTypeId, uint32 InPayloadSize) noexcept
            : PayloadTypeId(InPayloadTypeId)
            , PayloadSize(InPayloadSize) {
        }

        ~FEventBase() override = default;

        /**
         * @brief 获取当前事件通道活跃监听者数量
         * @return 监听者数量
         */
        [[nodiscard]] virtual int32 NumListeners() const = 0;

        /**
         * @brief 清空该事件通道下所有回调（出锁后调用以触发全条目失活与释放）
         */
        virtual void ResetAll() = 0;

        /**
         * @brief 获取载荷类型指纹
         * @return 64 位编译期类型哈希
         */
        [[nodiscard]] constexpr uint64 GetPayloadTypeId() const noexcept {
            return PayloadTypeId;
        }

        /**
         * @brief 获取载荷字节数
         * @return 载荷 sizeof
         */
        [[nodiscard]] constexpr uint32 GetPayloadSize() const noexcept {
            return PayloadSize;
        }

    private:
        uint64 PayloadTypeId = 0;
        uint32 PayloadSize = 0;
    };

    /**
     * @brief 类型化事件通道（持 COW 回调列表，退订空通道自动回收）
     * @tparam T 载荷类型
     */
    template<typename T>
    class FEvent : public FEventBase {
    public:
        using FListener = TFunction<void(const T&)>;

        /**
         * @brief 监听条目结构（含订阅 ID、原子活跃标记与回调闭包）
         */
        struct FHandlerEntry {
            uint64 SubscriptionId = 0;
            std::atomic<bool> bActive{true};
            FListener Callback;

            /**
             * @brief 构造活跃监听条目
             * @param InCallback 回调函数闭包
             */
            explicit FHandlerEntry(FListener InCallback)
                : Callback(MoveTemp(InCallback)) {
            }

            /**
             * @brief 移动构造函数
             * @param Other 源监听条目
             */
            FHandlerEntry(FHandlerEntry&& Other) noexcept
                : SubscriptionId(Other.SubscriptionId)
                , bActive(Other.bActive.load(std::memory_order_relaxed))
                , Callback(MoveTemp(Other.Callback)) {
            }
        };

        /**
         * @brief 构造类型化事件通道并绑定所属总线的通道清理钩子
         * @param InEventName 事件名
         * @param InOwnerHub 所属监听总线指针
         */
        FEvent(FName InEventName, FListenerHub* InOwnerHub) noexcept
            : FEventBase(Game::Core::GetTypeFingerprint<T>(), static_cast<uint32>(sizeof(T)))
            , EventName(InEventName)
            , OwnerHub(InOwnerHub) {
        }

        /**
         * @brief 追加监听
         * @param InListener 有效非空回调
         * @return 唯一订阅 ID
         */
        uint64 AddListener(FListener InListener) {
            return Listeners.Add(FHandlerEntry(MoveTemp(InListener)));
        }

        /**
         * @brief 触发广播（仅抓快照瞬间加读锁，遍历全程零锁且校验每条 bActive）
         * @param Payload 载荷
         */
        void Broadcast(const T& Payload) const {
            const typename TCowListenerList<FHandlerEntry>::FSnapshotPtr Snapshot = Listeners.GetSnapshot();
            if (!Snapshot.IsValid()) {
                return;
            }
            for (const TSharedRef<FHandlerEntry, ESPMode::ThreadSafe>& Entry : *Snapshot) {
                if (Entry->bActive.load(std::memory_order_acquire)) {
                    Entry->Callback(Payload);
                }
            }
        }

        /**
         * @brief 获取当前事件通道活跃监听者数量
         * @return 监听者数量
         */
        [[nodiscard]] int32 NumListeners() const override {
            return Listeners.Num();
        }

        /**
         * @brief 清空该通道所有监听者
         */
        void ResetAll() override {
            Listeners.Reset();
        }

    private:
        /**
         * @brief 按订阅 ID 移除对应监听条目；若通道变空则通知总线回收空通道
         * @param SubscriptionId 待移除的订阅 ID
         */
        void RemoveListener(uint64 SubscriptionId) override {
            bool bIsEmptyNow = false;
            if (Listeners.Remove(SubscriptionId, &bIsEmptyNow) && bIsEmptyNow && OwnerHub != nullptr) {
                OwnerHub->TryPruneEmptyEvent(EventName, this);
            }
        }

    private:
        FName EventName;
        FListenerHub* OwnerHub = nullptr;
        TCowListenerList<FHandlerEntry> Listeners;
    };

private:
    FListenerHub() = default;
    ~FListenerHub() = default;
    FListenerHub(const FListenerHub&) = delete;
    FListenerHub& operator=(const FListenerHub&) = delete;
    FListenerHub(FListenerHub&&) = delete;
    FListenerHub& operator=(FListenerHub&&) = delete;

    /**
     * @brief 获取或创建类型化事件通道（类型指纹不匹配时返回 nullptr 并输出错误日志）
     * @tparam T 载荷类型
     * @param EventName 事件名
     * @return 事件共享指针
     */
    template<typename T>
    TSharedPtr<FEvent<T>> GetOrCreateEvent(const FName& EventName);

    /**
     * @brief 尝试回收已空事件通道（仅当映射中仍指向 TargetEvent 且确认为空时移除，并在锁外释放通道）
     * @param EventName 事件名
     * @param TargetEvent 触发回收检查的事件指针
     */
    void TryPruneEmptyEvent(const FName& EventName, const FEventBase* TargetEvent);

private:
    mutable FRWLock EventsLock;
    TMap<FName, TSharedPtr<FEventBase>> Events;
};

template<typename T>
TSharedRef<FObserverSubscription> FListenerHub::Subscribe(const FName& EventName, TFunction<void(const T&)> InListener) {
    const TSharedRef<FObserverSubscription> Subscription = MakeShared<FObserverSubscription>();
    if (EventName.IsNone() || !InListener) {
        GAMECORE_LOG(
            LogGameCoreListener,
            Warning,
            TEXT("【事件总线】忽略无效订阅：事件名=[%s]，回调有效=%s"),
            *EventName.ToString(),
            InListener ? TEXT("是") : TEXT("否")
        );
        return Subscription;
    }
    const TSharedPtr<FEvent<T>> Event = GetOrCreateEvent<T>(EventName);
    if (Event.IsValid()) {
        Subscription->Initialize(Event.ToSharedRef(), Event->AddListener(MoveTemp(InListener)));
    }
    return Subscription;
}

template<typename T>
bool FListenerHub::Emit(const FName& EventName, const T& Payload) {
    if (EventName.IsNone()) {
        return false;
    }
    TSharedPtr<FEventBase> Event;
    {
        FReadScopeLock ReadLock(EventsLock);
        if (const TSharedPtr<FEventBase>* Found = Events.Find(EventName)) {
            Event = *Found;
        }
    }
    if (!Event.IsValid()) {
        return false;
    }
    if (Event->GetPayloadTypeId() != Game::Core::GetTypeFingerprint<T>()
        || Event->GetPayloadSize() != static_cast<uint32>(sizeof(T))) {
        GAMECORE_LOG(
            LogGameCoreListener,
            Warning,
            TEXT("【事件总线】Emit 事件 [%s] 载荷类型不匹配：已注册指纹=%llu(字节=%u)，本次传入指纹=%llu(字节=%zu)。"),
            *EventName.ToString(),
            Event->GetPayloadTypeId(),
            Event->GetPayloadSize(),
            Game::Core::GetTypeFingerprint<T>(),
            sizeof(T)
        );
        return false;
    }
    static_cast<const FEvent<T>*>(Event.Get())->Broadcast(Payload);
    return true;
}

template<typename T>
TSharedPtr<typename FListenerHub::FEvent<T>> FListenerHub::GetOrCreateEvent(const FName& EventName) {
    FWriteScopeLock WriteLock(EventsLock);
    if (TSharedPtr<FEventBase>* Existing = Events.Find(EventName)) {
        if ((*Existing)->GetPayloadTypeId() != Game::Core::GetTypeFingerprint<T>()
            || (*Existing)->GetPayloadSize() != static_cast<uint32>(sizeof(T))) {
            GAMECORE_LOG(
                LogGameCoreListener,
                Error,
                TEXT("【事件总线】事件 [%s] 已注册为其他载荷类型，本次订阅已忽略（返回空守卫）。"),
                *EventName.ToString()
            );
            return nullptr;
        }
        return StaticCastSharedPtr<FEvent<T>>(*Existing);
    }
    const TSharedPtr<FEvent<T>> Created = MakeShared<FEvent<T>>(EventName, this);
    Events.Add(EventName, Created);
    return Created;
}
