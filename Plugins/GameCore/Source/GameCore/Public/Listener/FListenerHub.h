/**
 * @file FListenerHub.h
 * @brief 中央监听总线：跨动态库稳定编译期类型指纹 + Copy-on-Write 回调快照 + PIE 世界上下文隔离
 *
 * 设计思路：
 * - 作用域：进程级全局根总线 + 基于 WorldContextObject 的 PIE 多世界隔离实例，World 销毁时自动回收；
 * - 事件按 FName 存储于 TSharedRef<FEventBase>（共享所有权），复用 FObserverSubscription RAII 守卫；
 * - 类型安全：统一按 std::remove_cvref_t<T> 归一化事件通道，以编译期类型签名的 64 位稳定哈希作 TypeID
 *   并叠加载荷 sizeof 一致性双指纹断言，将哈希碰撞与误转型风险压至零；
 * - 并发：内部 FHubState 采用 TSharedRef 托管事件表与读写锁，FEvent 仅持 TWeakPtr<FHubState> 避免空悬 UAF；
 * - 生命周期：最后一个监听者退订后自动回收空事件通道，防止动态通道名无界膨胀；
 * - 未注册事件：Subscribe 自动创建（空回调直接返回非活跃守卫）；Emit 事件不存在时静默返回 false，类型不匹配时限频告警返回 false。
 */

#pragma once

#include "CoreMinimal.h"
#include "Misc/ScopeRWLock.h"

#include <atomic>
#include <type_traits>

#include "Listener/FObserverStateBase.h"
#include "Listener/FObserverSubscription.h"
#include "Listener/TCowListenerList.h"
#include "Logging/GameCoreLog.h"
#include "Types/FGameTypeFingerprint.h"

class UObject;

/**
 * @brief 中央监听总线（支持进程全局根实例与 PIE 世界上下文多实例隔离）
 */
class GAMECORE_API FListenerHub {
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
     * @brief 总线共享事件表状态（独立共享所有权，确保退订清空时总线的世界/回调析构安全）
     */
    struct GAMECORE_API FHubState {
        /**
         * @brief 尝试回收已空事件通道（仅当映射中仍指向 TargetEvent 且确认为空时移除，并在锁外释放通道）
         * @param EventName 事件名
         * @param TargetEvent 触发回收检查的事件指针
         */
        void TryPruneEmptyEvent(const FName& EventName, const FEventBase* TargetEvent);

        /**
         * @brief 清空重置所有已注册事件通道并在锁外析构回调
         */
        void Reset();

        mutable FRWLock EventsLock;
        TMap<FName, TSharedRef<FEventBase>> Events;
    };

    /**
     * @brief 类型化事件通道（持 COW 回调列表，退订空通道时经弱引用通知 FHubState 安全回收）
     * @tparam T 归一化载荷类型
     */
    template<typename T>
    class FEvent : public FEventBase {
    public:
        using FListener = TFunction<void(const T&)>;

        /**
         * @brief 监听条目结构（含订阅 ID、原子活跃标记与回调闭包）
         */
        struct FHandlerEntry {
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

            uint64 SubscriptionId = 0;
            std::atomic<bool> bActive{true};
            FListener Callback;
        };

        /**
         * @brief 构造类型化事件通道并弱绑定所属总线状态
         * @param InEventName 事件名
         * @param InHubStateWeak 所属总线内部共享状态弱引用
         */
        FEvent(FName InEventName, TWeakPtr<FHubState> InHubStateWeak) noexcept
            : FEventBase(Game::Core::GetTypeFingerprint<T>(), static_cast<uint32>(sizeof(T)))
            , EventName(InEventName)
            , HubStateWeak(MoveTemp(InHubStateWeak)) {
        }

        /**
         * @brief 追加监听
         * @param InListener 有效非空回调
         * @return 唯一订阅 ID
         */
        [[nodiscard]] uint64 AddListener(FListener InListener) {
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
         * @brief 按订阅 ID 移除对应监听条目；若通道变空且宿主总线仍存活则自动回收空通道
         * @param SubscriptionId 待移除的订阅 ID
         */
        void RemoveListener(uint64 SubscriptionId) override {
            bool bIsEmptyNow = false;
            if (Listeners.Remove(SubscriptionId, &bIsEmptyNow) && bIsEmptyNow) {
                if (const TSharedPtr<FHubState> PinnedHub = HubStateWeak.Pin()) {
                    PinnedHub->TryPruneEmptyEvent(EventName, this);
                }
            }
        }

    private:
        FName EventName;
        TWeakPtr<FHubState> HubStateWeak;
        TCowListenerList<FHandlerEntry> Listeners;
    };

public:
    FListenerHub();
    ~FListenerHub();

    FListenerHub(const FListenerHub&) = delete;
    FListenerHub& operator=(const FListenerHub&) = delete;
    FListenerHub(FListenerHub&&) = delete;
    FListenerHub& operator=(FListenerHub&&) = delete;

    /**
     * @brief 注册事件监听（事件不存在则自动创建；若同名事件已注册为不同载荷类型或参数无效则返回非活跃守卫）
     * @tparam T 载荷类型（自动按 remove_cvref_t 归一化，兼容 const/引用形参）
     * @param EventName 事件名
     * @param InListener 回调（收到载荷；回调内新增或退订自下一轮 Emit 起生效，退订立即停发）
     * @return RAII 订阅守卫，业务方必须持有；析构守卫即注销
     */
    template<typename T>
    [[nodiscard]] TSharedRef<FObserverSubscription> Subscribe(
        const FName& EventName,
        TFunction<void(const std::remove_cvref_t<T>&)> InListener
    );

    /**
     * @brief 触发事件广播（基于 COW 快照遍历；事件不存在时静默返回 false，载荷指纹不匹配时限频告警并返回 false）
     * @tparam T 载荷类型（自动按 remove_cvref_t 归一化）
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

public:
    /**
     * @brief 获取监听总线共享引用（支持 World 上下文隔离；World 为空或正在销毁时返回全局根总线）
     * @param WorldContextObject 关联的世界上下文对象（为空时返回全局根总线）
     * @return 监听总线共享引用
     */
    [[nodiscard]] static TSharedRef<FListenerHub> GetShared(const UObject* WorldContextObject = nullptr);

    /**
     * @brief 获取全局或世界隔离的监听总线引用
     * @param WorldContextObject 关联的世界上下文对象（为空时返回全局根总线）
     * @return 监听总线引用
     * @warning 返回裸引用随 World 销毁可能失效，仅限当前调用栈临时使用，持久持有请用 GetShared()。
     */
    [[nodiscard]] static FListenerHub& Get(const UObject* WorldContextObject = nullptr);

    /**
     * @brief 模块启动时在主线程初始化世界销毁清理委托
     */
    static void InitializeWorldCleanup();

#if WITH_AUTOMATION_TESTS
    /**
     * @brief 清空所有已缓存的 World 隔离监听总线（专供自动化测试清理）
     */
    static void ClearWorldHubsForTesting();
#endif

    /**
     * @brief 模块卸载清理：解绑世界销毁全局委托、重置并释放全部 World 总线及全局根总线
     */
    static void Shutdown();

private:
    TSharedRef<FHubState> HubState;
};

template<typename T>
TSharedRef<FObserverSubscription> FListenerHub::Subscribe(
    const FName& EventName,
    TFunction<void(const std::remove_cvref_t<T>&)> InListener
) {
    using FPayloadType = std::remove_cvref_t<T>;
    if (EventName.IsNone() || !InListener) {
        GAMECORE_LOG(
            LogGameCoreListener,
            Warning,
            TEXT("【事件总线】忽略无效订阅：事件名=[%s]，回调有效=%s"),
            *EventName.ToString(),
            InListener ? TEXT("是") : TEXT("否")
        );
        return MakeShared<FObserverSubscription>();
    }

    TSharedPtr<FObserverStateBase> StateForSubscription;
    uint64 SubscriptionId = 0;
    bool bTypeMismatch = false;
    bool bCreatedNewChannel = false;
    {
        FWriteScopeLock WriteLock(HubState->EventsLock);
        if (const TSharedRef<FEventBase>* Existing = HubState->Events.Find(EventName)) {
            if ((*Existing)->GetPayloadTypeId() != Game::Core::GetTypeFingerprint<FPayloadType>()
                || (*Existing)->GetPayloadSize() != static_cast<uint32>(sizeof(FPayloadType))) {
                bTypeMismatch = true;
            } else {
                const TSharedRef<FEvent<FPayloadType>> TypedEvent = StaticCastSharedRef<FEvent<FPayloadType>>(*Existing);
                SubscriptionId = TypedEvent->AddListener(MoveTemp(InListener));
                StateForSubscription = TypedEvent;
            }
        } else {
            const TSharedRef<FEvent<FPayloadType>> Created = MakeShared<FEvent<FPayloadType>>(
                EventName,
                TWeakPtr<FHubState>(HubState)
            );
            HubState->Events.Add(EventName, Created);
            SubscriptionId = Created->AddListener(MoveTemp(InListener));
            StateForSubscription = Created;
            bCreatedNewChannel = true;
        }
    }

    if (bTypeMismatch) {
        GAMECORE_LOG(
            LogGameCoreListener,
            Error,
            TEXT("【事件总线】事件 [%s] 已注册为其他载荷类型，本次订阅已忽略（返回空守卫）。"),
            *EventName.ToString()
        );
        return MakeShared<FObserverSubscription>();
    }
    if (bCreatedNewChannel) {
        GAMECORE_LOG(
            LogGameCoreListener,
            Verbose,
            TEXT("【事件总线】创建事件通道：事件名=[%s]，类型指纹=%llu，字节=%zu"),
            *EventName.ToString(),
            Game::Core::GetTypeFingerprint<FPayloadType>(),
            sizeof(FPayloadType)
        );
    }
    return FObserverStateBase::CreateSubscription(StateForSubscription.ToSharedRef(), SubscriptionId);
}

template<typename T>
bool FListenerHub::Emit(const FName& EventName, const T& Payload) {
    using FPayloadType = std::remove_cvref_t<T>;
    if (EventName.IsNone()) {
        return false;
    }
    TSharedPtr<FEventBase> Event;
    {
        FReadScopeLock ReadLock(HubState->EventsLock);
        if (const TSharedRef<FEventBase>* Found = HubState->Events.Find(EventName)) {
            Event = *Found;
        }
    }
    if (!Event.IsValid()) {
        return false;
    }
    if (Event->GetPayloadTypeId() != Game::Core::GetTypeFingerprint<FPayloadType>()
        || Event->GetPayloadSize() != static_cast<uint32>(sizeof(FPayloadType))) {
        GAMECORE_LOG_THROTTLE(
            LogGameCoreListener,
            Warning,
            1.0,
            TEXT("【事件总线】Emit 事件 [%s] 载荷类型不匹配：已注册指纹=%llu(字节=%u)，本次传入指纹=%llu(字节=%zu)。"),
            *EventName.ToString(),
            Event->GetPayloadTypeId(),
            Event->GetPayloadSize(),
            Game::Core::GetTypeFingerprint<FPayloadType>(),
            sizeof(FPayloadType)
        );
        return false;
    }
    static_cast<const FEvent<FPayloadType>*>(Event.Get())->Broadcast(Payload);
    return true;
}
